/* HS Sound - spatial audio engine (formerly tg_audio).
 *
 * Renamed and adopted by Jardel with the original author erray007's
 * authorization; original credit to erray007 is kept. The tga_* script
 * API remains as compatibility aliases for existing games.
 *
 * Written from scratch. Nothing is carried over from king_audio_engine;
 * legacy_sound is read as a design reference for the Steam Audio call order
 * only. See docs/superpowers/specs/2026-10-05-tg-audio-yeni-motor-design.md
 */

#include <cstdlib>
#include <string>
#include "../../src/nvgt_plugin.h"
/* string[] returns (a pack file list) need the script array type. The
SConscript already compiles ASAddon/plugin/scriptarray.cpp for exactly this. */
#include "scriptarray.h"

/* The script engine, kept from plugin_main. Needed to build a string array
 * for a pack's file list; see tga_pack_list_array. */
static asIScriptEngine* g_tga_as_engine = nullptr;
#include "tga_stub.h"
#include "tga_engine.h"
#include "tga_capture.h"
#include "tga_env.h"
#include "tga_render.h"
#include "tga_scene.h"
#include "tga_sim.h"
#include "tga_space.h"
#include "tga_dsp.h"
#include "tga_kaydirma.h"
#include "tga_pack.h"
/* Efekt tablosu sesten ONCE: tga_sound uyeleri icinde tga_fx_kayit tutuyor. */
#include "tga_fx.h"
#include "tga_mikser.h"
#include "tga_sound.h"
#include "tga_oyun_api.h"
#include "tga_opus.h"
#include "tga_push.h"
#include "tga_mikrofon.h"
#include "tga_ses_sohbeti.h"
#include "tga_uyum.h"

static std::string tga_version() { return "HS Sound 0.4"; }


plugin_main(nvgt_plugin_shared* shared) {
	prepare_plugin(shared);
	tga_dsp_init_desc();
	asIScriptEngine* e = shared->script_engine;
	/* Kept for the one place that needs the engine outside registration:
	building a string array for a pack file list. */
	g_tga_as_engine = e;

	/* THE ARRAY ADDON NEEDS ITS ALLOCATOR SET, and without this line any
	string[] return crashes the host with a bare system exception.
	
	In a DLL plugin nvgt_plugin.h declares asAllocMem and asFreeMem as global
	function POINTERS that prepare_plugin() fills in. scriptarray.cpp then
	does `static asALLOCFUNC_t userAlloc = asAllocMem;` - a static
	initialiser, which runs when the DLL loads, long before prepare_plugin.
	So the addon captures nullptr and CScriptArray::Create calls it.
	
	Found by bisection after the crash gave nothing away: a diagnostic showed
	the engine pointer valid, both array type spellings resolving, and the
	directory walk returning three files, which left only Create itself. The
	user then pointed out that the same crash had already been fixed twice in
	this codebase - king_audio_engine.cpp:599 and map_system.cpp:1299 both
	carry this exact line. Worth the comment, because nothing about the
	symptom points at an allocator. */
	CScriptArray::SetMemoryFunctions(std::malloc, std::free);
	e->RegisterGlobalFunction("string hs_sound_version()", asFUNCTION(tga_version), asCALL_CDECL);
	e->RegisterGlobalFunction("string tg_audio_version()", asFUNCTION(tga_version), asCALL_CDECL);
	/* HS Sound names for the core entry points; tga_* below stay as aliases. */
	e->RegisterGlobalFunction("string hs_last_init_error()", asFUNCTION(tga_last_init_error), asCALL_CDECL);
	e->RegisterGlobalFunction("string hs_output_diag()", asFUNCTION(hs_output_diag), asCALL_CDECL);
	e->RegisterGlobalFunction("bool hs_engine_init()", asFUNCTION(tga_engine_init), asCALL_CDECL);
	e->RegisterGlobalFunction("void hs_engine_shutdown()", asFUNCTION(tga_engine_shutdown), asCALL_CDECL);
	e->RegisterGlobalFunction("void hs_update()", asFUNCTION(tga_update), asCALL_CDECL);
	e->RegisterGlobalFunction("bool hs_set_hrtf_sofa(const string&in, double)", asFUNCTION(tga_set_hrtf_sofa), asCALL_CDECL);
	e->RegisterGlobalFunction("void hs_set_hrtf_presence(double, double)", asFUNCTION(tga_set_hrtf_presence), asCALL_CDECL);
	e->RegisterGlobalFunction("double hs_get_hrtf_presence_db()", asFUNCTION(tga_get_hrtf_presence_db), asCALL_CDECL);
	e->RegisterGlobalFunction("int hs_hrtf_status()", asFUNCTION(tga_hrtf_status), asCALL_CDECL);
	e->RegisterGlobalFunction("string hs_hrtf_current()", asFUNCTION(tga_hrtf_current), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_engine_init()", asFUNCTION(tga_engine_init), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_engine_shutdown()", asFUNCTION(tga_engine_shutdown), asCALL_CDECL);
	e->RegisterGlobalFunction("bool get_TGA_AVAILABLE() property", asFUNCTION(tga_available), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_sample_rate()", asFUNCTION(tga_sample_rate), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_block_size()", asFUNCTION(tga_block_size), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_playing_channels()", asFUNCTION(tga_playing_channels), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_real_channels()", asFUNCTION(tga_real_channels), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_cpu_dsp()", asFUNCTION(tga_cpu_dsp), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_cpu_update()", asFUNCTION(tga_cpu_update), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_cpu_stream()", asFUNCTION(tga_cpu_stream), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_max_channels(int)", asFUNCTION(tga_set_max_channels), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_get_max_channels()", asFUNCTION(tga_get_max_channels), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_software_channels(int)", asFUNCTION(tga_set_software_channels), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_get_software_channels()", asFUNCTION(tga_get_software_channels), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_engine_init_offline(const string&in)", asFUNCTION(tga_engine_init_offline), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_render(int)", asFUNCTION(tga_render), asCALL_CDECL);
	/* Blocks only, no simulator frame first: a device's mixer between frames. */
	e->RegisterGlobalFunction("void tga_render_mix(int)", asFUNCTION(tga_render_mix), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_update()", asFUNCTION(tga_update), asCALL_CDECL);
	/* Duraklatma fade uzunlugu (ms): olcumle secildi, bkz. tga_sound.h pause. */
	e->RegisterGlobalFunction("void tga_set_pause_fade_ms(int)", asFUNCTION(tga_set_pause_fade_ms), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_get_pause_fade_ms()", asFUNCTION(tga_get_pause_fade_ms), asCALL_CDECL);
	/* Kac kez push_memory tamponu bosaldi. "Ses kesik kesik geliyor"
	raporunu tahminden ayirmanin tek yolu bir sayi. */
	e->RegisterGlobalFunction("double tga_push_underruns()", asFUNCTION(tga_push_underruns), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_push_underruns_reset()", asFUNCTION(tga_push_underruns_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_phonon_ready()", asFUNCTION(tga_phonon_ready), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_phonon_frame_size()", asFUNCTION(tga_phonon_frame_size), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_phonon_sample_rate()", asFUNCTION(tga_phonon_sample_rate), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_hrtf_rms(bool)", asFUNCTION(tga_set_hrtf_rms), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_get_hrtf_rms()", asFUNCTION(tga_get_hrtf_rms), asCALL_CDECL);
	/* HRTF profiles: empty path = built-in default. Load is async;
	 * tga_hrtf_status: 0 applied, 1 loading, 2 failed (old kept). */
	e->RegisterGlobalFunction("bool tga_set_hrtf_sofa(const string&in, double)", asFUNCTION(tga_set_hrtf_sofa), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_hrtf_presence(double, double)", asFUNCTION(tga_set_hrtf_presence), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_get_hrtf_presence_db()", asFUNCTION(tga_get_hrtf_presence_db), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_get_hrtf_presence_makeup_db()", asFUNCTION(tga_get_hrtf_presence_makeup_db), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_hrtf_status()", asFUNCTION(tga_hrtf_status), asCALL_CDECL);
	e->RegisterGlobalFunction("string tga_hrtf_current()", asFUNCTION(tga_hrtf_current), asCALL_CDECL);
	/* The Steam Audio scene, see tga_scene.h. tga_scene_generation is the
	diagnostic a test reads to prove a commit happened. */
	e->RegisterGlobalFunction("bool sound_scene_add_acoustic(const string &in, float, float, float, float, float, float, float)", asFUNCTION(tga_scene_add_acoustic), asCALL_CDECL);
	e->RegisterGlobalFunction("bool sound_scene_add_box(int, float, float, float, float, float, float, const string &in)", asFUNCTION(tga_scene_add_box), asCALL_CDECL);
	e->RegisterGlobalFunction("bool sound_scene_remove_box(int)", asFUNCTION(tga_scene_remove_box), asCALL_CDECL);
	e->RegisterGlobalFunction("void sound_scene_reset()", asFUNCTION(tga_scene_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("int sound_scene_box_count()", asFUNCTION(tga_scene_box_count), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_scene_scale(float) property", asFUNCTION(tga_scene_set_scale), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_sound_scene_scale() property", asFUNCTION(tga_scene_get_scale), asCALL_CDECL);
	e->RegisterGlobalFunction("uint64 tga_scene_generation()", asFUNCTION(tga_scene_generation), asCALL_CDECL);
	/* Radius culling and chunk meshes (tga_scene.h): the cube's half-size and
	the chunk side in game units (0: no culling, one mesh per box), and what the
	adopted generation holds. */
	e->RegisterGlobalFunction("void set_sound_scene_radius(float) property", asFUNCTION(tga_scene_set_radius), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_sound_scene_radius() property", asFUNCTION(tga_scene_get_radius), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_scene_chunk(float) property", asFUNCTION(tga_scene_set_chunk), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_sound_scene_chunk() property", asFUNCTION(tga_scene_get_chunk), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_scene_mesh_count()", asFUNCTION(tga_scene_mesh_count), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_scene_culled_box_count()", asFUNCTION(tga_scene_culled_box_count), asCALL_CDECL);
	e->RegisterGlobalFunction("uint64 tga_scene_chunks_built()", asFUNCTION(tga_scene_chunks_built), asCALL_CDECL);
	e->RegisterGlobalFunction("uint64 tga_scene_recentres()", asFUNCTION(tga_scene_recentres), asCALL_CDECL);
	/* Scene builds run off the game thread in real time: the generation the
	reflection simulator traces, whether an edit is not adopted yet, how many
	generations are alive and the last build's duration. */
	e->RegisterGlobalFunction("uint64 tga_scene_reflection_generation()", asFUNCTION(tga_scene_reflection_generation), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_scene_pending()", asFUNCTION(tga_scene_bekliyor), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_scene_generations_alive()", asFUNCTION(tga_scene_generations_alive), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_scene_build_us()", asFUNCTION(tga_scene_build_us), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_scene_step_us_max()", asFUNCTION(tga_scene_step_us_max), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_scene_step_us_reset()", asFUNCTION(tga_scene_step_us_reset), asCALL_CDECL);
	/* The simulator, see tga_sim.h. sound_reflections stays false until the
	user approves by ear; the gain is read by the reflection mix. */
	e->RegisterGlobalFunction("bool get_sound_reflections() property", asFUNCTION(tga_get_reflections), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_reflections(bool) property", asFUNCTION(tga_set_reflections), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_sound_reflection_gain() property", asFUNCTION(tga_get_reflection_gain), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_reflection_gain(float) property", asFUNCTION(tga_set_reflection_gain), asCALL_CDECL);
	e->RegisterGlobalFunction("int sound_reflection_source_count()", asFUNCTION(tga_reflection_source_count), asCALL_CDECL);
	e->RegisterGlobalFunction("bool sound_listener_frame_check(float)", asFUNCTION(tga_listener_frame_check), asCALL_CDECL);
	e->RegisterGlobalFunction("uint64 tga_sim_reflection_runs()", asFUNCTION(tga_sim_reflection_runs), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_sim_reflection_run_us()", asFUNCTION(tga_sim_reflection_run_us), asCALL_CDECL);
	/* The reflection settings (tga_sim.h). Everything but bounces rebuilds
	the simulator; bounces is per run. type: 0 convolution, 1 parametric,
	2 hybrid. */
	e->RegisterGlobalFunction("int get_sound_reflection_type() property", asFUNCTION(tga_get_reflection_type), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_reflection_type(int) property", asFUNCTION(tga_set_reflection_type), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_sound_reflection_hybrid_time() property", asFUNCTION(tga_get_reflection_hybrid_time), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_reflection_hybrid_time(float) property", asFUNCTION(tga_set_reflection_hybrid_time), asCALL_CDECL);
	e->RegisterGlobalFunction("bool get_sound_reflection_mixer() property", asFUNCTION(tga_get_reflection_mixer), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_reflection_mixer(bool) property", asFUNCTION(tga_set_reflection_mixer), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_sim_source_objects()", asFUNCTION(tga_sim_source_objects), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_reflection_frame_us()", asFUNCTION(tga_reflection_frame_us), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_reflection_cost_reset()", asFUNCTION(tga_reflection_cost_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_reflection_frame_us_max()", asFUNCTION(tga_reflection_frame_us_max), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_reflection_frames()", asFUNCTION(tga_reflection_frames), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_process_cpu_ms()", asFUNCTION(tga_process_cpu_ms), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_process_threads()", asFUNCTION(tga_process_threads), asCALL_CDECL);
	/* Real-time guarantees (tga_sim.h, REAL TIME). The budget is the share of
	a mixer block the reflections may take; the rest are diagnostics and the
	test hook that runs the real-time paths in an offline engine. */
	e->RegisterGlobalFunction("float get_sound_reflection_budget() property", asFUNCTION(tga_get_reflection_budget), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_reflection_budget(float) property", asFUNCTION(tga_set_reflection_budget), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_reflection_budget_sources()", asFUNCTION(tga_reflection_budget_sources), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_reflection_budget_us()", asFUNCTION(tga_reflection_budget_us), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_reflection_entry_us()", asFUNCTION(tga_reflection_entry_us), asCALL_CDECL);	e->RegisterGlobalFunction("void tga_reflection_realtime_paths(bool)", asFUNCTION(tga_reflection_realtime_paths), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_reflection_rebuilding()", asFUNCTION(tga_reflection_rebuilding), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_reflection_built_type()", asFUNCTION(tga_reflection_built_type), asCALL_CDECL);
	e->RegisterGlobalFunction("float tga_reflection_built_duration()", asFUNCTION(tga_reflection_built_duration), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_reflection_update_us_max()", asFUNCTION(tga_reflection_update_us_max), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_reflection_update_us_reset()", asFUNCTION(tga_reflection_update_us_reset), asCALL_CDECL);	e->RegisterGlobalFunction("int tga_reflection_pool_size()", asFUNCTION(tga_reflection_pool_size), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_reflection_pool_active()", asFUNCTION(tga_reflection_pool_active), asCALL_CDECL);
	e->RegisterGlobalFunction("int get_sound_reflection_rays() property", asFUNCTION(tga_get_reflection_rays), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_reflection_rays(int) property", asFUNCTION(tga_set_reflection_rays), asCALL_CDECL);
	e->RegisterGlobalFunction("int get_sound_reflection_bounces() property", asFUNCTION(tga_get_reflection_bounces), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_reflection_bounces(int) property", asFUNCTION(tga_set_reflection_bounces), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_sound_reflection_duration() property", asFUNCTION(tga_get_reflection_duration), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_reflection_duration(float) property", asFUNCTION(tga_set_reflection_duration), asCALL_CDECL);
	e->RegisterGlobalFunction("int get_sound_reflection_sources() property", asFUNCTION(tga_get_reflection_sources), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_reflection_sources(int) property", asFUNCTION(tga_set_reflection_sources), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_sim_exists()", asFUNCTION(tga_sim_exists), asCALL_CDECL);
	/* The steam direct path (tga_sim.h); king_phonon_propagation switches it. */
	e->RegisterGlobalFunction("bool tga_direct_sim_exists()", asFUNCTION(tga_direct_sim_exists), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_direct_source_objects()", asFUNCTION(tga_direct_source_objects), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_direct_sources_active()", asFUNCTION(tga_direct_sources_active), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_direct_run_us()", asFUNCTION(tga_direct_run_us), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_air_absorption_error()", asFUNCTION(tga_air_absorption_error), asCALL_CDECL);
	e->RegisterGlobalFunction("int get_sound_occlusion_samples() property", asFUNCTION(tga_get_occlusion_samples), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_occlusion_samples(int) property", asFUNCTION(tga_set_occlusion_samples), asCALL_CDECL);
	/* Seconds an unused source or pool entry is kept before release (5). */
	e->RegisterGlobalFunction("float get_sound_reflection_idle_release() property", asFUNCTION(tga_get_reflection_idle_release), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_reflection_idle_release(float) property", asFUNCTION(tga_set_reflection_idle_release), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_private_mb()", asFUNCTION(tga_private_mb), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_reflection_blocks()", asFUNCTION(tga_reflection_blocks), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_passthrough_count()", asFUNCTION(tga_passthrough_count), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_passthrough_reset()", asFUNCTION(tga_passthrough_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pt_durum()", asFUNCTION(tga_pt_durum), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pt_binaural()", asFUNCTION(tga_pt_binaural), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pt_hrtf()", asFUNCTION(tga_pt_hrtf), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pt_tampon()", asFUNCTION(tga_pt_tampon), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pt_kanal()", asFUNCTION(tga_pt_kanal), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pt_uzunluk()", asFUNCTION(tga_pt_uzunluk), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_en_uzun_blok()", asFUNCTION(tga_en_uzun_blok), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_en_kisa_blok()", asFUNCTION(tga_en_kisa_blok), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_kismi_sayi()", asFUNCTION(tga_kismi_sayi), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_kismi_son()", asFUNCTION(tga_kismi_son), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_kismi_onceki()", asFUNCTION(tga_kismi_onceki), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_son_kare()", asFUNCTION(tga_son_kare), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_read_calls()", asFUNCTION(tga_read_calls), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_read_frames()", asFUNCTION(tga_read_frames), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_read_stats_reset()", asFUNCTION(tga_read_stats_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_skipped()", asFUNCTION(tga_skipped), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_stereo_blocks()", asFUNCTION(tga_stereo_blocks), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_thread_cycles()", asFUNCTION(tga_thread_cycles), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_gain_mode(int)", asFUNCTION(tga_set_gain_mode), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_get_gain_mode()", asFUNCTION(tga_get_gain_mode), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_dsp_created()", asFUNCTION(tga_dsp_created), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dsp_create_us_total()", asFUNCTION(tga_dsp_create_us_total), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dsp_create_us_avg()", asFUNCTION(tga_dsp_create_us_avg), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dsp_create_us_max()", asFUNCTION(tga_dsp_create_us_max), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_dsp_stats_reset()", asFUNCTION(tga_dsp_stats_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_us_binaural()", asFUNCTION(tga_us_binaural), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_us_direct()", asFUNCTION(tga_us_direct), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_us_fmod()", asFUNCTION(tga_us_fmod), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_worst_wall_us()", asFUNCTION(tga_worst_wall_us), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_worst_cycles()", asFUNCTION(tga_worst_cycles), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_typ_cycles()", asFUNCTION(tga_typ_cycles), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_release_thread_id()", asFUNCTION(tga_release_thread_id), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_game_thread_id()", asFUNCTION(tga_game_thread_id), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_release_other_thread()", asFUNCTION(tga_release_other_thread), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_dsp_released()", asFUNCTION(tga_dsp_released), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_live_at_shutdown()", asFUNCTION(tga_live_at_shutdown), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_live_now()", asFUNCTION(tga_live_now), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pending_size()", asFUNCTION(tga_pending_size), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_drain_us_max()", asFUNCTION(tga_drain_us_max), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_drain_max_count()", asFUNCTION(tga_drain_max_count), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_drain_us_avg()", asFUNCTION(tga_drain_us_avg), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_drain_stats_reset()", asFUNCTION(tga_drain_stats_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_drain_enable(bool)", asFUNCTION(tga_drain_enable), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_drain_limit(int)", asFUNCTION(tga_set_drain_limit), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_get_drain_limit()", asFUNCTION(tga_get_drain_limit), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_drain_budget(int)", asFUNCTION(tga_set_drain_budget), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_get_drain_budget()", asFUNCTION(tga_get_drain_budget), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_pending_ceiling(int)", asFUNCTION(tga_set_pending_ceiling), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_get_pending_ceiling()", asFUNCTION(tga_get_pending_ceiling), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_valf_sayisi()", asFUNCTION(tga_valf_sayisi), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pending_max()", asFUNCTION(tga_pending_max), asCALL_CDECL);
	/* Quantas drenagens o autobombeamento (play/load/close, max 1/16 ms)
	ja fez: sem este numero, "a fila esta curta porque bombeia" e "a fila
	esta curta porque nada estacionou" sao indistinguiveis de fora. */
	e->RegisterGlobalFunction("uint tga_autopump_count()", asFUNCTION(tga_autopump_count), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_capture_start(const string &in, double)", asFUNCTION(tga_capture_start), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_capture_start_post(const string &in, double)", asFUNCTION(tga_capture_start_post), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_capture_stop()", asFUNCTION(tga_capture_stop), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_capture_running()", asFUNCTION(tga_capture_running), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_capture_frames()", asFUNCTION(tga_capture_frames), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_capture_written()", asFUNCTION(tga_capture_written), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_capture_dropped()", asFUNCTION(tga_capture_dropped), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_capture_peak()", asFUNCTION(tga_capture_peak), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_capture_clipped()", asFUNCTION(tga_capture_clipped), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_stop_mod(int)", asFUNCTION(tga_set_stop_mod), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_get_stop_mod()", asFUNCTION(tga_get_stop_mod), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_drain_enabled()", asFUNCTION(tga_drain_enabled), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_snd_rel_us_max()", asFUNCTION(tga_snd_rel_us_max), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_dsp_rel_us_max()", asFUNCTION(tga_dsp_rel_us_max), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_snd_rel_us_avg()", asFUNCTION(tga_snd_rel_us_avg), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dsp_rel_us_avg()", asFUNCTION(tga_dsp_rel_us_avg), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_rolloff(double)", asFUNCTION(tga_set_rolloff), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_get_rolloff()", asFUNCTION(tga_get_rolloff), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_distance_attenuation(double, double, double)", asFUNCTION(tga_distance_attenuation), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_max_distance(double)", asFUNCTION(tga_set_max_distance), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_get_max_distance()", asFUNCTION(tga_get_max_distance), asCALL_CDECL);
	/* The sound type.
	
	EVERY script that loads this plugin must open with
	#pragma namespace sound upcoming. That is not about reaching this type -
	it is about the plugin loading at all. NVGT registers a built-in sound in
	the global namespace, so without the pragma the RegisterObjectType below
	returns asALREADY_REGISTERED and NVGT reports "failed to load plugin"
	for the whole plugin. Measured: tests without the pragma produced no
	output at all until it was added. */
	e->RegisterObjectType("sound", 0, asOBJ_REF);
	e->RegisterObjectBehaviour("sound", asBEHAVE_FACTORY, "sound@ f()", asFUNCTION(tga_sound_factory), asCALL_CDECL);
	e->RegisterObjectBehaviour("sound", asBEHAVE_ADDREF, "void f()", asMETHOD(tga_sound, add_ref), asCALL_THISCALL);
	e->RegisterObjectBehaviour("sound", asBEHAVE_RELEASE, "void f()", asMETHOD(tga_sound, release), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool load(const string&in)", asMETHOD(tga_sound, load), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool close()", asMETHOD(tga_sound, close), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool play()", asMETHOD(tga_sound, play), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool stop()", asMETHOD(tga_sound, stop), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool pause()", asMETHOD(tga_sound, pause), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool resume()", asMETHOD(tga_sound, resume), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool get_paused() const property", asMETHOD(tga_sound, paused), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool get_active() const property", asMETHOD(tga_sound, active), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool get_playing() const property", asMETHOD(tga_sound, playing), asCALL_THISCALL);
	/* Dongu durumu: FMOD'un kanal modundan okunuyor (tga_sound::looping'in
	kendi notu). Oyun tarafindaki gerekce dusuk saglik sesi -- dongusel bir
	sesin gercekten dongude oldugunu betikten olcmenin baska yolu yoktu. */
	e->RegisterObjectMethod("sound", "bool get_looping() const property", asMETHOD(tga_sound, looping), asCALL_THISCALL);
	/* Whether this sound holds one of the 64 reflection slots (tga_sim.h). */
	e->RegisterObjectMethod("sound", "bool get_reflecting() const property", asMETHOD(tga_sound, reflecting), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool get_reflection_ready() const property", asMETHOD(tga_sound, reflection_ready), asCALL_THISCALL);
	/* The steam direct path's simulated values for this sound, -1 for none. */
	e->RegisterObjectMethod("sound", "double get_direct_occlusion() const property", asMETHOD(tga_sound, direct_occlusion), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "double direct_transmission(int) const", asMETHOD(tga_sound, direct_transmission), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "double get_length() const property", asMETHOD(tga_sound, length), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "double get_position() const property", asMETHOD(tga_sound, position), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "void set_volume(double) property", asMETHOD(tga_sound, set_volume), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "double get_volume() const property", asMETHOD(tga_sound, get_volume), asCALL_THISCALL);
	e->RegisterGlobalFunction("void tga_set_listener(double, double, double, double)", asFUNCTION(tga_set_listener), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_listener_x()", asFUNCTION(tga_listener_x), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_listener_y()", asFUNCTION(tga_listener_y), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_listener_z()", asFUNCTION(tga_listener_z), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_listener_rotation()", asFUNCTION(tga_listener_rotation), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_blend_distance(double)", asFUNCTION(tga_set_blend_distance), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_get_blend_distance()", asFUNCTION(tga_get_blend_distance), asCALL_CDECL);
	/* The blend a position produces, so a test can assert it is a pure
	function of position rather than inferring it from audio. */
	e->RegisterGlobalFunction("double tga_blend_at(double, double, double)", asFUNCTION(tga_blend_at), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dir_x(double, double, double)", asFUNCTION(tga_dir_x), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dir_y(double, double, double)", asFUNCTION(tga_dir_y), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dir_z(double, double, double)", asFUNCTION(tga_dir_z), asCALL_CDECL);
	e->RegisterObjectMethod("sound", "void set_position(double, double, double)", asMETHOD(tga_sound, set_position), asCALL_THISCALL);

	/* ---- Phase 3: the API sound_pool.nvgt calls ----

	Scope measured from its call sites, not guessed: listener_x/y/z 67/51/34
	times, then stream, pan, pitch, seek, set_fx, play_looped, set_mixer,
	set_hrtf, push_memory, and the mixer type. See tga_oyun_api.h for which
	entries are real aliases and which are counted stubs, and why.

	mixer and king_pack are registered because sound_pool's OWN function
	signatures take mixer@ and king_pack@ parameters - they are needed for the
	script to compile, not merely to run. */
	e->RegisterObjectType("mixer", 0, asOBJ_REF);
	e->RegisterObjectBehaviour("mixer", asBEHAVE_FACTORY, "mixer@ f()", asFUNCTION(tga_mixer_factory), asCALL_CDECL);
	e->RegisterObjectBehaviour("mixer", asBEHAVE_ADDREF, "void f()", asMETHOD(tga_mixer, add_ref), asCALL_THISCALL);
	e->RegisterObjectBehaviour("mixer", asBEHAVE_RELEASE, "void f()", asMETHOD(tga_mixer, release), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "void set_volume(float) property", asMETHOD(tga_mixer, set_volume), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "float get_volume() const property", asMETHOD(tga_mixer, get_volume), asCALL_THISCALL);
	/* Mikserde YALNIZ seviye kaydirmasi var; sebebi tga_mikser.h'de (notr pan
	yazmanin 3 dB'lik olculmus tuzagi). slide_pan/slide_pitch bu yuzden HIC
	kaydedilmedi: cagiran derleme hatasi alir, sessizce false alip "neden
	olmadi" diye aramaz. get_sliding mikserde volume_sliding ile ayni sey,
	cunku kayabilen tek sey o. */
	e->RegisterObjectMethod("mixer", "bool slide_volume(float, uint)", asMETHOD(tga_mixer, slide_volume), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "bool get_volume_sliding() const property", asMETHOD(tga_mixer, volume_sliding), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "bool get_sliding() const property", asMETHOD(tga_mixer, volume_sliding), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "void set_pan(float) property", asMETHOD(tga_mixer, set_pan), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "float get_pan() const property", asMETHOD(tga_mixer, get_pan), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "void set_pitch(float) property", asMETHOD(tga_mixer, set_pitch), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "float get_pitch() const property", asMETHOD(tga_mixer, get_pitch), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "int set_fx(const string &in, int = -1)", asMETHOD(tga_mixer, set_fx), asCALL_THISCALL);
	/* The bus a mixer hangs under. A void setter because it is a property;
	an unknown name is refused and the property reads back unchanged. */
	e->RegisterObjectMethod("mixer", "void set_bus(const string &in) property", asFUNCTION(tga_mixer_set_bus), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("mixer", "string get_bus() const property", asFUNCTION(tga_mixer_get_bus), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("mixer", "bool set_mixer(mixer@+ = null)", asMETHOD(tga_mixer, set_mixer), asCALL_THISCALL);
	/* IC ICE MIKSER VE UYELIK. Imzalar king'le birebir. Cikarma islemleri
	cocugu/sesi KENDI BUS'INA donduruyor (king FMOD master'a donduruyor,
	bizde orasi bus agacinin disi); gerekcesi tga_mikser.h'de. */
	e->RegisterObjectMethod("mixer", "bool add_mixer(mixer@+)", asMETHOD(tga_mixer, add_mixer), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "bool remove_mixer(mixer@+)", asMETHOD(tga_mixer, remove_mixer), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "bool add_sound(sound@+)", asMETHOD(tga_mixer, add_sound), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "bool remove_sound(sound@+)", asMETHOD(tga_mixer, remove_sound), asCALL_THISCALL);
	/* GRUP YANKISI. 13 parametrenin ARGUMAN sirasi king'in; FMOD'un parametre
	sirasi baska ve o tga_fx.h'de tek yerde duruyor. */
	e->RegisterObjectMethod("mixer",
		"bool set_reverb(float decay_time, float wet = 0.0, float dry = -80.0, float diffusion = 80.0, float density = 60.0, float early_delay = 5.0, float late_delay = 10.0, float hf_reference = 5000.0, float hf_decay_ratio = 50.0, float low_shelf_freq = 250.0, float low_shelf_gain = 0.0, float high_cut = 8000.0, float early_late_mix = 60.0)",
		asMETHOD(tga_mixer, set_reverb), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "bool set_reverb_preset(const string &in, float wet = 0.0, float dry = -80.0)", asMETHOD(tga_mixer, set_reverb_preset), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "void remove_reverb()", asMETHOD(tga_mixer, remove_reverb), asCALL_THISCALL);
	/* DURTU YANITIYLA YANKI, dosya yolundan. Paketten olan iki asiri yukleme
	paket TIPLERI kaydedildikten SONRA, asagida: AngelScript bir imzadaki tipi
	kayit aninda cozuyor, yani once kaydedilen bir imza "king_pack is not a
	data type" diye DUSUYOR (olculdu). */
	e->RegisterObjectMethod("mixer", "bool set_convolution(const string &in, float wet = 0.0, float dry = 0.0, bool linked = false)", asMETHOD(tga_mixer, set_convolution), asCALL_THISCALL);
	e->RegisterObjectMethod("mixer", "void set_hrtf(bool = true)", asMETHOD(tga_mixer, set_hrtf), asCALL_THISCALL);
	/* king'in imzasi yedi float (alti koordinat + rotasyon); bizdeki alti
	kalmisti ve kimse cagirmadigi icin genisletildi. Varsayilanli yedinci,
	eski alti parametreli cagrilari da kabul ediyor. */
	e->RegisterObjectMethod("mixer", "bool set_position(float listener_x, float listener_y, float listener_z, float sound_x, float sound_y, float sound_z, float rotation = 0.0)", asMETHOD(tga_mixer, set_position), asCALL_THISCALL);

	/* ---- packs, real ----

	king_virtual_pack is the one the game leans on: not a container, a FOLDER
	of individually encrypted files, installed as the default pack by
	set_sound_pack. king_pack is the MAPK container, needed as well because
	sound_pool's own signatures take king_pack@ parameters.

	The two are separate C++ types rather than one, because they are genuinely
	different things and sharing a stub between them was only acceptable while
	neither did anything. */
	e->RegisterObjectType("king_pack", 0, asOBJ_REF);
	e->RegisterObjectBehaviour("king_pack", asBEHAVE_FACTORY, "king_pack@ f()", asFUNCTION(tga_mapk_pack_factory), asCALL_CDECL);
	e->RegisterObjectBehaviour("king_pack", asBEHAVE_ADDREF, "void f()", asMETHOD(tga_mapk_pack, add_ref), asCALL_THISCALL);
	e->RegisterObjectBehaviour("king_pack", asBEHAVE_RELEASE, "void f()", asMETHOD(tga_mapk_pack, release), asCALL_THISCALL);
	e->RegisterObjectMethod("king_pack", "bool open(const string &in, const string &in)", asFUNCTION(tga_kp_open), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "bool open(const string &in)", asFUNCTION(tga_kp_open1), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "void close()", asFUNCTION(tga_kp_close), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "bool get_active() const property", asFUNCTION(tga_kp_active), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "bool file_exists(const string &in)", asFUNCTION(tga_kp_exists), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "bool add_file(const string &in, const string &in)", asFUNCTION(tga_kp_add), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "bool extract_file(const string &in, const string &in)", asFUNCTION(tga_kp_extract), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "string[]@ get_file_list()", asFUNCTION(tga_kp_list), asCALL_CDECL_OBJFIRST);
	/* PAKETE YAZMA. Imzalar king'le birebir (uint64 donusler dahil), tek fark
	open'in UCUNCU parametresi: "yoksa yarat".
	BU YORUM EVVELCE TERSINI SOYLUYORDU ("bizde okuyan bir cagiran yanlis yolda
	basarisiz oluyor") ve bu YANLISTI: iki parametreli open king'in sozlesmesini
	birebir tutuyor, yani olmayan hedefi YARATIP true donuyor -- oyunun kendi
	t_paket_yazma.nvgt:149'u bunu "yoksa yarat varsayilani" diye pinliyor ve
	new_pack_creator.nvgt buna dayaniyor. Varsayilani degistirmek o araclari
	kirardi.
	Katilik EKLENEN bir seydir, degistirilen degil: ucuncu parametre false ile
	gelir ve OKUYAN taraf onu gecer (extra_functions.nvgt:148 set_sound_pack,
	ustune "sifir dosyali paket kurulmaz" agi). Yanlis yorum tests/16_paket'te
	iki kirmizi olarak yasiyordu ve o testin biraktigi artik kendi kontrolunu
	kalici olarak bozuyordu. Gerekce tga_pack.h'de. */
	e->RegisterObjectMethod("king_pack", "bool open(const string &in, const string &in, bool)", asFUNCTION(tga_kp_open3), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "bool add_from_memory(const string &in, const string &in)", asFUNCTION(tga_kp_add_mem), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "bool remove_file(const string &in)", asFUNCTION(tga_kp_remove), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "string get_file_content(const string &in)", asFUNCTION(tga_kp_content), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "uint64 get_file_count()", asFUNCTION(tga_kp_count), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "string get_file_name_at(uint64)", asFUNCTION(tga_kp_name_at), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "uint64 get_file_size(const string &in)", asFUNCTION(tga_kp_size), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "uint64 get_wasted_bytes()", asFUNCTION(tga_kp_wasted), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "bool compact()", asFUNCTION(tga_kp_compact), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "void begin_batch()", asFUNCTION(tga_kp_batch_begin), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "bool end_batch()", asFUNCTION(tga_kp_batch_end), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_pack", "bool is_batching()", asFUNCTION(tga_kp_batching), asCALL_CDECL_OBJFIRST);

	e->RegisterObjectType("king_virtual_pack", 0, asOBJ_REF);
	e->RegisterObjectBehaviour("king_virtual_pack", asBEHAVE_FACTORY, "king_virtual_pack@ f()", asFUNCTION(tga_virtual_pack_factory), asCALL_CDECL);
	e->RegisterObjectBehaviour("king_virtual_pack", asBEHAVE_ADDREF, "void f()", asMETHOD(tga_virtual_pack, add_ref), asCALL_THISCALL);
	e->RegisterObjectBehaviour("king_virtual_pack", asBEHAVE_RELEASE, "void f()", asMETHOD(tga_virtual_pack, release), asCALL_THISCALL);
	e->RegisterObjectMethod("king_virtual_pack", "bool open(const string &in, const string &in)", asFUNCTION(tga_vp_open), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_virtual_pack", "bool open(const string &in)", asFUNCTION(tga_vp_open1), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_virtual_pack", "void close()", asFUNCTION(tga_vp_close), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_virtual_pack", "bool get_active() const property", asFUNCTION(tga_vp_active), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_virtual_pack", "bool file_exists(const string &in)", asFUNCTION(tga_vp_exists), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_virtual_pack", "string[]@ get_file_list()", asFUNCTION(tga_vp_list), asCALL_CDECL_OBJFIRST);
	/* Klasor paketine yazma: her girdi kendi dosyasi, girerken SIFRELENIYOR.
	remove_file king'de YOK; burada var cunku bir paket ureten aracin ona
	ihtiyaci oluyor ve karsiligi (add_file) zaten burada. */
	e->RegisterObjectMethod("king_virtual_pack", "bool open(const string &in, const string &in, bool)", asFUNCTION(tga_vp_open3), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_virtual_pack", "bool add_file(const string &in, const string &in)", asFUNCTION(tga_vp_add), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_virtual_pack", "bool add_from_memory(const string &in, const string &in)", asFUNCTION(tga_vp_add_mem), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_virtual_pack", "bool remove_file(const string &in)", asFUNCTION(tga_vp_remove), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_virtual_pack", "bool extract_file(const string &in, const string &in)", asFUNCTION(tga_vp_extract), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_virtual_pack", "string get_file_content(const string &in)", asFUNCTION(tga_vp_content), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_virtual_pack", "uint64 get_file_count()", asFUNCTION(tga_vp_count), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_virtual_pack", "string get_file_name_at(uint64)", asFUNCTION(tga_vp_name_at), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("king_virtual_pack", "uint64 get_file_size(const string &in)", asFUNCTION(tga_vp_size), asCALL_CDECL_OBJFIRST);
	/* DOSYA SIFRELEME, kuresel. Iki isim tek govde: XOR simetrik. */
	e->RegisterGlobalFunction("bool king_encrypt_file(const string &in, const string &in, const string &in)", asFUNCTION(tga_king_encrypt_file), asCALL_CDECL);
	e->RegisterGlobalFunction("bool king_decrypt_file(const string &in, const string &in, const string &in)", asFUNCTION(tga_king_decrypt_file), asCALL_CDECL);
	/* Mikserin paketten convolution asiri yuklemeleri: BURADA, cunku imzalari
	king_pack ve king_virtual_pack tiplerini aniyor ve o tipler yukarida yeni
	kaydedildi. */
	e->RegisterObjectMethod("mixer", "bool set_convolution(const string &in, king_pack@+, float wet = 0.0, float dry = 0.0, bool linked = false)", asFUNCTION(tga_mikser_conv_kp), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("mixer", "bool set_convolution(const string &in, king_virtual_pack@+, float wet = 0.0, float dry = 0.0, bool linked = false)", asFUNCTION(tga_mikser_conv_vp), asCALL_CDECL_OBJFIRST);

	/* The single pointer that makes the game audible: set once at startup,
	and every load with no explicit pack resolves through it. */
	e->RegisterGlobalFunction("void set_default_pack(king_virtual_pack@)", asFUNCTION(tga_set_default_pack_vp), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_default_pack(king_pack@)", asFUNCTION(tga_set_default_pack_kp), asCALL_CDECL);

	e->RegisterObjectMethod("sound", "bool stream(const string &in, king_pack@)", asFUNCTION(tga_oyun_stream_kp), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "bool stream(const string &in, king_virtual_pack@)", asFUNCTION(tga_oyun_stream_vp), asCALL_CDECL_OBJFIRST);
	/* load() with an explicit pack, which the game also uses. */
	e->RegisterObjectMethod("sound", "bool load(const string &in, king_virtual_pack@)", asFUNCTION(tga_oyun_load_vp), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "bool load(const string &in, king_pack@)", asFUNCTION(tga_oyun_load_kp), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "bool stream(const string &in)", asFUNCTION(tga_oyun_stream), asCALL_CDECL_OBJFIRST);
	/* Internet radio: FMOD net stream from an http/https URL. */
	e->RegisterObjectMethod("sound", "bool stream_url(const string &in)", asMETHOD(tga_sound, stream_url), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool play_looped()", asFUNCTION(tga_oyun_play_looped), asCALL_CDECL_OBJFIRST);
	/* king: play_wait -- cal ve bitene kadar BLOKLA (gerekcesi tga_sound.h). */
	e->RegisterObjectMethod("sound", "bool play_wait()", asMETHOD(tga_sound, play_wait), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool seek(float)", asFUNCTION(tga_oyun_seek), asCALL_CDECL_OBJFIRST);
	/* KAYDIRMA (slide). Imzalar king'le birebir (float hedef, uint ms) ve
	bayraklar onun gibi "const property": okuma kaydirmayi ilerletiyor, yani
	C++ tarafi const degil -- king de oyle (king_audio_engine.cpp:376). Script
	icin sorulan sey degismiyor, degisen yalniz cevabin ne zaman hesaplandigi.
	Sozlesme ve olculen farklar tga_kaydirma.h'de. */
	e->RegisterObjectMethod("sound", "bool slide_volume(float, uint)", asMETHOD(tga_sound, slide_volume), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool slide_pitch(float, uint)", asMETHOD(tga_sound, slide_pitch), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool slide_pan(float, uint)", asMETHOD(tga_sound, slide_pan), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool get_sliding() const property", asMETHOD(tga_sound, sliding), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool get_volume_sliding() const property", asMETHOD(tga_sound, volume_sliding), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool get_pitch_sliding() const property", asMETHOD(tga_sound, pitch_sliding), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool get_pan_sliding() const property", asMETHOD(tga_sound, pan_sliding), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "double get_pitch_lower_limit() const property", asMETHOD(tga_sound, pitch_lower_limit), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "void set_pan(float) property", asFUNCTION(tga_oyun_sound_set_pan), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "float get_pan() const property", asFUNCTION(tga_oyun_sound_get_pan), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "void set_pitch(float) property", asFUNCTION(tga_oyun_sound_set_pitch), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "float get_pitch() const property", asFUNCTION(tga_oyun_sound_get_pitch), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "int set_fx(const string &in, int = -1)", asFUNCTION(tga_oyun_set_fx), asCALL_CDECL_OBJFIRST);
	/* `mixer@+` (auto handle): AngelScript releases the caller's reference
	after the call, so the sound takes its own - see tga_sound set_mixer. */
	e->RegisterObjectMethod("sound", "bool set_mixer(mixer@+ = null)", asFUNCTION(tga_oyun_sound_set_mixer), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "void set_hrtf(bool = true)", asFUNCTION(tga_oyun_sound_set_hrtf), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "bool push_memory(const string &in, bool = false, int = 0, int = 0)", asFUNCTION(tga_oyun_push_memory), asCALL_CDECL_OBJFIRST);

	/* Aliases under the game's own names. Implemented for real, because a
	listener_x that returned zero would move every sound to the origin - a
	confusing wrongness rather than an obvious gap. */
	e->RegisterGlobalFunction("float get_listener_x() property", asFUNCTION(tga_oyun_listener_x), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_listener_y() property", asFUNCTION(tga_oyun_listener_y), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_listener_z() property", asFUNCTION(tga_oyun_listener_z), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_listener_rotation() property", asFUNCTION(tga_oyun_listener_rotation), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_listener(float, float, float, float)", asFUNCTION(tga_oyun_set_listener), asCALL_CDECL);
	e->RegisterGlobalFunction("void king_system_update()", asFUNCTION(tga_oyun_system_update), asCALL_CDECL);

	e->RegisterGlobalFunction("void set_king_global_hrtf(bool) property", asFUNCTION(tga_oyun_set_global_hrtf), asCALL_CDECL);
	e->RegisterGlobalFunction("bool get_king_global_hrtf() property", asFUNCTION(tga_oyun_get_global_hrtf), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_king_hrtf_blend_distance(float) property", asFUNCTION(tga_oyun_set_blend_distance), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_king_hrtf_blend_distance() property", asFUNCTION(tga_oyun_get_blend_distance), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_king_hrtf_direction_ease(float) property", asFUNCTION(tga_oyun_set_direction_ease), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_king_hrtf_direction_ease() property", asFUNCTION(tga_oyun_get_direction_ease), asCALL_CDECL);

	/* What the run actually touched. This is the measurement the stub pass
	exists for: which entries the game EXERCISES, as opposed to mentions. */
	e->RegisterGlobalFunction("string tga_stub_report()", asFUNCTION(tga_stub_report), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_stub_count(const string &in)", asFUNCTION(tga_stub_count), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_stub_total()", asFUNCTION(tga_stub_total), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_stub_reset()", asFUNCTION(tga_stub_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_stub_log_path(const string &in)", asFUNCTION(tga_stub_log_path), asCALL_CDECL);

	/* ---- voice chat and devices: stubs, see tga_ses_sohbeti.h ----

	Signatures match king's exactly: a mismatch here is a compile error in the
	GAME, and chasing those one at a time through 208 files is the slow way.
	The first of them is how this section came to exist at all - compiling the
	game against tg_audio stopped at "Identifier 'king_microphone' is not a
	data type". */
	e->RegisterObjectType("king_microphone", 0, asOBJ_REF);
	e->RegisterObjectBehaviour("king_microphone", asBEHAVE_ADDREF, "void f()", asMETHOD(tga_microphone, add_ref), asCALL_THISCALL);
	e->RegisterObjectBehaviour("king_microphone", asBEHAVE_RELEASE, "void f()", asMETHOD(tga_microphone, release), asCALL_THISCALL);
	e->RegisterObjectBehaviour("king_microphone", asBEHAVE_FACTORY, "king_microphone@ f()", asFUNCTION(tga_microphone_factory), asCALL_CDECL);
	e->RegisterObjectBehaviour("king_microphone", asBEHAVE_FACTORY, "king_microphone@ f(int)", asFUNCTION(tga_microphone_factory_device), asCALL_CDECL);
	e->RegisterObjectMethod("king_microphone", "bool start()", asMETHOD(tga_microphone, start), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "bool stop()", asMETHOD(tga_microphone, stop), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "bool get_active() const property", asMETHOD(tga_microphone, active), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "bool play_back()", asMETHOD(tga_microphone, play_back), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "bool play_back(mixer@)", asMETHOD(tga_microphone, play_back_mixer), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "void stop_playback()", asMETHOD(tga_microphone, stop_playback), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "int get_device() const property", asMETHOD(tga_microphone, get_device), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "void set_device(int) property", asMETHOD(tga_microphone, set_device), asCALL_THISCALL);
	/* BIZIM EKLEMEMIZ (king'de yok): gercekten kullanilan surucu. "Cihazi
	verilmemis mikrofon kuresel secimi izliyor" iddiasini olcmenin baska yolu
	yok -- iki surucu de basariyla basliyor. Gerekce tga_mikrofon.h'de. */
	e->RegisterObjectMethod("king_microphone", "int get_active_device() const property", asMETHOD(tga_microphone, get_active_device), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "float get_volume() const property", asMETHOD(tga_microphone, get_volume), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "void set_volume(float) property", asMETHOD(tga_microphone, set_volume), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "int get_sample_rate() const property", asMETHOD(tga_microphone, get_sample_rate), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "void set_sample_rate(int) property", asMETHOD(tga_microphone, set_sample_rate), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "int get_channels() const property", asMETHOD(tga_microphone, get_channels), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "void set_channels(int) property", asMETHOD(tga_microphone, set_channels), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "float get_buffer_length() const property", asMETHOD(tga_microphone, get_buffer_length), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "void set_buffer_length(float) property", asMETHOD(tga_microphone, set_buffer_length), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "float get_gain() const property", asMETHOD(tga_microphone, get_gain), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "void set_gain(float) property", asMETHOD(tga_microphone, set_gain), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "bool save(const string &in)", asMETHOD(tga_microphone, save), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "string get_data()", asMETHOD(tga_microphone, data), asCALL_THISCALL);
	e->RegisterObjectMethod("king_microphone", "bool is_recording() const", asMETHOD(tga_microphone, is_recording), asCALL_THISCALL);

	e->RegisterGlobalFunction("uint get_sound_output_device() property", asFUNCTION(tga_get_out_device), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_output_device(uint) property", asFUNCTION(tga_set_out_device), asCALL_CDECL);
	e->RegisterGlobalFunction("uint get_sound_output_device_count() property", asFUNCTION(tga_out_device_count), asCALL_CDECL);
	e->RegisterGlobalFunction("string[]@ get_sound_output_devices() property", asFUNCTION(tga_device_list), asCALL_CDECL);
	e->RegisterGlobalFunction("uint get_sound_input_device() property", asFUNCTION(tga_get_in_device), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_input_device(uint) property", asFUNCTION(tga_set_in_device), asCALL_CDECL);
	e->RegisterGlobalFunction("uint get_sound_input_device_count() property", asFUNCTION(tga_in_device_count), asCALL_CDECL);
	/* CIKIS listesine baglanmisti -- saplamadan kalma bir kopyala-yapistir, ve
	saplama ikisi icin de bos dizi dondurdugu surece gorunmezdi. */
	e->RegisterGlobalFunction("string[]@ get_sound_input_devices() property", asFUNCTION(tga_input_device_list), asCALL_CDECL);

	/* These forward to the REAL capture, so the game's own recording key can
	produce a file to measure against the artefact's signature. */
	e->RegisterGlobalFunction("bool sound_capture_start(const string &in filename, float seconds = 60)", asFUNCTION(tga_sc_start), asCALL_CDECL);
	e->RegisterGlobalFunction("bool sound_capture_stop()", asFUNCTION(tga_sc_stop), asCALL_CDECL);
	e->RegisterGlobalFunction("bool sound_capture_full()", asFUNCTION(tga_sc_full), asCALL_CDECL);
	e->RegisterGlobalFunction("bool sound_capture_recording()", asFUNCTION(tga_sc_recording), asCALL_CDECL);
	e->RegisterGlobalFunction("float sound_capture_elapsed()", asFUNCTION(tga_sc_elapsed), asCALL_CDECL);

	e->RegisterGlobalFunction("int opus_encoder_create(int sample_rate, int channels, int bitrate = 24000, int frame_ms = 20)", asFUNCTION(tga_opus_encoder_create), asCALL_CDECL);
	e->RegisterGlobalFunction("bool opus_encoder_destroy(int id)", asFUNCTION(tga_opus_encoder_destroy), asCALL_CDECL);
	e->RegisterGlobalFunction("string opus_encode(int id, const string &in pcm_data)", asFUNCTION(tga_opus_encode), asCALL_CDECL);
	e->RegisterGlobalFunction("bool opus_encoder_set_bitrate(int id, int bitrate)", asFUNCTION(tga_opus_enc_set_bitrate), asCALL_CDECL);
	e->RegisterGlobalFunction("bool opus_encoder_set_complexity(int id, int complexity)", asFUNCTION(tga_opus_enc_set_complexity), asCALL_CDECL);
	e->RegisterGlobalFunction("bool opus_encoder_set_fec(int id, bool enable)", asFUNCTION(tga_opus_enc_set_fec), asCALL_CDECL);
	e->RegisterGlobalFunction("bool opus_encoder_set_dtx(int id, bool enable)", asFUNCTION(tga_opus_enc_set_dtx), asCALL_CDECL);
	e->RegisterGlobalFunction("bool opus_encoder_set_packet_loss(int id, int percentage)", asFUNCTION(tga_opus_enc_set_packet_loss), asCALL_CDECL);
	e->RegisterGlobalFunction("bool opus_encoder_set_signal(int id, int signal_type)", asFUNCTION(tga_opus_enc_set_signal), asCALL_CDECL);
	e->RegisterGlobalFunction("bool opus_encoder_reset(int id)", asFUNCTION(tga_opus_encoder_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("int opus_decoder_create(int sample_rate, int channels, int frame_ms = 20)", asFUNCTION(tga_opus_decoder_create), asCALL_CDECL);
	e->RegisterGlobalFunction("bool opus_decoder_destroy(int id)", asFUNCTION(tga_opus_decoder_destroy), asCALL_CDECL);
	e->RegisterGlobalFunction("string opus_decode(int id, const string &in encoded_data)", asFUNCTION(tga_opus_decode), asCALL_CDECL);
	e->RegisterGlobalFunction("bool opus_decoder_reset(int id)", asFUNCTION(tga_opus_decoder_reset), asCALL_CDECL);

	/* ---- the rest of the game's API, see tga_uyum.h ----

	Found by COMPILING the game rather than reading it: one compile produced
	thirty distinct missing symbols in four clean groups. */

	/* Real: the game calls this on every moving source, every frame, with the
	listener and the source in one call. */
	e->RegisterObjectMethod("sound", "bool set_position(float listener_x, float listener_y, float listener_z, float sound_x, float sound_y, float sound_z, float rotation = 0.0, float pan_step = 1.0, float volume_step = 1.0)", asFUNCTION(tga_sound_set_position9), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "string get_loaded_filename() const property", asFUNCTION(tga_sound_loaded_filename), asCALL_CDECL_OBJFIRST);

	/* Real: the master bus gain. */
	/* king: SOUND_AVAILABLE -- motor kullanilabilir mi (tembel kurulum
	yapip sonucu bildiriyor, gerekcesi tga_oyun_api.h). */
	e->RegisterGlobalFunction("bool get_SOUND_AVAILABLE() property", asFUNCTION(tga_oyun_sound_available), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_sound_master_volume() property", asFUNCTION(tga_get_master_volume), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_master_volume(float) property", asFUNCTION(tga_set_master_volume), asCALL_CDECL);
	/* MASTER EQ, uc bant dB. Imzalar king'le birebir. Okunan deger FMOD'un
	kabul ettigi deger (gerekce tga_dsp.h'de). */
	e->RegisterGlobalFunction("void sound_master_eq(float low, float mid, float high)", asFUNCTION(tga_master_eq_set), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_sound_master_eq_low() property", asFUNCTION(tga_master_eq_get_alt), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_master_eq_low(float) property", asFUNCTION(tga_master_eq_set_alt), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_sound_master_eq_mid() property", asFUNCTION(tga_master_eq_get_orta), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_master_eq_mid(float) property", asFUNCTION(tga_master_eq_set_orta), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_sound_master_eq_high() property", asFUNCTION(tga_master_eq_get_ust), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_sound_master_eq_high(float) property", asFUNCTION(tga_master_eq_set_ust), asCALL_CDECL);

	/* THE BUS TREE (tga_dsp.h has the shape and the reasoning). Two gains per
	bus - the player's setting and a duck - multiplied into the group's volume,
	both percentages like the master volume above rather than a second unit in
	the same mixer. The duck's optional ms gives a ramp instead of a step, so
	no caller has to write the fade loop by hand. */
	e->RegisterGlobalFunction("bool sound_bus_exists(const string &in)", asFUNCTION(tga_bus_var), asCALL_CDECL);
	e->RegisterGlobalFunction("void sound_set_bus_volume(const string &in, float pct)", asFUNCTION(tga_bus_set_volume), asCALL_CDECL);
	e->RegisterGlobalFunction("float sound_get_bus_volume(const string &in)", asFUNCTION(tga_bus_get_volume), asCALL_CDECL);
	e->RegisterGlobalFunction("void sound_set_bus_duck(const string &in, float pct, double ms = 0)", asFUNCTION(tga_bus_set_duck), asCALL_CDECL);
	e->RegisterGlobalFunction("float sound_get_bus_duck(const string &in)", asFUNCTION(tga_bus_get_duck), asCALL_CDECL);
	e->RegisterGlobalFunction("float sound_get_bus_duck_now(const string &in)", asFUNCTION(tga_bus_get_duck_now), asCALL_CDECL);
	e->RegisterGlobalFunction("void sound_bus_reset()", asFUNCTION(tga_bus_reset), asCALL_CDECL);

	/* Stubs: walls, materials and occlusion need a design of their own, so
	until then the world sounds open everywhere - a missing feature rather
	than a fault. */
	e->RegisterGlobalFunction("bool sound_environment_add_wall(float minx, float maxx, float miny, float maxy, float minz, float maxz, const string &in type = \"generic\", int id = -1)", asFUNCTION(tga_env_add_wall), asCALL_CDECL);
	e->RegisterGlobalFunction("bool sound_environment_add_platform(float minx, float maxx, float miny, float maxy, float minz, float maxz, const string &in type = \"generic\", int id = -1)", asFUNCTION(tga_env_add_platform), asCALL_CDECL);
	e->RegisterGlobalFunction("bool sound_environment_remove_wall(int id)", asFUNCTION(tga_env_remove_wall), asCALL_CDECL);
	/* PER UNIT OF LENGTH, every one of them: the model charges the ray's
	distance inside a box, not a flat amount per wall. */
	e->RegisterGlobalFunction("bool sound_environment_add_material(const string &in name, float freq_per_unit, float vol_per_unit = 0, float vol_start = 0, float rolloff_freq = 0, float rolloff_vol = 0)", asFUNCTION(tga_env_add_material), asCALL_CDECL);
	/* KING'IN BICIMI (Steam Audio duzeni) ayni isimde ikinci bir imza olarak.
	Belirsizlik YOK cunku king'in ilk YEDI float'i varsayilansiz: bir ile bes
	float yalnizca bizim bicimimize, yedi ya da sekiz yalniz king'inkine
	uyuyor (alti float ikisine de uymaz ve derleme hatasi verir, ki o da
	sessiz bir yanlis eslemeden iyidir). Esleme ve neyin KULLANILMADIGI
	tga_env.h'de yazili. */
	e->RegisterGlobalFunction("bool sound_environment_add_material(const string &in name, float abs_low, float abs_mid, float abs_high, float scattering, float trans_low, float trans_mid, float trans_high, float strength = 0)", asFUNCTION(tga_env_add_material_sa), asCALL_CDECL);
	e->RegisterGlobalFunction("double sound_environment_occlusion_freq(double lx, double ly, double lz, double sx, double sy, double sz)", asFUNCTION(tga_env_occlusion_freq), asCALL_CDECL);
	e->RegisterGlobalFunction("double sound_environment_occlusion_db(double lx, double ly, double lz, double sx, double sy, double sz)", asFUNCTION(tga_env_occlusion_db), asCALL_CDECL);
	e->RegisterGlobalFunction("double sound_environment_occlusion_oct(double lx, double ly, double lz, double sx, double sy, double sz)", asFUNCTION(tga_env_occlusion_oct), asCALL_CDECL);
	e->RegisterGlobalFunction("int sound_environment_wall_count(double lx, double ly, double lz, double sx, double sy, double sz)", asFUNCTION(tga_env_wall_count), asCALL_CDECL);
	e->RegisterGlobalFunction("int sound_environment_walls_total()", asFUNCTION(tga_env_walls_total), asCALL_CDECL);
	e->RegisterGlobalFunction("void sound_environment_set_auto_occlusion(bool)", asFUNCTION(tga_set_auto_occlusion), asCALL_CDECL);
	e->RegisterGlobalFunction("bool sound_environment_get_auto_occlusion()", asFUNCTION(tga_get_auto_occlusion), asCALL_CDECL);
	e->RegisterObjectMethod("sound", "void set_occlusion_cutoff(double) property", asFUNCTION(tga_sound_set_occlusion), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "double get_occlusion_cutoff() const property", asFUNCTION(tga_sound_get_occlusion), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "void set_occlusion_db(double) property", asFUNCTION(tga_sound_set_occlusion_db), asCALL_CDECL_OBJFIRST);
	/* WORLD OR INTERFACE. The engine cannot tell them apart -- tg plays its own
	footsteps and its menu clicks through the same pool and the same stationary
	call -- so the caller says. Default is world, so an unclassified sound
	behaves like its neighbours instead of being the one that stayed dry. */
	e->RegisterObjectMethod("sound", "void set_interface_sound(bool) property", asFUNCTION(tga_sound_set_interface), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "bool get_interface_sound() const property", asFUNCTION(tga_sound_get_interface), asCALL_CDECL_OBJFIRST);
	/* The same decision by name, for the four destinations interface_sound
	cannot express: "world", "ambience", "voice", "state", "music", "ui". */
	e->RegisterObjectMethod("sound", "void set_bus(const string &in) property", asFUNCTION(tga_sound_set_bus), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "string get_bus() const property", asFUNCTION(tga_sound_get_bus), asCALL_CDECL_OBJFIRST);
	e->RegisterObjectMethod("sound", "double get_occlusion_db() const property", asFUNCTION(tga_sound_get_occlusion_db), asCALL_CDECL_OBJFIRST);
	e->RegisterGlobalFunction("void tga_set_occlusion_q(double)", asFUNCTION(tga_set_occlusion_q), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_get_occlusion_q()", asFUNCTION(tga_get_occlusion_q), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_occlusion_glide(double)", asFUNCTION(tga_set_occlusion_glide), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_get_occlusion_glide()", asFUNCTION(tga_get_occlusion_glide), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_nyquist_clamp(double)", asFUNCTION(tga_set_nyquist_clamp), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_get_nyquist_clamp()", asFUNCTION(tga_get_nyquist_clamp), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_biquad_dump(const string &in yol, double fc, double q, double ton_hz)", asFUNCTION(tga_biquad_dump), asCALL_CDECL);
	e->RegisterGlobalFunction("void sound_environment_set_distance_gate(float en_az, float en_cok = 0)", asFUNCTION(tga_env_set_distance_gate), asCALL_CDECL);
	/* AKIS ESIGI, bayt: bu boyuttan buyuk dosyalar akitiliyor. Olculdu --
	5.6 MB lik bir ortam sesi tam cozulurken 806 ms, 300 farkli dosya 18.4
	saniye. 0 = hic akitma (eski davranis), cok buyuk bir deger = her seyi akit.
	Sayaclar esigin gercekten ne yaptigini gosteriyor, tahmin yerine. */
	e->RegisterGlobalFunction("void sound_set_stream_threshold(double bayt)", asFUNCTION(tga_set_stream_threshold), asCALL_CDECL);
	e->RegisterGlobalFunction("double sound_get_stream_threshold()", asFUNCTION(tga_get_stream_threshold), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_stream_count()", asFUNCTION(tga_stream_count), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_sample_count()", asFUNCTION(tga_sample_count), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_reset_stream_counts()", asFUNCTION(tga_reset_stream_counts), asCALL_CDECL);
	/* CANLI AKIS SAYISI. Aclik sayaci DENENDI VE ELENDI: FMOD'un starving /
	percentbuffered alanlari yerel dosya akislarinda kor (tga_engine.h'de
	olculmus sayilar). Bu sayi dogrulandi -- kirk akista 40, kapatinca 0 okur,
	ki birakilmis bir tutamacin defterde kalmadiginin da kaniti. */
	e->RegisterGlobalFunction("uint sound_stream_live()", asFUNCTION(tga_stream_live), asCALL_CDECL);
	e->RegisterGlobalFunction("void sound_reset_stream_health()", asFUNCTION(tga_reset_stream_health), asCALL_CDECL);
	/* Payi buyutmek icin kol -- pesinen buyutulmuyor, sayilar yeterli olup
	olmadigini soyluyor. */
	e->RegisterGlobalFunction("void sound_set_stream_buffer_ms(double ms)", asFUNCTION(tga_set_stream_buffer_ms), asCALL_CDECL);
	/* INIT ONCESI surum: init sonrasi cagri olculerek ETKISIZ bulundu (periyot
	400 ms'te kaldi, FMOD'un varsayilani). */
	e->RegisterGlobalFunction("void sound_set_stream_buffer_preinit(double ms)", asFUNCTION(tga_set_stream_buffer_ms_preinit), asCALL_CDECL);
	e->RegisterGlobalFunction("double sound_get_stream_buffer_preinit()", asFUNCTION(tga_get_stream_buffer_ms_preinit), asCALL_CDECL);
	/* PER-SES COZME ARABELLEGI: olculen tik periyodu FMOD'un bu alandaki
	varsayilaniyla (400 ms) BIREBIR ayni. */
	e->RegisterGlobalFunction("void sound_set_decode_buffer_ms(double ms)", asFUNCTION(tga_set_decode_buffer_ms), asCALL_CDECL);
	e->RegisterGlobalFunction("double sound_get_decode_buffer_ms()", asFUNCTION(tga_get_decode_buffer_ms), asCALL_CDECL);
	/* YALNIZ TEST ICIN: NRT'de senkron akisi kapatmak aclik sayacini
	kanitlanabilir kiliyor. Oyun bunu cagirmaz. */
	e->RegisterGlobalFunction("void tga_set_nrt_sync_streams(bool)", asFUNCTION(tga_set_nrt_sync_streams), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_get_nrt_sync_streams()", asFUNCTION(tga_get_nrt_sync_streams), asCALL_CDECL);
	/* THE LISTENER'S OWN MEDIUM: one lowpass for every world sound, because it
	is a property of the ears and not of any path. STW does the same thing on a
	bus (game_mix + src_mix[0..9] get "$slp:lowpass:350:0:0.5", ui_mix does
	not); here the spatialiser DSP exists only for positioned sounds, so the set
	it reaches is the same one. The VALUES come from the script, like every
	other material in this project. */
	e->RegisterGlobalFunction("void sound_environment_set_listener_medium(double cutoff_hz, double q = 0.5)", asFUNCTION(tga_set_listener_medium), asCALL_CDECL);
	e->RegisterGlobalFunction("double sound_environment_listener_medium_cutoff()", asFUNCTION(tga_get_listener_medium_cutoff), asCALL_CDECL);
	e->RegisterGlobalFunction("double sound_environment_listener_medium_q()", asFUNCTION(tga_get_listener_medium_q), asCALL_CDECL);
	e->RegisterGlobalFunction("double sound_environment_listener_medium_now()", asFUNCTION(tga_get_listener_medium_now), asCALL_CDECL);
	e->RegisterGlobalFunction("void sound_environment_set_listener_medium_glide(double per_block)", asFUNCTION(tga_set_listener_medium_glide), asCALL_CDECL);
	e->RegisterGlobalFunction("double sound_environment_listener_medium_glide()", asFUNCTION(tga_get_listener_medium_glide), asCALL_CDECL);
	e->RegisterGlobalFunction("void sound_environment_reset()", asFUNCTION(tga_env_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("void sound_environment_commit()", asFUNCTION(tga_env_commit), asCALL_CDECL);
	e->RegisterGlobalFunction("bool get_sound_environment_active() property", asFUNCTION(tga_env_active), asCALL_CDECL);
	e->RegisterGlobalFunction("int sound_environment_check_wall(float lx, float ly, float lz, float sx, float sy, float sz)", asFUNCTION(tga_env_check_wall), asCALL_CDECL);
	e->RegisterGlobalFunction("void sound_environment_set_strength_model(float base, float floor_hz = 1200)", asFUNCTION(tga_env_strength_model), asCALL_CDECL);
	e->RegisterGlobalFunction("string sound_environment_occlusion_info(float lx, float ly, float lz, float sx, float sy, float sz)", asFUNCTION(tga_env_occlusion_info), asCALL_CDECL);
	e->RegisterGlobalFunction("string sound_environment_sounds_debug()", asFUNCTION(tga_env_sounds_debug), asCALL_CDECL);
	e->RegisterGlobalFunction("string sound_environment_debug()", asFUNCTION(tga_env_debug), asCALL_CDECL);

	/* The old engine's diagnostic counters. They feed the measurement tools
	from the crackle hunt, not the game, and are NOT counted as stubs: a
	counter nobody promised to implement would sit in the stub report forever
	and make it useless for the question it answers. */
	e->RegisterGlobalFunction("bool get_king_realistic_distance() property", asFUNCTION(tgu_get_realistic_distance), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_king_realistic_distance(bool) property", asFUNCTION(tgu_set_realistic_distance), asCALL_CDECL);
	e->RegisterGlobalFunction("bool get_king_hrtf_valve() property", asFUNCTION(tgu_get_hrtf_valve), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_king_hrtf_valve(bool) property", asFUNCTION(tgu_set_hrtf_valve), asCALL_CDECL);
	e->RegisterGlobalFunction("bool get_king_occlusion_resonant() property", asFUNCTION(tgu_get_occlusion_resonant), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_king_occlusion_resonant(bool) property", asFUNCTION(tgu_set_occlusion_resonant), asCALL_CDECL);
	e->RegisterGlobalFunction("bool get_king_distance_quantize() property", asFUNCTION(tgu_get_distance_quantize), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_king_distance_quantize(bool) property", asFUNCTION(tgu_set_distance_quantize), asCALL_CDECL);
	e->RegisterGlobalFunction("bool get_king_phonon_propagation() property", asFUNCTION(tgu_get_phonon_propagation), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_king_phonon_propagation(bool) property", asFUNCTION(tgu_set_phonon_propagation), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_king_hrtf_near_radius() property", asFUNCTION(tgu_get_near_radius), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_king_hrtf_near_radius(float) property", asFUNCTION(tgu_set_near_radius), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_king_hrtf_raw_peak() property", asFUNCTION(tgu_get_raw_peak), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_king_hrtf_raw_peak(float) property", asFUNCTION(tgu_set_raw_peak), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_king_hrtf_in_peak() property", asFUNCTION(tgu_get_in_peak), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_king_hrtf_in_peak(float) property", asFUNCTION(tgu_set_in_peak), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_king_hrtf_out_peak() property", asFUNCTION(tgu_get_out_peak), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_king_hrtf_out_peak(float) property", asFUNCTION(tgu_set_out_peak), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_king_peak_seen() property", asFUNCTION(tgu_get_peak_seen), asCALL_CDECL);
	e->RegisterGlobalFunction("void set_king_peak_seen(float) property", asFUNCTION(tgu_set_peak_seen), asCALL_CDECL);
	e->RegisterGlobalFunction("double get_king_clamped_count() property", asFUNCTION(tgu_zero_d), asCALL_CDECL);
	e->RegisterGlobalFunction("double get_king_clamped_last() property", asFUNCTION(tgu_zero_d), asCALL_CDECL);
	e->RegisterGlobalFunction("double get_king_over_count() property", asFUNCTION(tgu_zero_d), asCALL_CDECL);
	e->RegisterGlobalFunction("double get_king_uyanma_count() property", asFUNCTION(tgu_zero_d), asCALL_CDECL);
	e->RegisterGlobalFunction("double get_king_iraksama_count() property", asFUNCTION(tgu_zero_d), asCALL_CDECL);
	e->RegisterGlobalFunction("float get_king_iraksama_peak() property", asFUNCTION(tgu_zero_f), asCALL_CDECL);
	e->RegisterGlobalFunction("string get_king_iraksama_name() property", asFUNCTION(tgu_empty_s), asCALL_CDECL);
	e->RegisterGlobalFunction("string get_king_peak_sound_name() property", asFUNCTION(tgu_empty_s), asCALL_CDECL);
	e->RegisterGlobalFunction("double get_king_nonfinite_count() property", asFUNCTION(tgu_zero_d), asCALL_CDECL);
	e->RegisterGlobalFunction("double get_king_nonfinite_last() property", asFUNCTION(tgu_zero_d), asCALL_CDECL);
	e->RegisterGlobalFunction("int get_king_playing_channels() property", asFUNCTION(tgu_playing_channels), asCALL_CDECL);
	e->RegisterGlobalFunction("int get_king_hrtf_frame_size() property", asFUNCTION(tgu_frame_size), asCALL_CDECL);
	e->RegisterGlobalFunction("int get_king_hrtf_block_min() property", asFUNCTION(tgu_frame_size), asCALL_CDECL);
	e->RegisterGlobalFunction("int get_king_hrtf_block_max() property", asFUNCTION(tgu_frame_size), asCALL_CDECL);


	return true;
}
