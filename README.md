# HS Sound + plugins (NVGT)

Source of the NVGT C++ plugins used by New World. The audio engine is **HS Sound** (`hs_sound.dll`), renamed and adopted by Jardel with the original author **erray007**'s authorization; original credit to erray007 is kept. It was formerly called tg_audio, and the `tga_*` script API remains as compatibility aliases. Each folder is copied into
`nvgt/plugin/` and built with NVGT's own scons.

## Contents

| Folder | What |
|---|---|
| `hs_sound/` | HS Sound, the audio engine: FMOD for mixing, Steam Audio for HRTF, occlusion and reflections, Opus for voice chat. Tests in `hs_sound/tests/`. |
| `map_system/` | The map/tile system plugin (`map_system.cpp` + `_SConscript`). |
| `fmod/` | The minimum FMOD Core set HS Sound builds against: headers in `inc/`, libraries per platform in `lib/`. See `fmod/SURUM.txt`. |
| `.github/workflows/` | CI: HS Sound + map_system for Windows, Android and macOS, map_system alone for Linux. |

## Build

1. Get the NVGT source (https://nvgt.dev).
2. Copy `hs_sound/` and `map_system/` into `nvgt/plugin/`.
3. HS Sound finds FMOD in this repo's `fmod/` (as `../tg_plugins/fmod` next to
   the NVGT tree, or `../fmod` next to the plugin). Steam Audio (phonon) and
   Opus come from NVGT's own dependency set.
4. Run `scons`.

## Installing the DLLs

A freshly built DLL goes to **every** place that loads it, or the old one keeps
running and the error ("Unable to load map_system", a missing bus) points
nowhere:

- `C:\nvgt\lib\`: `.nvgt` scripts load plugins from here.
- The game's `lib/` folder next to a compiled `.exe`.

## Licenses

FMOD and Steam Audio binaries are under their own licenses. Steam Audio is
Apache 2.0, Opus is BSD 3-Clause, FMOD is under the FMOD EULA.
