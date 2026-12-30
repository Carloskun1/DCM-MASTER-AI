# DCM MASTER AI

**Professional AI Audio Mixing & Mastering Plugin** — by **DCM Records**

DCM MASTER AI analyzes real audio and builds a concrete DSP plan per track:
intelligent EQ (dynamic mud/harsh cuts, resonance suppression, de-esser),
program-dependent compression, 3-band multiband, saturation, exciter,
transient shaping, cleanup expander, intelligent reverb/delay (opt-in, capped),
bass-mono stereo imaging and a look-ahead limiter with true-peak control.
Local analysis only — no cloud, no subscription, no external service.

## Features

- **AUTO MASTER** — full automatic mastering chain, loudness-routed to target
- **VOCAL MASTER** — vocal-focused: clarity, de-essing, AGC consistency
- **MIX ASSISTANT** — gentle glue, no limiting
- **MASTERING PRO** — advanced mastering, manual macros lead
- **CLEAN AUDIO** — noise-floor cleanup and correction only
- **ANALYZE** — technical report only, zero processing
- Targets: Streaming, Spotify, YouTube, Apple Music, Distribution
- Genre-aware processing (Trap, Trap Sad/Soul/Romántico, R&B, Hip-Hop, Pop,
  Reggaeton, Electronic, Hyperpop, Rock, Acoustic, Ballads, Worship)
- BS.1770-4 LUFS (M/S/I), LRA, 4x true-peak metering, correlation & width
- Master button with before/after bypass, undo/reset, state recall
- 44.1–192 kHz, mono/stereo, 64-bit processing, 5 ms lookahead latency
  (only while the limiter stage is active)

### Standalone workstation (v1.2)

- IMPORT AUDIO / OPEN FILE, or drag and drop a file onto the window: WAV, MP3,
  FLAC, AIFF, OGG with waveform, file name, duration, format, sample rate,
  bit depth, channel count, input peak and integrated LUFS
- Transport: play, pause, stop, restart, waveform scrubbing, position, volume —
  hear the original before mastering
- MASTER MY TRACK on the whole file: LITE (fast) or PRO (multithreaded render
  with a second loudness-calibration pass)
- ORIGINAL/MASTERED A/B with optional loudness matching
- EXPORT MASTER: WAV 16/24/32f, MP3 128/192/256/320 kbps (LAME, bundled next
  to the Windows EXE) or FLAC 16/24-bit, with sample-rate choice; the
  original file is never overwritten

## Build (all platforms)

Requirements: CMake ≥ 3.22, a C++17 compiler, and JUCE 8.0.15 pinned in
`ThirdParty/JUCE` (not committed; fetch it once):

```bash
git clone --depth 1 --branch 8.0.15 \
    https://github.com/juce-framework/JUCE.git ThirdParty/JUCE

cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
```

On Linux install the usual JUCE dependencies first:
`libasound2-dev libfreetype6-dev libfontconfig1-dev libx11-dev libxcomposite-dev
libxcursor-dev libxext-dev libxinerama-dev libxrandr-dev libxrender-dev
libglu1-mesa-dev pkg-config`. (The workspace itself carries a local ALSA build in
`ThirdParty/alsa-lib`, which is gitignored and only needed in rootless sandboxes;
point `PKG_CONFIG_PATH` at `ThirdParty/alsa-lib/sysroot/lib/pkgconfig` to use it.)

Artifacts land in `build/DcmMasterAi_artefacts/Release/`:

| Format    | Path                                            |
|-----------|-------------------------------------------------|
| VST3      | `VST3/DCM MASTER AI.vst3`                       |
| AU (macOS)| `AU/DCM MASTER AI.component`                    |
| Standalone| `Standalone/DCM MASTER AI` (`.exe` on Windows)  |

Headless DSP/AI self-test:

```bash
cmake --build build --target dcm_selftest -j4 && ./build/dcm_selftest
```

## Download (Windows x64)

**Compiled Windows 64-bit VST3 + Standalone ZIP (v1.1.0):**
<https://github.com/Carloskun1/DCM-MASTER-AI/releases/download/v1.1.0-windows-x64/DCM-MASTER-AI-Windows-x64-v1.1.0.zip>

A copy lives in `dist/DCM-MASTER-AI-Windows-x64-v1.1.0.zip`. It contains
`VST3/DCM MASTER AI.vst3` (`Contents/x86_64-win/DCM MASTER AI.vst3`),
`Standalone/DCM MASTER AI.exe` and `README.txt`. Built on the Windows runner
with MSVC Release x64 (`cmake -B build-win -S . -G "Visual Studio 17 2022"
-A x64 -DCMAKE_BUILD_TYPE=Release` then
`cmake --build build-win --config Release --target DcmMasterAi_VST3 DcmMasterAi_Standalone`).

## Install

**Windows** — close your DAW, copy the whole `DCM MASTER AI.vst3` folder into
`C:\Program Files\Common Files\VST3\` (administrator rights needed).

**macOS** — copy `DCM MASTER AI.vst3` into `/Library/Audio/Plug-Ins/VST3/`
and the `.component` into `/Library/Audio/Plug-Ins/Components/` (AU).
Sign and notarize for Gatekeeper.

**Linux** — copy into `~/.vst3/`.

FL Studio, Ableton Live, Cubase, Studio One, REAPER and Logic Pro (AU) scan
the standard folders above; rescan plugins after copying.

## First run (FL Studio)

1. Options › Manage plugins › **Find more plugins** to rescan VST3.
2. Insert **DCM MASTER AI** on a mixer channel (usually Master).
3. Play the track for ~2 seconds, then press **MASTER MY TRACK**. The analysis
   thread measures loudness, tonal balance, resonances, dynamics and stereo
   image, and applies the generated plan (EQ, compressor, reverb, saturation,
   stereo width, limiter). The status line shows the report.
4. Use the macros to shape the result: `INPUT`/`OUTPUT` gain (dB),
   `INTENSITY` (mastering depth), `PRESENCE` (clarity/exciter),
   `REVERB` (wet amount), `WIDTH` (stereo image). The mode selector picks
   AUTO MASTER, VOCAL MASTER, MIX ASSISTANT, MASTERING PRO, CLEAN AUDIO or
   ANALYZE; the target selector picks Streaming, Spotify, YouTube, Apple Music
   or Distribution.
5. **BEFORE / AFTER** toggles the host bypass parameter for A/B listening.
   UNDO/RESET restore the previous/default settings; state saves with the project.

## Troubleshooting

- **Plugin not listed** — confirm `DCM MASTER AI.vst3\Contents\x86_64-win\DCM
  MASTER AI.vst3` exists, then rescan VST3 in the DAW; FL Studio must be 64-bit.
- **MASTER MY TRACK shows nothing** — audio must run through the plugin for at
  least 1.5 s before the report is produced; play the track while the plugin is
  active, then press it again.
- **Audio sounds delayed after mastering** — expected: the look-ahead limiter
  adds 5 ms of latency, reported to the host for delay compensation; it is 0
  while no plan with the limiter is active and during bypass the dry signal is
  delayed by the same amount to stay aligned.
- **BEFORE/AFTER has no effect** — make sure the host's bypass is not forcing
  the plugin off; BEFORE/AFTER drives the same bypass parameter.

## Verification

`dcm_selftest` (32 checks) asserts on synthesized material: BS.1770 meter
calibration (1 kHz sine → −3.05 LUFS measured vs −3.01 reference), loudness
routing direction, true-peak ceiling compliance, NaN-free output, mud band
not boosted, resonance detection → notch in plan, limiter gain reduction on
hot input, bit-transparent bypass, bypass alignment with active limiter
latency, reverb wet ceiling, genre classification sanity for trap-like and
acoustic-like mixes, 96 kHz asynchronous analysis, and plan swaps from the
AI thread without glitches or races.

`pluginval` (strictness 10, headless — GUI tests skipped because the build
container has no display) passes all 21 VST3 checks: `SUCCESS`.

`dist/` holds the compiled Linux VST3 + Standalone from this workspace.
The CI workflow (`.github/workflows/build.yml`) builds Windows x64 Release
(VST3 + Standalone), runs the self-test and pluginval, and packages the
downloadable ZIP `DCM-MASTER-AI-Windows-x64-v1.1.0.zip` as the
`DCM-MASTER-AI-Windows-x64-VST3` artifact (also attached to GitHub Releases
by the `release` job when a `v*` tag is pushed).
macOS builds VST3 + AU + Standalone on the macOS runner.

## Repo layout

```
Source/Dsp/        engine, EQ, dynamics, saturation, space, limiter, meters
Source/AI/         feature extraction, genre model, planner, async analyzer
Source/            plugin processor (parameters, state, undo) + UI
Tests/             headless DSP self-test
dist/              compiled Linux VST3 bundle + Standalone app
ThirdParty/JUCE    JUCE 8.0.15 (cloned, not committed; see Build)
ThirdParty/alsa-lib  local ALSA build for rootless sandboxes (not committed)
```

The AI runs on a background thread fed by a lock-free FIFO from the audio
thread; analysis, planning and buffer setup never run on the audio thread.
A short mutex serializes plan publication with audio processing so a new
plan is never read half-applied; the processor reports the limiter's
lookahead latency to the host when a plan activates it.

© DCM Records. JUCE is licensed under the AGPLv3 (see
`ThirdParty/JUCE/LICENSE.md`).
