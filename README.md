# Violin Phase — Lighting Cue Alignment System

Cross-platform C++/JUCE system that re-aligns lighting cues to performances of
Steve Reich's *Violin Phase*. See `violin-phase-lighting-spec.md` for the full spec.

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

The app (`build/vplight/vplight_artefacts/.../Violin Phase Lighting.exe`):
- **Simulate** modes play a synthetic scenario (tempo/drift/phasing, optionally
  with dropped/inserted onsets and pitch errors) through the *same*
  follower → CueRouter → AdsrEngine path, rendered to the lanes — verify the
  algorithm with no audio hardware.
- **Live** mode follows the violin on the selected audio input and streams cues
  over OSC. Set the MadMapper host/port and click *Connect OSC*. *Resync* is the
  manual backup. Tempo/confidence are shown live.

OSC schema (configurable): `/vp/light/<id>` float in [0,1]; optional
`/vp/light/<id>/on|off`.

## Notes / open items

- `data/manifest.json` maps the four violins to their audio + note + lighting MIDI
  and declares each light-id range; ranges are validated on load. The Solo track is
  the live-followed violin (there is no separate "Violin 2"). Confirm the pairing if
  files change.
- Detector/follower/ADSR parameters are tuned against the synthetic metric harness;
  re-tune against live audio during setup (the harness prints distributions).
- Confirm JUCE's license tier before distributing the shell closed-source.
