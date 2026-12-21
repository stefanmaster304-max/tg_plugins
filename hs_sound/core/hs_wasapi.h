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
 * render_block is declared. */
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

struct WasapiState {
	IMMDeviceEnumerator* enumerator = nullptr;
	IMMDevice* device = nullptr;
	IAudioClient* client = nullptr;
	IAudioRenderClient* render = nullptr;
	WAVEFORMATEX* mix = nullptr;
	UINT32 buffer_frames = 0;
	bool is_float = true;
	std::thread thread;
	std::atomic<bool> stop{false};
};

static std::string wasapi_hr(const char* stage, HRESULT hr) {
	char buf[64];
	std::snprintf(buf, sizeof(buf), "0x%08lx", (unsigned long)hr);
	return std::string("WASAPI ") + stage + " hr=" + buf;
}

static void wasapi_thread_main(HS_SYSTEM* sys, WasapiState* st) {
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	std::vector<float> buf((size_t)sys->block * 2);
	while (!st->stop.load()) {
		UINT32 padding = 0;
		if (FAILED(st->client->GetCurrentPadding(&padding))) break;
		UINT32 avail = st->buffer_frames > padding
			? st->buffer_frames - padding : 0;
		if (avail == 0) {
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
			continue;
		}
		BYTE* data = nullptr;
		if (FAILED(st->render->GetBuffer(avail, &data)) || !data) break;
		int channels = st->mix->nChannels;
		UINT32 done = 0;
		while (done < avail) {
			int n = (int)std::min<UINT32>((UINT32)sys->block,
				avail - done);
			render_block(sys, buf.data(), n);
			for (int i = 0; i < n; i++) {
				float l = buf[(size_t)i * 2];
				float r = buf[(size_t)i * 2 + 1];
				BYTE* frame = data + ((size_t)(done + i)
					* st->mix->nBlockAlign);
				for (int c = 0; c < channels; c++) {
					float v = c == 0 ? (channels == 1
						? (l + r) * 0.5f : l)
						: c == 1 ? r : 0.0f;
					if (st->is_float) {
						((float*)frame)[c] = v;
					} else {
						float cl = v < -1.0f ? -1.0f
							: v > 1.0f ? 1.0f : v;
						((int16_t*)frame)[c] =
							(int16_t)(cl * 32767.0f);
					}
				}
			}
			done += (UINT32)n;
		}
		st->render->ReleaseBuffer(avail, 0);
	}
	CoUninitialize();
}

static void wasapi_release(WasapiState* st) {
	if (!st) return;
	st->stop.store(true);
	if (st->thread.joinable()) st->thread.join();
	if (st->client) st->client->Stop();
	if (st->render) st->render->Release();
	if (st->client) st->client->Release();
	if (st->device) st->device->Release();
	if (st->enumerator) st->enumerator->Release();
	if (st->mix) CoTaskMemFree(st->mix);
	delete st;
}

static bool wasapi_open_output(HS_SYSTEM* sys) {
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	WasapiState* st = new WasapiState();
	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator),
		nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
		(void**)&st->enumerator);
	if (FAILED(hr)) {
		g_hs_last_output_error = wasapi_hr("CoCreateInstance", hr);
		wasapi_release(st);
		return false;
	}
	/* Default render endpoint first; if that device refuses,
	   every other active render endpoint in turn, so one busy or
	   broken output does not mute the game. */
	std::vector<IMMDevice*> candidates;
	IMMDevice* def = nullptr;
	hr = st->enumerator->GetDefaultAudioEndpoint(eRender, eConsole,
		&def);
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
		g_hs_last_output_error = wasapi_hr(
			"GetDefaultAudioEndpoint(no active render device)",
			hr);
		wasapi_release(st);
		return false;
	}
	std::string errors;
	for (IMMDevice* dev : candidates) {
		IAudioClient* client = nullptr;
		hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL,
			nullptr, (void**)&client);
		if (FAILED(hr) || !client) {
			if (!errors.empty()) errors += " | ";
			errors += wasapi_hr("Activate", hr);
			continue;
		}
		WAVEFORMATEX* mix = nullptr;
		hr = client->GetMixFormat(&mix);
		if (FAILED(hr) || !mix) {
			if (!errors.empty()) errors += " | ";
			errors += wasapi_hr("GetMixFormat", hr);
			client->Release();
			continue;
		}
		bool is_float = mix->wBitsPerSample == 32
			&& (mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT
			|| (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE
				&& ((WAVEFORMATEXTENSIBLE*)mix)->SubFormat
					== KSDATAFORMAT_SUBTYPE_IEEE_FLOAT));
		bool is_pcm16 = mix->wBitsPerSample == 16
			&& (mix->wFormatTag == WAVE_FORMAT_PCM
				|| (mix->wFormatTag
						== WAVE_FORMAT_EXTENSIBLE
					&& ((WAVEFORMATEXTENSIBLE*)mix)
						->SubFormat
						== KSDATAFORMAT_SUBTYPE_PCM));
		if (!is_float && !is_pcm16) {
			if (!errors.empty()) errors += " | ";
			errors += "WASAPI mix format unsupported tag="
				+ std::to_string(mix->wFormatTag) + " bits="
				+ std::to_string(mix->wBitsPerSample);
			CoTaskMemFree(mix);
			client->Release();
			continue;
		}
		/* 100 ms shared-mode buffer, polling fill thread. */
		hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0,
			1000000, 0, mix, nullptr);
		if (FAILED(hr)) {
			if (!errors.empty()) errors += " | ";
			errors += wasapi_hr("Initialize", hr);
			CoTaskMemFree(mix);
			client->Release();
			continue;
		}
		IAudioRenderClient* render = nullptr;
		hr = client->GetService(__uuidof(IAudioRenderClient),
			(void**)&render);
		if (FAILED(hr) || !render) {
			if (!errors.empty()) errors += " | ";
			errors += wasapi_hr("GetService(render)", hr);
			CoTaskMemFree(mix);
			client->Release();
			continue;
		}
		UINT32 frames = 0;
		client->GetBufferSize(&frames);
		st->device = dev;
		st->client = client;
		st->render = render;
		st->mix = mix;
		st->is_float = is_float;
		st->buffer_frames = frames ? frames : 4800;
		sys->rate = (int)mix->nSamplesPerSec;
		sys->wasapi_state = st;
		if (std::FILE* lf = std::fopen("hs_output.txt", "w")) {
			std::fprintf(lf, "wasapi rate=%lu channels=%u bits=%u float=%d block_align=%u buffer_frames=%u\n",
				(unsigned long)mix->nSamplesPerSec,
				(unsigned)mix->nChannels,
				(unsigned)mix->wBitsPerSample,
				is_float ? 1 : 0,
				(unsigned)mix->nBlockAlign,
				(unsigned)st->buffer_frames);
			std::fclose(lf);
		}
		hr = client->Start();
		if (FAILED(hr)) {
			g_hs_last_output_error = wasapi_hr("Start", hr);
			sys->wasapi_state = nullptr;
			for (IMMDevice* c : candidates)
				if (c != dev) c->Release();
			wasapi_release(st);
			return false;
		}
		for (IMMDevice* c : candidates)
			if (c != dev) c->Release();
		st->thread = std::thread(wasapi_thread_main, sys, st);
		g_hs_last_output_error.clear();
		return true;
	}
	for (IMMDevice* c : candidates) c->Release();
	g_hs_last_output_error = errors;
	wasapi_release(st);
	return false;
}

static void wasapi_close_output(HS_SYSTEM* sys) {
	if (sys->wasapi_state) {
		wasapi_release((WasapiState*)sys->wasapi_state);
		sys->wasapi_state = nullptr;
	}
}
#endif
