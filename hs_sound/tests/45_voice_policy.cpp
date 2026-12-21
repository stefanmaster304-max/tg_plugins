/* 45_voice_policy.cpp - before/after measurement for
 * hs_voice_policy.h. Standalone: g++ -O2 -o /tmp/vp 45_voice_policy.cpp
 * "Before" replicates the current hs_core.h ranking exactly
 * (score = volume * (loop?1:4), ties to newest, re-ranked per
 * block, no priority, no hysteresis, instant virtualise switch).
 */
#include "../core/hs_voice_policy.h"
#include <algorithm>
#include <cstdio>
#include <vector>
using namespace hsvoice;

struct V { float vol; bool loop; int prio; int rank; unsigned long long seq; bool real; };

static float score_before(const V& v) { return v.vol * (v.loop ? 1.0f : 4.0f); }
static float score_after(const V& v) {
	return voice_score(v.vol, v.loop, v.prio, v.real, v.rank);
}
static void rank_block(std::vector<V>& vs, int cap, bool after) {
	std::vector<V*> r;
	for (auto& v : vs) r.push_back(&v);
	std::nth_element(r.begin(), r.begin() + cap, r.end(),
		[&](V* a, V* b) {
			float sa = after ? score_after(*a) : score_before(*a);
			float sb = after ? score_after(*b) : score_before(*b);
			if (sa != sb) return sa > sb;
			return a->seq > b->seq;
		});
	for (size_t i = 0; i < r.size(); i++) r[i]->real = (int)i < cap;
}

int main() {
	int fails = 0;
	/* 1. Flip-flop at the cap: 63 steady loops + 2 borderline
	 * loops whose volumes oscillate +-10% around each other
	 * (NPC steps / ambience breathing), cap 64, 1000 blocks. */
	for (int after = 0; after <= 1; after++) {
		std::vector<V> vs;
		for (int i = 0; i < 63; i++) vs.push_back({0.9f, true, HS_PRIO_WORLD, 0, (unsigned long long)i, true});
		vs.push_back({0.50f, true, HS_PRIO_WORLD, 0, 100, true});
		vs.push_back({0.50f, true, HS_PRIO_WORLD, 0, 101, false});
		int flips = 0; bool prev = true;
		for (int b = 0; b < 1000; b++) {
			float osc = 1.0f + 0.10f * ((b % 2) ? 1.0f : -1.0f);
			vs[63].vol = 0.50f * osc;
			vs[64].vol = 0.50f / osc;
			rank_block(vs, 64, after);
			if (vs[63].real != prev) flips++;
			prev = vs[63].real;
		}
		std::printf("%s flip-flops in 1000 blocks: %d\n",
			    after ? "after " : "before", flips);
		if (after && flips > 2) fails++;
		if (!after && flips < 100) fails++; /* sanity: problem is real */
	}
	/* 2. Quiet critical cue vs 64 loud ambience loops. */
	for (int after = 0; after <= 1; after++) {
		std::vector<V> vs;
		for (int i = 0; i < 64; i++) vs.push_back({0.8f, true, HS_PRIO_WORLD, 0, (unsigned long long)i, true});
		vs.push_back({0.05f, false, HS_PRIO_CRITICAL, 0, 200, false});
		rank_block(vs, 64, after);
		std::printf("%s quiet critical cue real: %s\n",
			    after ? "after " : "before", vs[64].real ? "yes" : "NO (virtualised)");
		if (after && !vs[64].real) fails++;
	}
	/* 3. Twenty identical loud loops vs 50 distinct world loops,
	 * cap 64: how many distinct sounds survive? */
	for (int after = 0; after <= 1; after++) {
		std::vector<V> vs;
		for (int i = 0; i < 20; i++) vs.push_back({0.9f, true, HS_PRIO_WORLD, i, (unsigned long long)i, true});
		for (int i = 0; i < 50; i++) vs.push_back({0.6f, true, HS_PRIO_WORLD, 0, (unsigned long long)(100 + i), true});
		rank_block(vs, 64, after);
		int distinct = 0, copies = 0;
		for (int i = 0; i < 20; i++) if (vs[i].real) copies++;
		for (int i = 20; i < 70; i++) if (vs[i].real) distinct++;
		std::printf("%s identical copies real: %d/20, distinct real: %d/50\n",
			    after ? "after " : "before", copies, distinct);
		if (after && distinct <= 44) fails++;
	}
	/* 4. Neutrality: WORLD/default score equals today's score
	 * when not incumbent and first copy. */
	float a = voice_score(0.37f, false, HS_PRIO_WORLD, false, 0);
	float b = 0.37f * 4.0f;
	std::printf("neutral default score: %.6f vs today %.6f\n", a, b);
	if (a != b) fails++;
	/* 5. Fade: monotonic, settles in 240 samples, never boosts. */
	VoiceFade f; f.set_real(false);
	float prev = 1.0f; int n = 0; bool mono = true;
	while (!f.settled() && n < 10000) { float g = f.step(); if (g > prev || g < 0.0f) mono = false; prev = g; n++; }
	std::printf("virtualise fade: %d samples, monotonic=%s, final=%.3f\n", n, mono ? "yes" : "NO", prev);
	if (!mono || n != 240 || prev != 0.0f) fails++;
	std::printf(fails ? "FAIL %d\n" : "PASS all\n", fails);
	return fails ? 1 : 0;
}
