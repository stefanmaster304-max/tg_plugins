#pragma once

/* OPUS: THE CODEC HALF OF VOICE CHAT.
 *
 * The game's chain is microphone -> opus_encode -> network (channel 8) ->
 * opus_decode -> sound.push_memory -> spatialised playback. This file is the
 * middle two links. Every one of them was a stub, which is why pressing the
 * push-to-talk key played mike_on.ogg and said "voice transmitting"
 * (mainloop.nvgt) while nothing left the machine.
 *
 * !!! AN ID CAN NEVER BE ZERO !!! netloop.nvgt:7 reads
 * "if (g_voice_encoder_id == 0)" as "not created yet" and tries again EVERY
 * FRAME while the player talks. The stub returned 0, so that branch ran
 * forever. Ids here start at 1 and the test asserts it.
 *
 * !!! FRAMING IS OURS, AND IT IS A REAL DECISION !!! Opus encodes fixed
 * frames (20 ms = 960 samples at 48 kHz) and a microphone hands over whatever
 * the capture buffer happened to hold. Three ways out: refuse odd sizes (the
 * game would lose audio), pad with silence (clicks and drift), or buffer the
 * remainder and emit whole frames. The third is what a voice codec wants, so
 * the encoder keeps a queue and writes
 *
 *     [uint16 length little endian][opus frame] ...
 *
 * pairs into its output, and the decoder reads the same shape. Both ends are
 * ours (the game hands the string straight from opus_encode into a packet and
 * from the packet into opus_decode), so a private framing is legitimate - but
 * it is NOT a silent assumption: t_opus measures that 30 ms produces one
 * frame, that the leftover 10 ms completes the next one, and that 5 ms alone
 * produces nothing at all.
 *
 * A malformed packet returns an empty string rather than tearing anything
 * down, because the game says so in its own words at voice_chat.nvgt:195: one
 * undecodable packet must not kill the stream. The test feeds it garbage and
 * then checks the SAME decoder still works.
 *
 * VOIP and not AUDIO as the application: this is speech over a lossy channel,
 * and OPUS_APPLICATION_VOIP is what Opus documents for it. */

#include <opus/opus.h>

#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

/* 120 ms at 48 kHz stereo is the largest frame Opus can return, so a decode
buffer of that size can never be overrun by a well-formed packet. */
static const int TGA_OPUS_EN_BUYUK_ORNEK = 5760 * 2;

struct tga_opus_kodlayici {
	OpusEncoder* e = nullptr;
	int oran = 48000;
	int kanal = 1;
	int cerceve = 960;              /* samples per channel */
	std::vector<opus_int16> kuyruk; /* interleaved leftover between calls */
};

struct tga_opus_cozucu {
	OpusDecoder* d = nullptr;
	int oran = 48000;
	int kanal = 1;
};

static std::mutex g_tga_opus_kilit;
static std::map<int, tga_opus_kodlayici*> g_tga_opus_enc;
static std::map<int, tga_opus_cozucu*> g_tga_opus_dec;
/* Shared counter for both tables: an id is never ambiguous in a log, and the
game's "0 means not created" stays true for both. */
static int g_tga_opus_sonraki_id = 1;

static bool tga_opus_oran_gecerli(int oran) {
	return oran == 8000 || oran == 12000 || oran == 16000 || oran == 24000 || oran == 48000;
}

/* Opus accepts 2.5, 5, 10, 20, 40 and 60 ms. 2.5 is left out: it is not a
whole number of samples at every supported rate, and nothing asks for it. */
static bool tga_opus_cerceve_gecerli(int ms) {
	return ms == 5 || ms == 10 || ms == 20 || ms == 40 || ms == 60;
}

static int tga_opus_encoder_create(int oran, int kanal, int bitrate, int cerceve_ms) {
	if (!tga_opus_oran_gecerli(oran) || kanal < 1 || kanal > 2) return 0;
	if (!tga_opus_cerceve_gecerli(cerceve_ms)) cerceve_ms = 20;
	int hata = 0;
	OpusEncoder* e = opus_encoder_create(oran, kanal, OPUS_APPLICATION_VOIP, &hata);
	if (!e || hata != OPUS_OK) {
		if (e) opus_encoder_destroy(e);
		return 0;
	}
	if (bitrate > 0) opus_encoder_ctl(e, OPUS_SET_BITRATE(bitrate));
	tga_opus_kodlayici* k = new tga_opus_kodlayici();
	k->e = e;
	k->oran = oran;
	k->kanal = kanal;
	k->cerceve = (oran / 1000) * cerceve_ms;
	std::lock_guard<std::mutex> kilit(g_tga_opus_kilit);
	const int id = g_tga_opus_sonraki_id++;
	g_tga_opus_enc[id] = k;
	return id;
}

static int tga_opus_decoder_create(int oran, int kanal, int /*cerceve_ms*/) {
	if (!tga_opus_oran_gecerli(oran) || kanal < 1 || kanal > 2) return 0;
	int hata = 0;
	OpusDecoder* d = opus_decoder_create(oran, kanal, &hata);
	if (!d || hata != OPUS_OK) {
		if (d) opus_decoder_destroy(d);
		return 0;
	}
	tga_opus_cozucu* c = new tga_opus_cozucu();
	c->d = d;
	c->oran = oran;
	c->kanal = kanal;
	std::lock_guard<std::mutex> kilit(g_tga_opus_kilit);
	const int id = g_tga_opus_sonraki_id++;
	g_tga_opus_dec[id] = c;
	return id;
}

static tga_opus_kodlayici* tga_opus_enc_bul(int id) {
	std::map<int, tga_opus_kodlayici*>::iterator i = g_tga_opus_enc.find(id);
	return i == g_tga_opus_enc.end() ? nullptr : i->second;
}
static tga_opus_cozucu* tga_opus_dec_bul(int id) {
	std::map<int, tga_opus_cozucu*>::iterator i = g_tga_opus_dec.find(id);
	return i == g_tga_opus_dec.end() ? nullptr : i->second;
}

static bool tga_opus_encoder_destroy(int id) {
	std::lock_guard<std::mutex> kilit(g_tga_opus_kilit);
	std::map<int, tga_opus_kodlayici*>::iterator i = g_tga_opus_enc.find(id);
	if (i == g_tga_opus_enc.end()) return false;
	if (i->second->e) opus_encoder_destroy(i->second->e);
	delete i->second;
	g_tga_opus_enc.erase(i);
	return true;
}

static bool tga_opus_decoder_destroy(int id) {
	std::lock_guard<std::mutex> kilit(g_tga_opus_kilit);
	std::map<int, tga_opus_cozucu*>::iterator i = g_tga_opus_dec.find(id);
	if (i == g_tga_opus_dec.end()) return false;
	if (i->second->d) opus_decoder_destroy(i->second->d);
	delete i->second;
	g_tga_opus_dec.erase(i);
	return true;
}

static bool tga_opus_encoder_reset(int id) {
	std::lock_guard<std::mutex> kilit(g_tga_opus_kilit);
	tga_opus_kodlayici* k = tga_opus_enc_bul(id);
	if (!k || !k->e) return false;
	/* The queue goes too: leftover samples from before a reset belong to the
	stream that was reset away. */
	k->kuyruk.clear();
	return opus_encoder_ctl(k->e, OPUS_RESET_STATE) == OPUS_OK;
}

static bool tga_opus_decoder_reset(int id) {
	std::lock_guard<std::mutex> kilit(g_tga_opus_kilit);
	tga_opus_cozucu* c = tga_opus_dec_bul(id);
	if (!c || !c->d) return false;
	return opus_decoder_ctl(c->d, OPUS_RESET_STATE) == OPUS_OK;
}

static std::string tga_opus_encode(int id, const std::string& pcm) {
	std::lock_guard<std::mutex> kilit(g_tga_opus_kilit);
	tga_opus_kodlayici* k = tga_opus_enc_bul(id);
	if (!k || !k->e) return std::string();
	/* 16 bit host order, which is what the microphone hands over and what
	push_memory takes on the other side - one format end to end. An odd
	trailing byte would desynchronise every later frame, so it is dropped
	rather than carried. */
	const size_t ornek = pcm.size() / 2;
	if (ornek) {
		const size_t eski = k->kuyruk.size();
		k->kuyruk.resize(eski + ornek);
		std::memcpy(k->kuyruk.data() + eski, pcm.data(), ornek * 2);
	}
	const size_t blok = (size_t)k->cerceve * (size_t)k->kanal;
	if (!blok) return std::string();
	std::string cikti;
	unsigned char paket[4000];
	size_t yer = 0;
	while (k->kuyruk.size() - yer >= blok) {
		const opus_int32 n = opus_encode(k->e, k->kuyruk.data() + yer, k->cerceve,
			paket, (opus_int32)sizeof(paket));
		yer += blok;
		if (n <= 0) continue;   /* a refused frame is dropped, the stream goes on */
		const unsigned int u = (unsigned int)n;
		cikti.push_back((char)(unsigned char)(u & 0xFF));
		cikti.push_back((char)(unsigned char)((u >> 8) & 0xFF));
		cikti.append((const char*)paket, (size_t)n);
	}
	if (yer) k->kuyruk.erase(k->kuyruk.begin(), k->kuyruk.begin() + yer);
	return cikti;
}

static std::string tga_opus_decode(int id, const std::string& veri) {
	std::lock_guard<std::mutex> kilit(g_tga_opus_kilit);
	tga_opus_cozucu* c = tga_opus_dec_bul(id);
	if (!c || !c->d) return std::string();
	std::string cikti;
	std::vector<opus_int16> tampon((size_t)TGA_OPUS_EN_BUYUK_ORNEK);
	size_t p = 0;
	while (p + 2 <= veri.size()) {
		const unsigned int uzunluk = (unsigned char)veri[p] | ((unsigned char)veri[p + 1] << 8);
		p += 2;
		/* A length that runs past the end means this is not our framing -
		stop and hand back whatever decoded cleanly. Returning nothing on a
		partly good packet would throw away audible speech. */
		if (uzunluk == 0 || p + uzunluk > veri.size()) break;
		const int n = opus_decode(c->d, (const unsigned char*)veri.data() + p, (opus_int32)uzunluk,
			tampon.data(), TGA_OPUS_EN_BUYUK_ORNEK / c->kanal, 0);
		p += uzunluk;
		if (n <= 0) break;
		cikti.append((const char*)tampon.data(), (size_t)n * (size_t)c->kanal * 2);
	}
	return cikti;
}

/* The six setters each get their own function. In the stub they all pointed at
ONE body, so bitrate and complexity were indistinguishable - the kind of thing
that looks wired and silently is not. t_opus separates them by measuring that
a lower bitrate actually produces smaller packets. */
static bool tga_opus_enc_ctl_i(int id, int istek, int deger) {
	std::lock_guard<std::mutex> kilit(g_tga_opus_kilit);
	tga_opus_kodlayici* k = tga_opus_enc_bul(id);
	if (!k || !k->e) return false;
	int sonuc = OPUS_INTERNAL_ERROR;
	switch (istek) {
	case 0: sonuc = opus_encoder_ctl(k->e, OPUS_SET_BITRATE(deger)); break;
	case 1: sonuc = opus_encoder_ctl(k->e, OPUS_SET_COMPLEXITY(deger)); break;
	case 2: sonuc = opus_encoder_ctl(k->e, OPUS_SET_PACKET_LOSS_PERC(deger)); break;
	case 3: sonuc = opus_encoder_ctl(k->e, OPUS_SET_SIGNAL(deger)); break;
	default: break;
	}
	return sonuc == OPUS_OK;
}
static bool tga_opus_enc_set_bitrate(int id, int v) { return tga_opus_enc_ctl_i(id, 0, v); }
static bool tga_opus_enc_set_complexity(int id, int v) {
	if (v < 0) v = 0;
	if (v > 10) v = 10;
	return tga_opus_enc_ctl_i(id, 1, v);
}
static bool tga_opus_enc_set_packet_loss(int id, int v) {
	if (v < 0) v = 0;
	if (v > 100) v = 100;
	return tga_opus_enc_ctl_i(id, 2, v);
}
static bool tga_opus_enc_set_signal(int id, int v) { return tga_opus_enc_ctl_i(id, 3, v); }
static bool tga_opus_enc_set_fec(int id, bool v) {
	std::lock_guard<std::mutex> kilit(g_tga_opus_kilit);
	tga_opus_kodlayici* k = tga_opus_enc_bul(id);
	if (!k || !k->e) return false;
	return opus_encoder_ctl(k->e, OPUS_SET_INBAND_FEC(v ? 1 : 0)) == OPUS_OK;
}
static bool tga_opus_enc_set_dtx(int id, bool v) {
	std::lock_guard<std::mutex> kilit(g_tga_opus_kilit);
	tga_opus_kodlayici* k = tga_opus_enc_bul(id);
	if (!k || !k->e) return false;
	return opus_encoder_ctl(k->e, OPUS_SET_DTX(v ? 1 : 0)) == OPUS_OK;
}
