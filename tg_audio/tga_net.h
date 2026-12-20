/* Internet-radio transport for stream_url when FMOD's own net
 * codec refuses the URL (measured: https stations fail instantly
 * on Linux, where FMOD has no TLS). The bytes are fetched with
 * the system libcurl, loaded dynamically so the plugin gains no
 * link dependency, into a bounded ring buffer; FMOD decodes from
 * that buffer through its file callbacks, so the station is a
 * real stream in the mixer (bus, set_fx, HRTF all apply) and no
 * audio is simulated or pre-downloaded. Redirects and HTTP/ICY
 * headers are libcurl's job; only audio bytes reach FMOD.
 *
 * On Windows this path is not compiled: FMOD's net codec is the
 * transport there, and stream_url reports its result honestly.
 */
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#if !defined(_WIN32)
#include <dlfcn.h>
#endif

struct tga_net_stream {
	std::string url;
	std::mutex m;
	std::condition_variable cv;
	std::vector<unsigned char> buf; /* ring, power-of-two size */
	size_t head = 0;                /* write offset in ring */
	unsigned long long written = 0; /* total bytes received */
	unsigned long long read_pos = 0; /* absolute FMOD read cursor */
	bool eof = false;
	bool failed = false;
	std::atomic<bool> abort{false};
	std::thread worker;
	void* curl = nullptr;
	void* slist = nullptr;
	static const size_t RING = 1u << 20; /* 1 MiB, ~64 s at 128 kbps */

	size_t buffered_locked() const {
		return (size_t)(written - read_pos);
	}
};

/* Ownership across FMOD's file callbacks: FMOD may open/close
 * the file several times while probing codecs, before and after
 * the sound exists. The control block outlives every callback;
 * it is freed by the final close after creation, or by the
 * creator on failure. The stream itself (thread + ring) is torn
 * down on the last close either way. */
struct tga_net_control {
	std::shared_ptr<tga_net_stream> s;
	std::atomic<int> opens{0};
	std::atomic<bool> created{false};
};

#if !defined(_WIN32)
namespace tga_net_curl {
/* Minimal libcurl ABI, resolved at runtime. Option numbers are
 * libcurl's public constants. */
typedef void* (*easy_init_fn)();
typedef int (*easy_setopt_fn)(void*, int, ...);
typedef int (*easy_perform_fn)(void*);
typedef void (*easy_cleanup_fn)(void*);
typedef int (*easy_getinfo_fn)(void*, int, ...);
typedef void* (*slist_append_fn)(void*, const char*);
typedef void (*slist_free_fn)(void*);
typedef int (*global_init_fn)(long);

struct api {
	void* lib = nullptr;
	easy_init_fn easy_init = nullptr;
	easy_setopt_fn easy_setopt = nullptr;
	easy_perform_fn easy_perform = nullptr;
	easy_cleanup_fn easy_cleanup = nullptr;
	easy_getinfo_fn easy_getinfo = nullptr;
	slist_append_fn slist_append = nullptr;
	slist_free_fn slist_free_all = nullptr;
	bool ok = false;
};

static api& load() {
	static api a;
	static bool tried = false;
	if (tried) return a;
	tried = true;
	const char* names[] = {"libcurl.so.4", "libcurl.so",
		"libcurl-gnutls.so.4", nullptr};
	for (int i = 0; names[i] && !a.lib; i++)
		a.lib = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
	if (!a.lib) return a;
	global_init_fn global_init = (global_init_fn)dlsym(a.lib,
		"curl_global_init");
	if (global_init) global_init(3 /* CURL_GLOBAL_ALL */);
	a.easy_init = (easy_init_fn)dlsym(a.lib, "curl_easy_init");
	a.easy_setopt = (easy_setopt_fn)dlsym(a.lib, "curl_easy_setopt");
	a.easy_perform = (easy_perform_fn)dlsym(a.lib, "curl_easy_perform");
	a.easy_cleanup = (easy_cleanup_fn)dlsym(a.lib, "curl_easy_cleanup");
	a.easy_getinfo = (easy_getinfo_fn)dlsym(a.lib, "curl_easy_getinfo");
	a.slist_append = (slist_append_fn)dlsym(a.lib, "curl_slist_append");
	a.slist_free_all = (slist_free_fn)dlsym(a.lib, "curl_slist_free_all");
	a.ok = a.easy_init && a.easy_setopt && a.easy_perform
		&& a.easy_cleanup && a.easy_getinfo;
	return a;
}

static size_t write_cb(char* ptr, size_t size, size_t nmemb,
	void* userdata) {
	tga_net_stream* s = (tga_net_stream*)userdata;
	size_t n = size * nmemb;
	if (s->abort.load(std::memory_order_relaxed)) return 0;
	std::unique_lock<std::mutex> lock(s->m);
	/* Backpressure: never let the ring lap the reader. Radio is
	 * realtime; a fast server waits here instead of eating RAM. */
	while (!s->abort.load(std::memory_order_relaxed)
		&& s->buffered_locked() + n > tga_net_stream::RING - 65536)
		s->cv.wait_for(lock, std::chrono::milliseconds(100));
	if (s->abort.load(std::memory_order_relaxed)) return 0;
	for (size_t i = 0; i < n; i++) {
		s->buf[s->head] = (unsigned char)ptr[i];
		s->head = (s->head + 1) & (tga_net_stream::RING - 1);
	}
	s->written += n;
	lock.unlock();
	s->cv.notify_all();
	return n;
}

static int progress_cb(void* userdata, long long, long long,
	long long, long long) {
	tga_net_stream* s = (tga_net_stream*)userdata;
	return s->abort.load(std::memory_order_relaxed) ? 1 : 0;
}

static void worker_main(tga_net_stream* s) {
	api& a = load();
	void* curl = a.ok ? a.easy_init() : nullptr;
	if (!curl) {
		std::lock_guard<std::mutex> lock(s->m);
		s->failed = true;
		s->eof = true;
		s->cv.notify_all();
		return;
	}
	s->curl = curl;
	a.easy_setopt(curl, 10002 /* CURLOPT_URL */, s->url.c_str());
	a.easy_setopt(curl, 20011 /* CURLOPT_WRITEFUNCTION */,
		(void*)&write_cb);
	a.easy_setopt(curl, 10001 /* CURLOPT_WRITEDATA */, (void*)s);
	a.easy_setopt(curl, 52 /* CURLOPT_FOLLOWLOCATION */, 1L);
	a.easy_setopt(curl, 68 /* CURLOPT_MAXREDIRS */, 8L);
	a.easy_setopt(curl, 78 /* CURLOPT_CONNECTTIMEOUT */, 10L);
	a.easy_setopt(curl, 172 /* CURLOPT_NOSIGNAL */, 1L);
	a.easy_setopt(curl, 10018 /* CURLOPT_USERAGENT */,
		"NewWorld/0.1.0");
	a.easy_setopt(curl, 43 /* CURLOPT_NOPROGRESS */, 0L);
	a.easy_setopt(curl, 20219 /* CURLOPT_XFERINFOFUNCTION */,
		(void*)&progress_cb);
	a.easy_setopt(curl, 10057 /* CURLOPT_XFERINFODATA */, (void*)s);
	if (a.slist_append) {
		s->slist = a.slist_append(nullptr, "Icy-MetaData: 0");
		if (s->slist)
			a.easy_setopt(curl, 10023 /* CURLOPT_HTTPHEADER */,
				s->slist);
	}
	int rc = a.easy_perform(curl);
	long code = 0;
	a.easy_getinfo(curl, 2097154 /* CURLINFO_RESPONSE_CODE */, &code);
	{
		std::lock_guard<std::mutex> lock(s->m);
		if (!s->abort.load(std::memory_order_relaxed)
			&& (rc != 0 || code < 200 || code >= 400)
			&& s->written == 0)
			s->failed = true;
		s->eof = true;
	}
	s->cv.notify_all();
	if (s->slist && a.slist_free_all) a.slist_free_all(s->slist);
	s->slist = nullptr;
	a.easy_cleanup(curl);
	s->curl = nullptr;
}
} /* namespace tga_net_curl */

static FMOD_RESULT F_CALL tga_net_open(const char* name,
	unsigned int* filesize, void** handle, void* userdata) {
	tga_net_control* c = (tga_net_control*)userdata;
	if (!c || !name) return FMOD_ERR_FILE_NOTFOUND;
	if (c->opens.fetch_add(1) == 0) {
		/* First open, or a reopen after a probe close tore
		 * the transport down: start a fresh fetch. */
		tga_net_stream* old = c->s.get();
		if (old->worker.joinable()) old->worker.join();
		if (old->abort.load(std::memory_order_relaxed)
			|| old->eof)
			c->s = std::make_shared<tga_net_stream>();
		tga_net_stream* s = c->s.get();
		if (!s->worker.joinable()) {
			s->url = name;
			s->buf.assign(tga_net_stream::RING, 0);
			s->worker = std::thread(
				tga_net_curl::worker_main, s);
		}
	}
	*filesize = 0xFFFFFFFFu; /* a station has no end */
	*handle = c;
	return FMOD_OK;
}

static FMOD_RESULT F_CALL tga_net_close(void* handle, void*) {
	tga_net_control* c = (tga_net_control*)handle;
	if (!c) return FMOD_OK;
	if (c->opens.fetch_sub(1) <= 1) {
		tga_net_stream* s = c->s.get();
		s->abort.store(true, std::memory_order_relaxed);
		s->cv.notify_all();
		if (s->worker.joinable()) s->worker.join();
		if (c->created.load(std::memory_order_relaxed))
			delete c;
	}
	return FMOD_OK;
}

static FMOD_RESULT F_CALL tga_net_read(void* handle, void* buffer,
	unsigned int sizebytes, unsigned int* bytesread, void*) {
	tga_net_control* c = (tga_net_control*)handle;
	if (!c || !buffer || !bytesread) return FMOD_ERR_FILE_BAD;
	tga_net_stream* s = c->s.get();
	std::unique_lock<std::mutex> lock(s->m);
	/* Wait for data, but never forever: a station that stalls
	 * past the timeout is an honest EOF, not a frozen mixer. */
	auto deadline = std::chrono::steady_clock::now()
		+ std::chrono::seconds(10);
	size_t want = sizebytes < 32768 ? sizebytes : 32768;
	while (s->buffered_locked() < want && !s->eof
		&& !s->abort.load(std::memory_order_relaxed)) {
		if (s->cv.wait_until(lock, deadline)
			== std::cv_status::timeout)
			break;
	}
	size_t avail = s->buffered_locked();
	if (avail == 0) {
		*bytesread = 0;
		return FMOD_ERR_FILE_EOF;
	}
	size_t n = avail < sizebytes ? avail : sizebytes;
	size_t tail = (size_t)(s->read_pos & (tga_net_stream::RING - 1));
	size_t first = tga_net_stream::RING - tail;
	if (first > n) first = n;
	memcpy(buffer, &s->buf[tail], first);
	if (n > first) memcpy((char*)buffer + first, &s->buf[0], n - first);
	s->read_pos += n;
	*bytesread = (unsigned int)n;
	lock.unlock();
	s->cv.notify_all();
	return FMOD_OK;
}

static FMOD_RESULT F_CALL tga_net_seek(void* handle, unsigned int pos,
	void*) {
	tga_net_control* c = (tga_net_control*)handle;
	if (!c) return FMOD_ERR_FILE_BAD;
	tga_net_stream* s = c->s.get();
	std::lock_guard<std::mutex> lock(s->m);
	/* Seeking inside what is already buffered is free; seeking
	 * past the live edge or before the ring's memory is refused
	 * honestly instead of faking a position. */
	unsigned long long oldest = s->written > tga_net_stream::RING
		? s->written - tga_net_stream::RING : 0;
	if (pos < oldest || pos > s->written)
		return FMOD_ERR_FILE_COULDNOTSEEK;
	s->read_pos = pos;
	s->cv.notify_all();
	return FMOD_OK;
}

/* Open a station through the ring buffer. Returns the FMOD sound
 * or nullptr; on failure the transport is fully torn down. */
static FMOD_SOUND* tga_net_create_stream(FMOD_SYSTEM* system,
	const std::string& url, unsigned int decode_buffer_bytes) {
	if (!tga_net_curl::load().ok) return nullptr;
	tga_net_control* c = new tga_net_control();
	c->s = std::make_shared<tga_net_stream>();
	tga_net_stream* s = c->s.get();
	FMOD_CREATESOUNDEXINFO ex{};
	ex.cbsize = sizeof(ex);
	ex.filebuffersize = 64 * 1024;
	if (decode_buffer_bytes > 0)
		ex.decodebuffersize = decode_buffer_bytes;
	ex.fileuseropen = &tga_net_open;
	ex.fileuserclose = &tga_net_close;
	ex.fileuserread = &tga_net_read;
	ex.fileuserseek = &tga_net_seek;
	ex.fileuserdata = c;
	FMOD_SOUND* snd = nullptr;
	if (FMOD_System_CreateStream(system, url.c_str(),
		FMOD_LOOP_OFF | FMOD_2D | FMOD_CREATESTREAM, &ex, &snd)
		!= FMOD_OK || !snd) {
		/* FMOD may or may not have opened (and closed) the
		 * file while failing; either way the control is
		 * still ours because created was never set. */
		s->abort.store(true, std::memory_order_relaxed);
		s->cv.notify_all();
		if (s->worker.joinable()) s->worker.join();
		delete c;
		return nullptr;
	}
	c->created.store(true, std::memory_order_relaxed);
	/* A dead station must fail here, on the caller's worker
	 * thread, not later as silence: wait for first audio bytes
	 * or an honest failure, bounded. */
	{
		s = c->s.get();
		std::unique_lock<std::mutex> lock(s->m);
		auto deadline = std::chrono::steady_clock::now()
			+ std::chrono::seconds(12);
		while (s->written < 16384 && !s->eof) {
			if (s->cv.wait_until(lock, deadline)
				== std::cv_status::timeout)
				break;
		}
		if (s->failed || s->written == 0) {
			lock.unlock();
			FMOD_Sound_Release(snd); /* final close frees c */
			return nullptr;
		}
	}
	return snd;
}
#endif /* !_WIN32 */
