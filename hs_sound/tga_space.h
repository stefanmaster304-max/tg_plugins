/* Position state shared between the game thread and the audio thread.
 *
 * This file knows nothing about FMOD or Steam Audio. The game thread writes;
 * the audio thread reads. Nothing is smoothed or filtered here: the previous
 * engine kept its own smoothing layer between the game and the spatialiser,
 * and every layer of that kind was eliminated as a suspect or found guilty.
 *
 * Atomics rather than a mutex, deliberately. The audio thread must never wait
 * on a lock the game thread holds - that is how an audio callback turns into a
 * hang. A relaxed load of a float is a read of whatever the game last wrote,
 * which is exactly what a spatialiser wants: the newest position, never a
 * blocked mixer.
 */

#pragma once
#include <atomic>
#include <cmath>
#include <memory>

/* Shared ownership, and the reason is a measured use-after-free.
 *
 * The DSP state holds a pointer to this snapshot and the audio thread reads
 * it every block. When it was a MEMBER of tga_sound, dropping the last script
 * handle to a playing sound ran close() - which leaves the DSP attached to a
 * channel still finishing its 10 ms stop fade - and then deleted the sound,
 * so the audio thread kept reading freed heap for the rest of the fade. The
 * hottest idiom in the game does exactly that:
 *
 *     sound@ s=sound(); s.load("step.wav"); s.set_position(x,y,z); s.play();
 *
 * with the handle dropping when the function returns. Every footstep.
 *
 * A shared_ptr makes the snapshot outlive whichever of the two goes first.
 * It is never dereferenced through the shared_ptr on the audio thread - the
 * DSP state holds its own copy, so the refcount cannot reach zero while a
 * callback is running. */
struct tga_space_snapshot {
	std::atomic<float> x{0.0f};
	std::atomic<float> y{0.0f};
	std::atomic<float> z{0.0f};
	std::atomic<bool> positioned{false};
	/* Pan, on the game's -100..100 scale, applied as a rotation of the
	direction rather than as a second pan law. See tga_pan_rotate. */
	std::atomic<float> pan{0.0f};
	/* The last two arguments of the game's set_position, carried per sound
	because the game runs several pools at once with different values.

	Each divides a reference distance, exactly as in legacy: volume_step
	divides the range (0.05 turns 125 units into 2500) and pan_step divides
	the distance at which the near-field blend saturates (3 units becomes 15
	at 0.2). 1.0 is the identity for both. */
	std::atomic<float> pan_step{1.0f};
	std::atomic<float> volume_step{1.0f};
	/* Where the occlusion lowpass should end up, in Hz. ZERO MEANS NO FILTER:
	the DSP bypasses it entirely rather than opening it to Nyquist, which is
	both cheaper and avoids the region where a biquad's coefficients degrade. */
	std::atomic<float> occ_cutoff{0.0f};
	/* The occlusion volume reduction as a LINEAR factor, kept apart from the
	game's own `volume` so the two cannot fight: the game restores its value on
	every update, and an engine that wrote there would see its reduction
	flicker. Multiplied into the distance attenuation instead. */
	std::atomic<float> occ_gain{1.0f};
	/* HRTF THIS SOUND: false routes it through the flat stereo path instead
	of the binaural one. Per sound AND global, combined with AND: the pool
	writes this on every spawn (sound_pool.nvgt set_hrtf(king_global_hrtf)),
	so one sound must not be able to undo the player's global choice. */
	std::atomic<bool> hrtf{true};
	/* REFLECTION SLOT, 0..63, or -1 for none. Written by the game thread's
	selection (tga_sim.h), read by the mixer thread to find this sound's
	IPLSource. An index is all that crosses threads; the mixer thread reaches
	the source only inside tga_sim_enter/leave. */
	std::atomic<int> refl_slot{-1};
	/* REFLECTION ENTRY, an index into the effect pool (tga_sim.h), or -1. The
	sound's DSP pushes its input into that entry's ring; the entry itself is
	rendered and rung out by the world DSP, so it outlives the sound. */
	std::atomic<int> refl_giris{-1};
	/* The bus the sound plays into (its root mixer's bus for a mixer sound),
	so its reflections follow that bus's volume and duck. 1 = world. */
	std::atomic<int> bus{1};
	/* STEAM DIRECT PATH (tga_sim.h): the direct simulation's occlusion and
	3-band transmission for this sound, written by the game thread after each
	direct run, values first and steam_ok last (release). steam_ok false means
	no simulated values yet (or none any more): the DSP then applies air
	absorption only. */
	std::atomic<float> steam_occ{1.0f};
	std::atomic<float> steam_tr0{1.0f};
	std::atomic<float> steam_tr1{1.0f};
	std::atomic<float> steam_tr2{1.0f};
	std::atomic<bool> steam_ok{false};
	/* Index in the simulator's registry, or -1. GAME THREAD ONLY. */
	int sim_reg = -1;
};

static std::atomic<float> g_tga_lx{0.0f};
static std::atomic<float> g_tga_ly{0.0f};
static std::atomic<float> g_tga_lz{0.0f};
static std::atomic<float> g_tga_lrot{0.0f};

static void tga_set_listener(double x, double y, double z, double rotation) {
	g_tga_lx.store((float)x, std::memory_order_relaxed);
	g_tga_ly.store((float)y, std::memory_order_relaxed);
	g_tga_lz.store((float)z, std::memory_order_relaxed);
	g_tga_lrot.store((float)rotation, std::memory_order_relaxed);
}

static double tga_listener_x() { return g_tga_lx.load(std::memory_order_relaxed); }
static double tga_listener_y() { return g_tga_ly.load(std::memory_order_relaxed); }
static double tga_listener_z() { return g_tga_lz.load(std::memory_order_relaxed); }
static double tga_listener_rotation() { return g_tga_lrot.load(std::memory_order_relaxed); }

/* Source direction in listener space, as a UNIT vector.
 *
 * Steam Audio's binaural effect takes a unit direction; handing it an
 * unnormalised vector makes its gain depend on the vector's length, which is
 * the direct effect's job and would then be applied twice.
 *
 * Axes: Steam Audio uses +x right, +y up, -z ahead. The listener's basis comes
 * from the game's own convention - ahead is {sin(rot), cos(rot), 0} and up is
 * {0, 0, 1}, so with rotation 0 the game's +y is forward and +x is to the
 * right.
 *
 * A source exactly at the listener has no direction at all: the difference
 * vector is zero and normalising it yields NaN. That matters more than it
 * sounds - a NaN entering a convolution poisons its internal state for good,
 * and it cannot be detected by a range check afterwards because every
 * comparison against NaN is false. Straight ahead is returned instead.
 */
/* Rotates a listener-space direction sideways by a pan value.
 *
 * This is how pan reaches the output: through the DIRECTION, so Steam Audio
 * produces an already-panned binaural image and no second pan law is applied
 * on top of a finished one. FMOD's channel panner would be exactly that
 * second law - it runs after this engine's DSP, which sits at the head of the
 * chain - and king applies it to every 3D sound unguarded
 * (sound_pool.nvgt:164). legacy avoids the problem by never running both: its
 * amplitude pan lives in a separate DSP whose comment is "no hrtf positional
 * dsp". Folding pan into the direction avoids it by construction instead.
 *
 * Steam Audio's listener space has +X right, +Y up and -Z forward, so this is
 * a rotation about the up axis: forward (0,0,-1) becomes (sin t, 0, -cos t).
 *
 * pan -100..100 maps to -90..+90 degrees. The game only ever uses +/-20 and
 * +/-25 (buffer navigation and menu sounds), which become +/-18 and +/-22.5
 * degrees - clearly lateral without being extreme. Those sounds are
 * stationary, so their direction is otherwise degenerate and they sit dead
 * centre; this is the whole gain. */
static void tga_pan_rotate(float pan, float& ox, float& oy, float& oz) {
	if (pan == 0.0f) return;
	if (pan < -100.0f) pan = -100.0f;
	if (pan > 100.0f) pan = 100.0f;
	const float t = pan * 0.9f * 0.01745329251994329577f;
	const float c = cosf(t), s = sinf(t);
	const float nx = ox * c - oz * s;
	const float nz = ox * s + oz * c;
	ox = nx;
	oz = nz;
	/* Renormalised rather than trusted: a rotation preserves length in exact
	arithmetic, and the binaural effect is handed this vector directly. */
	const float len = sqrtf(ox * ox + oy * oy + oz * oz);
	if (len > 1e-6f) { ox /= len; oy /= len; oz /= len; }
	else { ox = 0.0f; oy = 0.0f; oz = -1.0f; }
}

static void tga_relative_direction(float sx, float sy, float sz,
	float& ox, float& oy, float& oz) {
	const float lx = g_tga_lx.load(std::memory_order_relaxed);
	const float ly = g_tga_ly.load(std::memory_order_relaxed);
	const float lz = g_tga_lz.load(std::memory_order_relaxed);
	const float rot = g_tga_lrot.load(std::memory_order_relaxed);

	const float dx = sx - lx;
	const float dy = sy - ly;
	const float dz = sz - lz;

	const float ax = sinf(rot), ay = cosf(rot);
	/* right = ahead rotated -90 degrees in the xy plane */
	const float rx = ay, ry = -ax;

	const float px = dx * rx + dy * ry;
	const float py = dz;
	const float pz = -(dx * ax + dy * ay);

	/* PRE-SCALE BEFORE SQUARING.
	
	MEASURED: without this, a coordinate of 2e19 - finite, representable,
	reachable from any script arithmetic with a near-zero divisor - squares to
	infinity in float32. len becomes inf, px/len becomes 0, and the guard
	below passes because inf > 1e-6 is true. A ZERO-LENGTH direction then
	entered the binaural effect and it emitted output not derived from its
	input: peak 1.000000 with RMS 0.968 in both ears, a sustained clipped
	blast from a source whose own attenuation was exactly 0. For a player in
	headphones that is a safety problem, not a wrong sound.
	
	Dividing by the largest component first keeps the squares inside float32
	for any finite input, and costs three fabs and a divide. */
	float enb = fabsf(px);
	if (fabsf(py) > enb) enb = fabsf(py);
	if (fabsf(pz) > enb) enb = fabsf(pz);
	float qx = px, qy = py, qz = pz;
	if (enb > 1.0f) { qx = px / enb; qy = py / enb; qz = pz / enb; }

	const float len = sqrtf(qx * qx + qy * qy + qz * qz);
	/* Written as !(len > eps) so a NaN length also takes the safe branch:
	NaN > eps is false, and so is NaN <= eps. An infinite length cannot reach
	here any more, but the form is kept because an infinite or NaN INPUT
	still produces NaN through the basis multiply above. */
	if (!(len > 1e-6f)) { ox = 0.0f; oy = 0.0f; oz = -1.0f; return; }
	ox = qx / len; oy = qy / len; oz = qz / len;
	/* Last line of defence: the result must be a unit vector. Anything else
	means an input this function did not anticipate, and handing a non-unit
	direction to Steam Audio makes its gain depend on the vector length. */
	const float son = ox * ox + oy * oy + oz * oz;
	if (!(son > 0.9f && son < 1.1f)) { ox = 0.0f; oy = 0.0f; oz = -1.0f; }
}

/* Script-facing single components of the direction.
 *
 * Test and diagnostic surface. A test that had to infer the direction from a
 * rendered stereo file would be reading HRTF gains, not the vector, and could
 * not distinguish a wrong axis from a quiet one. The game also wants this: the
 * previous engine needed a dump key added mid-hunt to answer "where does the
 * engine think this sound is", and it is cheaper to have the query from the
 * start than to add it under pressure. */
static double tga_dir_x(double sx, double sy, double sz) {
	float a, b, c;
	tga_relative_direction((float)sx, (float)sy, (float)sz, a, b, c);
	return a;
}
static double tga_dir_y(double sx, double sy, double sz) {
	float a, b, c;
	tga_relative_direction((float)sx, (float)sy, (float)sz, a, b, c);
	return b;
}
static double tga_dir_z(double sx, double sy, double sz) {
	float a, b, c;
	tga_relative_direction((float)sx, (float)sy, (float)sz, a, b, c);
	return c;
}
