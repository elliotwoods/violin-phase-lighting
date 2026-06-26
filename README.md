# Violin Phase — Lighting Cue Alignment System

Cross-platform C++/JUCE system that re-aligns lighting cues to performances of
Steve Reich's *Violin Phase*. See `violin-phase-lighting-spec.md` for the full spec.

## ▶ Run the app

**Easiest — use the helper scripts** (they set up on first use and launch every time after):

| | Windows | macOS |
|---|---|---|
| Build + run | `run.bat` | `./run.sh` |
| Setup only | `setup.bat` | `./setup.sh` |

```sh
# Windows: double-click run.bat, or from a terminal:
run.bat

# macOS (first time, make them executable):
chmod +x run.sh setup.sh
./run.sh
```

`run` clones JUCE if needed, configures, (re)builds, and launches — so the *same command*
works for the first run and every run after. Override the JUCE location with the
`JUCE_PATH` env var. The manual steps below do exactly the same thing.

The GUI is the `vplight` target; the built executable lands at:

```
build/vplight/vplight_artefacts/RelWithDebInfo/Violin Phase Lighting.exe   (Windows)
build/vplight/vplight_artefacts/Violin Phase Lighting.app                  (macOS)
```

### First time (one-off setup)

JUCE isn't bundled. Clone it to a **short** path — this project sits at a deep path, and
JUCE's bundled SDK paths would otherwise exceed Windows' MAX_PATH. Then configure with the
app enabled and build:

```sh
git clone --depth 1 --branch 8.0.4 https://github.com/juce-framework/JUCE.git C:/juce
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DVPLIGHT_BUILD_APP=ON -DJUCE_PATH=C:/juce
cmake --build build --config RelWithDebInfo --target vplight
```

Launch it (PowerShell):

```powershell
& ".\build\vplight\vplight_artefacts\RelWithDebInfo\Violin Phase Lighting.exe"
```

### Every time after (e.g. now)

`build/` is already configured — no re-clone, no re-configure. Just rebuild and run:

```sh
cmake --build build --config RelWithDebInfo --target vplight
```
```powershell
& ".\build\vplight\vplight_artefacts\RelWithDebInfo\Violin Phase Lighting.exe"
```

If you haven't changed any code, skip the build and just run (or double-click) the exe.
Your settings (mode, violin, ADSR, OSC host/port, simulate parameters, zoom) are
auto-restored from the last session, and Save/Load preset buttons handle named presets.

> Full GUI walkthrough and the headless-core build/test instructions are below.

## Layout

```
vpcore/      headless C++17 core (no JUCE, no audio device, no GUI, no wall clock)
tests/       deterministic doctest suite (no hardware, no user input)
vplight/     JUCE shell: audio I/O, OSC to MadMapper, preview GUI, simulate mode
third_party/ vendored single-header deps (nlohmann/json, doctest, dr_libs)
data/        manifest.json mapping corpus files -> violins/roles
Source audio/, Source MIDI/, Lighting/   the provided corpus
reference/midi-notes-preview/             the existing JS visualiser (mirrored by the GUI)
```

`vpcore` is fully unit-tested; `vplight` is a thin wiring layer. The split is what
makes the algorithms testable without hardware: time comes from an injected
`Clock`, audio arrives as plain buffers, output goes to an abstract `OutputSink`.

## Build & test (headless core)

Requires CMake ≥ 3.24 and a C++17 compiler (tested with MSVC 14.5 / VS 2026).

```sh
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config RelWithDebInfo --target vpcore_tests
ctest --test-dir build -C RelWithDebInfo --output-on-failure
```

The suite proves the spec tolerances against synthetic ground truth: onset
precision/recall + timing, pitch accuracy (incl. vibrato/noise), offline-aligner
warp recovery (median < 20 ms), and for the live follower 100% index correctness
on clean warps, ≤ 2-cell recovery after a slip, and no permanent desync over the
real (repetitive) corpus sequence.

## Build & run (JUCE shell, vplight)

JUCE is not bundled. Because this project sits at a deep path, clone JUCE to a
**short** path so its bundled SDK paths stay within Windows' MAX_PATH:

```sh
git clone --depth 1 --branch 8.0.4 https://github.com/juce-framework/JUCE.git C:/juce
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DVPLIGHT_BUILD_APP=ON -DJUCE_PATH=C:/juce
cmake --build build --config RelWithDebInfo --target vplight
```

The app (`build/vplight/vplight_artefacts/.../Violin Phase Lighting.exe`). Layout:
**preview on the left** (ScoreView over the light-lane visualiser), **options on the
right**, status along the bottom.
- **ScoreView** shows all four violins' note tracks on the score-time axis with a
  playhead at the follower's current position (and a ground-truth playhead in
  Simulate). The Solo violin is badged LIVE/following; the others are baked.
- **Simulate** has a **Source** selector that makes explicit what is fed:
  - *Event (exact ground truth)* — a time-warped ground-truth onset stream fed
    straight to the follower (no audio, no detector).
  - *Audio: real recording* — the real isolated recording, time-warped, run through
    the actual pitch/onset detector → follower.
  - *Audio: SoundFont synth* — same, but using SoundFont-synthesised violin audio
    (see `tools/synthesize_violin.py`); falls back to the recording / synthetic tones
    if the WAV is absent.
  A **Scenario** selector adds tempo/drift/phasing and (Event) dropped/inserted
  onsets + pitch errors.
- **Live** follows the violin on the **selected input channel** (Audio Input combo;
  "Audio device settings" for device/rate) and streams cues over OSC. *Resync* is the
  manual backup.
- **ADSR** sliders adjust the light envelope live; **Display** toggles show
  gridlines / lane numbers / note names.

OSC schema (configurable): `/vp/light/<id>` float in [0,1]; optional
`/vp/light/<id>/on|off`.

### SoundFont synth audio (optional, offline)
`tools/synthesize_violin.py` renders each violin's note MIDI to a violin WAV
(`data/synth/violinN.wav`) with **FluidSynth** + a General-MIDI SoundFont, consumed
by the *Audio: SoundFont synth* source. Lightweight and fully local — no ML / no
TensorFlow. It forces the violin patch (GM program 40) onto the MIDI, then renders.

Setup:
```sh
# a tiny env just for the MIDI program-change helper
conda create -n vpsynth -c conda-forge --override-channels python=3.11 pip -y
conda run -n vpsynth pip install mido
```
Provide the two pieces it needs (both auto-detected; not committed — large/binary):
- **FluidSynth** Windows binary → extract the official release under `tools/fluidsynth/`
  (https://github.com/FluidSynth/fluidsynth/releases). Or pass `--fluidsynth PATH`.
- **A SoundFont** (`.sf2`) with a violin patch → drop into `data/soundfonts/`, e.g.
  GeneralUser GS (https://github.com/mrbumpy409/GeneralUser-GS). Or pass `--soundfont PATH`.

Then:
```sh
conda run -n vpsynth python tools/synthesize_violin.py
```
This writes `data/synth/violin{1,2,3,4}.wav` (48 kHz). Pick *Audio: SoundFont synth*
in the Simulate panel. (If you'd rather not synthesise at all, *Audio: real recording*
uses the actual isolated recordings and needs no setup.)

## Notes / open items

- `data/manifest.json` maps the four violins to their audio + note + lighting MIDI
  and declares each light-id range; ranges are validated on load. The Solo track is
  the live-followed violin (there is no separate "Violin 2"). Confirm the pairing if
  files change.
- Detector/follower/ADSR parameters are tuned against the synthetic metric harness;
  re-tune against live audio during setup (the harness prints distributions).
- Confirm JUCE's license tier before distributing the shell closed-source.
