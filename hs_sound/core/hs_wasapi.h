/* Windows output through WASAPI directly.
 *
 * The SDL3 static library in NVGT's windev set is built without a
 * Windows audio backend (no WASAPI/DirectSound/WinMM driver strings
 * or imports in the shipped DLL, zero playback devices enumerated,
 * dummy driver also failing): SDL_InitSubSystem(SDL_INIT_AUDIO) can
 * never open a device on Windows with that library, which muted
 * New World on a real Windows machine (2026-12-21) while the same
 * code worked on Linux. So on Windows the engine talks to WASAPI
 * itself, shared mode, and SDL stays for the other platforms.
 * Included from hs_core.h inside namespace hscore, after
 * render_block and OutputRing are declared.
 *
 * Event-driven since libraries 5.0.4. The first version polled
 * with a 2 ms sleep on a normal-priority thread and rendered
 * straight into the WASAPI buffer in chunks of min(block, avail):
 * the device period is 480 frames, so the spatialiser graph ran
 * in 480-frame partial blocks against its 512 frame, drifting the
 * convolution every block - measured on Jardel's recording as a
 * buffer repeating at exactly 480 samples (100 Hz comb, the
 * "short-circuit" buzz) with footsteps cut in half. Now WASAPI
 * signals an event per period, the thread runs at MMCSS
 * "Pro Audio" priority, and frames come out of the OutputRing,
 * which only ever renders whole blocks. A device failure
 * (invalidated, unplugged, format change) is logged and the
 * output reopens on the current default device instead of the
 * thread dying silently and the game going mute. */
#pragma once
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <ksmedia.h>
#include <functiondiscoverykeys_devpkey.h>
#if defined(_M_X64) || defined(__SSE__)
#include <xmmintrin.h>
#endif

struct WasapiState {
	IMMDeviceEnumerator* enumerator = nullptr;
	IMMDevice* device = nullptr;
	IAudioClient* client = nullptr;
	IAudioRenderClient* render = nullptr;
	WAVEFORMATEX* mix = nullptr;
	UINT32 buffer_frames = 0;
	bool is_float = true;
	HANDLE event = nullptr;
	std::thread thread;
	std::atomic<bool> stop{false};
	OutputRing ring;
	std::vector<float> stage; /* stereo frames copied from the ring */
	std::atomic<unsigned long long> events{0};
	std::atomic<unsigned long long> frames_written{0};
	std::atomic<unsigned long long> errors{0};
	bool rate_locked = false; /* sys->rate fixed by the first open */
};

static std::string wasapi_hr(const char* stage, HRESULT hr) {
	char buf[64];
	std::snprintf(buf, sizeof(buf), "0x%08lx", (unsigned long)hr);
	return std::string("WASAPI ") + stage + " hr=" + buf;
}

/* Append one line to the output log the game diag points at.
 * Called on open, on every error/recovery and every 10 s from the
 * audio thread, so a buzz on a tester's machine leaves numbers
 * (padding starved, slowest render, recoveries) instead of a
 * guess. */
static void wasapi_log(const std::string& line) {
	if (std::FILE* lf = std::fopen("hs_output.txt", "a")) {
		std::fprintf(lf, "%s\n", line.c_str());
		std::fclose(lf);
	}
}
static std::string wasapi_diag_line(HS_SYSTEM* sys, WasapiState* st,
		const char* tag) {
	char buf[512];
	std::snprintf(buf, sizeof(buf),
		"%s rate=%d block=%d buffer_frames=%u events=%llu "
		"frames_written=%llu padding_zero=%llu render_max_us=%llu "
		"partial_blocks=%llu underruns=%llu recoveries=%llu "
		"errors=%llu ring_renders=%llu",
		tag, sys->rate, sys->block, (unsigned)st->buffer_frames,
		(unsigned long long)st->events.load(),
		(unsigned long long)st->frames_written.load(),
		(unsigned long long)sys->out_padding_zero.load(),
		(unsigned long long)sys->out_render_max_us.load(),
		(unsigned long long)sys->partial_blocks.load(),
		(unsigned long long)sys->underruns.load(),
		(unsigned long long)sys->out_recoveries.load(),
		(unsigned long long)st->errors.load(),
		(unsigned long long)st->ring.renders);
	return std::string(buf);
}

static void wasapi_close_device(WasapiState* st) {
	if (st->client) st->client->Stop();
	if (st->render) { st->render->Release(); st->render = nullptr; }
	if (st->client) { st->client->Release(); st->client = nullptr; }
	if (st->device) { st->device->Release(); st->device = nullptr; }
	if (st->mix) { CoTaskMemFree(st->mix); st->mix = nullptr; }
	st->buffer_frames = 0;
}

/* Open one endpoint event-driven, prefill silence, start it.
 * On failure everything partial is released and the reason is
 * appended to errors; dev ownership passes to st only on success. */
static bool wasapi_try_device(HS_SYSTEM* sys, WasapiState* st,
		IMMDevice* dev, std::string& errors) {
	auto fail = [&](const std::string& why, IAudioClient* client,
			WAVEFORMATEX* mix, IAudioRenderClient* render) {
		if (!errors.empty()) errors += " | ";
		errors += why;
		if (render) render->Release();
		if (mix) CoTaskMemFree(mix);
		if (client) client->Release();
		return false;
	};
	IAudioClient* client = nullptr;
	HRESULT hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL,
		nullptr, (void**)&client);
	if (FAILED(hr) || !client)
		return fail(wasapi_hr("Activate", hr), client, nullptr,
			nullptr);
	WAVEFORMATEX* mix = nullptr;
	hr = client->GetMixFormat(&mix);
	if (FAILED(hr) || !mix)
		return fail(wasapi_hr("GetMixFormat", hr), client, mix,
			nullptr);
	bool is_float = mix->wBitsPerSample == 32
		&& (mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT
		|| (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE
			&& ((WAVEFORMATEXTENSIBLE*)mix)->SubFormat
				== KSDATAFORMAT_SUBTYPE_IEEE_FLOAT));
	bool is_pcm16 = mix->wBitsPerSample == 16
		&& (mix->wFormatTag == WAVE_FORMAT_PCM
			|| (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE
				&& ((WAVEFORMATEXTENSIBLE*)mix)->SubFormat
					== KSDATAFORMAT_SUBTYPE_PCM));
	if (!is_float && !is_pcm16)
		return fail("WASAPI mix format unsupported tag="
			+ std::to_string(mix->wFormatTag) + " bits="
			+ std::to_string(mix->wBitsPerSample),
			client, mix, nullptr);
	/* 100 ms shared-mode buffer, event per device period. The
	 * buffer is headroom against a busy game thread; each event
	 * refills only the period that just played (~480 frames),
	 * never a 100 ms burst of rendering. */
	hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
		AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 1000000, 0, mix,
		nullptr);
	if (FAILED(hr))
		return fail(wasapi_hr("Initialize", hr), client, mix,
			nullptr);
	hr = client->SetEventHandle(st->event);
	if (FAILED(hr))
		return fail(wasapi_hr("SetEventHandle", hr), client, mix,
			nullptr);
	IAudioRenderClient* render = nullptr;
	hr = client->GetService(__uuidof(IAudioRenderClient),
		(void**)&render);
	if (FAILED(hr) || !render)
		return fail(wasapi_hr("GetService(render)", hr), client,
			mix, render);
	UINT32 frames = 0;
	client->GetBufferSize(&frames);
	if (!frames) frames = 4800;
	/* Prefill the whole buffer with silence before Start, so the
	 * device never plays uninitialised memory while the first
	 * renders are still being produced. */
	BYTE* data = nullptr;
	hr = render->GetBuffer(frames, &data);
	if (FAILED(hr) || !data)
		return fail(wasapi_hr("GetBuffer(prefill)", hr), client,
			mix, render);
	hr = render->ReleaseBuffer(frames, AUDCLNT_BUFFERFLAGS_SILENT);
	if (FAILED(hr))
		return fail(wasapi_hr("ReleaseBuffer(prefill)", hr),
			client, mix, render);
	hr = client->Start();
	if (FAILED(hr))
		return fail(wasapi_hr("Start", hr), client, mix, render);
	st->device = dev;
	st->client = client;
	st->render = render;
	st->mix = mix;
	st->is_float = is_float;
	st->buffer_frames = frames;
	if (!st->rate_locked) {
		sys->rate = (int)mix->nSamplesPerSec;
		st->rate_locked = true;
	} else if ((int)mix->nSamplesPerSec != sys->rate) {
		/* Recovered onto a device at another rate: the mixer
		 * rate is fixed for the session, so this plays pitch
		 * shifted rather than mute, and the log says so. */
		wasapi_log("wasapi recovered at rate="
			+ std::to_string(mix->nSamplesPerSec)
			+ " mixer rate=" + std::to_string(sys->rate));
	}
	return true;
}

/* Default render endpoint first; if that device refuses, every
 * other active render endpoint in turn, so one busy or broken
 * output does not mute the game. On recovery, devices matching
 * the locked mixer rate are tried before the rest. */
static bool wasapi_open_device(HS_SYSTEM* sys, WasapiState* st,
		std::string& errors) {
	std::vector<IMMDevice*> candidates;
	IMMDevice* def = nullptr;
	HRESULT hr = st->enumerator->GetDefaultAudioEndpoint(eRender,
		eConsole, &def);
	if (SUCCEEDED(hr) && def) candidates.push_back(def);
	IMMDeviceCollection* coll = nullptr;
	if (SUCCEEDED(st->enumerator->EnumAudioEndpoints(eRender,
			DEVICE_STATE_ACTIVE, &coll)) && coll) {
		UINT count = 0;
		coll->GetCount(&count);
		for (UINT i = 0; i < count; i++) {
			IMMDevice* d = nullptr;
			if (SUCCEEDED(coll->Item(i, &d)) && d) {
				bool dup = false;
				for (IMMDevice* c : candidates)
					if (c == d) dup = true;
				if (!dup) candidates.push_back(d);
				else d->Release();
			}
		}
		coll->Release();
	}
	if (candidates.empty()) {
		errors = wasapi_hr(
			"GetDefaultAudioEndpoint(no active render device)",
			hr);
		return false;
	}
	const int passes = st->rate_locked ? 2 : 1;
	for (int pass = 0; pass < passes; pass++) {
		for (IMMDevice* dev : candidates) {
			if (st->rate_locked && pass == 0) {
				/* Peek the mix format to prefer the
				 * locked rate without opening twice. */
				IAudioClient* probe = nullptr;
				bool match = false;
				if (SUCCEEDED(dev->Activate(
						__uuidof(IAudioClient),
						CLSCTX_ALL, nullptr,
						(void**)&probe)) && probe) {
					WAVEFORMATEX* mix = nullptr;
					if (SUCCEEDED(probe->GetMixFormat(
							&mix)) && mix) {
						match = (int)mix->
							nSamplesPerSec ==
							sys->rate;
						CoTaskMemFree(mix);
					}
					probe->Release();
				}
				if (!match) continue;
			}
			if (wasapi_try_device(sys, st, dev, errors)) {
				for (IMMDevice* c : candidates)
					if (c != dev) c->Release();
				return true;
			}
		}
	}
	for (IMMDevice* c : candidates) c->Release();
	return false;
}

static void wasapi_thread_main(HS_SYSTEM* sys, WasapiState* st) {
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#if defined(_M_X64) || defined(__SSE__)
	/* Flush denormals: HRTF/reverb tails decay into subnormals,
	 * which are 10-100x slower on some CPUs and can push a block
	 * past its deadline exactly when a tail is ringing out. */
	_mm_setcsr(_mm_getcsr() | 0x8040u); /* FTZ | DAZ */
#endif
	/* MMCSS "Pro Audio": the fill thread must not wait behind
	 * ordinary work for a whole device period. Loaded dynamically
	 * so the plugin gains no new import dependency. */
	typedef HANDLE (WINAPI* AvSetFn)(LPCWSTR, LPDWORD);
	typedef BOOL (WINAPI* AvRevertFn)(HANDLE);
	HMODULE avrt = LoadLibraryW(L"avrt.dll");
	HANDLE mmcss = nullptr;
	AvRevertFn av_revert = nullptr;
	if (avrt) {
		AvSetFn av_set = (AvSetFn)GetProcAddress(avrt,
			"AvSetMmThreadCharacteristicsW");
		av_revert = (AvRevertFn)GetProcAddress(avrt,
			"AvRevertMmThreadCharacteristics");
		if (av_set) {
			DWORD task_index = 0;
			mmcss = av_set(L"Pro Audio", &task_index);
		}
	}
	if (!mmcss)
		wasapi_log("wasapi mmcss Pro Audio unavailable, "
			"thread priority raised instead");
	if (!mmcss)
		SetThreadPriority(GetCurrentThread(),
			THREAD_PRIORITY_TIME_CRITICAL);
	auto last_diag = std::chrono::steady_clock::now();
	while (!st->stop.load()) {
		DWORD wait = WaitForSingleObject(st->event, 100);
		if (st->stop.load()) break;
		if (wait == WAIT_TIMEOUT) {
			/* No event for 100 ms with a 10 ms period: the
			 * device is stuck or gone. Fall through to the
			 * padding check, which will fail and recover. */
		} else if (wait != WAIT_OBJECT_0) {
			wasapi_log("wasapi wait failed hr="
				+ std::to_string((unsigned long)
					GetLastError()));
			st->errors.fetch_add(1);
		}
		st->events.fetch_add(1, std::memory_order_relaxed);
		UINT32 padding = 0;
		HRESULT hr = st->client
			? st->client->GetCurrentPadding(&padding)
			: AUDCLNT_E_DEVICE_INVALIDATED;
		if (SUCCEEDED(hr)) {
			if (padding == 0 && st->frames_written.load() > 0)
				sys->out_padding_zero.fetch_add(1,
					std::memory_order_relaxed);
			UINT32 avail = st->buffer_frames > padding
				? st->buffer_frames - padding : 0;
			if (avail > 0) {
				BYTE* data = nullptr;
				hr = st->render->GetBuffer(avail, &data);
				if (SUCCEEDED(hr) && data) {
					if ((int)st->stage.size() <
							(int)avail * 2)
						st->stage.resize(
							(size_t)avail * 2);
					ring_pull(st->ring, sys->block,
						[sys](int n, float* dst) {
							render_block(sys,
								dst, n);
						}, st->stage.data(),
						(int)avail);
					int channels = st->mix->nChannels;
					for (UINT32 i = 0; i < avail; i++) {
						float l = st->stage[
							(size_t)i * 2];
						float r = st->stage[
							(size_t)i * 2 + 1];
						BYTE* frame = data +
							((size_t)i * st->mix->
								nBlockAlign);
						for (int c = 0; c < channels;
								c++) {
							float v = c == 0
								? (channels == 1
								? (l + r) * 0.5f
								: l)
								: c == 1 ? r
								: 0.0f;
							if (st->is_float) {
								((float*)frame)[c] = v;
							} else {
								float cl = v < -1.0f
									? -1.0f
									: v > 1.0f
									? 1.0f : v;
								((int16_t*)frame)[c] =
									(int16_t)(cl *
									32767.0f);
							}
						}
					}
					hr = st->render->ReleaseBuffer(
						avail, 0);
					if (SUCCEEDED(hr))
						st->frames_written.fetch_add(
							avail,
							std::memory_order_relaxed);
				}
			}
		}
		if (FAILED(hr)) {
			/* Device invalidated/unplugged/format changed:
			 * log it, reopen on the current default device,
			 * keep trying. The old thread broke out of its
			 * loop here and the game went mute with no
			 * trace; that must never happen again. */
			st->errors.fetch_add(1);
			wasapi_log(wasapi_diag_line(sys, st,
				"wasapi device error, recovering"));
			wasapi_log(wasapi_hr("fill", hr));
			wasapi_close_device(st);
			st->ring.count = 0;
			st->ring.read_pos = 0;
			while (!st->stop.load()) {
				std::string errors;
				if (wasapi_open_device(sys, st, errors)) {
					sys->out_recoveries.fetch_add(1);
					wasapi_log(wasapi_diag_line(sys,
						st, "wasapi recovered"));
					break;
				}
				wasapi_log("wasapi reopen failed: "
					+ errors);
				std::this_thread::sleep_for(
					std::chrono::milliseconds(500));
			}
			continue;
		}
		auto now = std::chrono::steady_clock::now();
		if (now - last_diag >= std::chrono::seconds(10)) {
			last_diag = now;
			wasapi_log(wasapi_diag_line(sys, st, "wasapi"));
		}
	}
	wasapi_log(wasapi_diag_line(sys, st, "wasapi thread exit"));
	if (mmcss && av_revert) av_revert(mmcss);
	if (avrt) FreeLibrary(avrt);
	CoUninitialize();
}

static void wasapi_release(WasapiState* st) {
	if (!st) return;
	st->stop.store(true);
	if (st->event) SetEvent(st->event);
	if (st->thread.joinable()) st->thread.join();
	wasapi_close_device(st);
	if (st->enumerator) st->enumerator->Release();
	if (st->event) CloseHandle(st->event);
	delete st;
}

static bool wasapi_open_output(HS_SYSTEM* sys) {
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	WasapiState* st = new WasapiState();
	st->event = CreateEventW(nullptr, 0, 0, nullptr);
	if (!st->event) {
		g_hs_last_output_error = "WASAPI CreateEvent failed";
		wasapi_release(st);
		return false;
	}
	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator),
		nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
		(void**)&st->enumerator);
	if (FAILED(hr)) {
		g_hs_last_output_error = wasapi_hr("CoCreateInstance", hr);
		wasapi_release(st);
		return false;
	}
	std::string errors;
	if (!wasapi_open_device(sys, st, errors)) {
		g_hs_last_output_error = errors;
		wasapi_release(st);
		return false;
	}
	sys->wasapi_state = st;
	if (std::FILE* lf = std::fopen("hs_output.txt", "w")) {
		std::fprintf(lf, "wasapi rate=%lu channels=%u bits=%u float=%d block_align=%u buffer_frames=%u event=1 mmcss=ProAudio ring_block=%d\n",
			(unsigned long)st->mix->nSamplesPerSec,
			(unsigned)st->mix->nChannels,
			(unsigned)st->mix->wBitsPerSample,
			st->is_float ? 1 : 0,
			(unsigned)st->mix->nBlockAlign,
			(unsigned)st->buffer_frames, sys->block);
		std::fclose(lf);
	}
	st->thread = std::thread(wasapi_thread_main, sys, st);
	g_hs_last_output_error.clear();
	return true;
}

static void wasapi_close_output(HS_SYSTEM* sys) {
	if (sys->wasapi_state) {
		wasapi_release((WasapiState*)sys->wasapi_state);
		sys->wasapi_state = nullptr;
	}
}
#endif
