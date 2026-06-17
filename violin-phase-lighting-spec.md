# Violin Phase — Lighting Cue Alignment System

## Spec for implementation (target: Claude Code)

This document specifies a cross-platform C++/JUCE application that re-aligns
lighting cues to performances of Steve Reich's *Violin Phase*. It is written to
be implemented incrementally; build the headless core and its tests first, then
the shell and GUI.

---

## 1. Background and problem statement

*Violin Phase* (Reich, 1967) is a phasing piece: up to four violins play the
**same short repeating pattern**, drifting out of phase with each other. The
musically relevant consequences for this system:

- **Extreme repetition, small pitch vocabulary.** Detecting *a* note tells you
  almost nothing about position. What matters is the **index** into a known,
  fixed note sequence.
- **Phasing changes timing, never sequence.** A performer accelerates and
  decelerates, but always plays the same notes in the same order. So following
  reduces to: detect onsets, keep the correct index, absorb the rest as local
  tempo variation.
- **The dominant failure mode is index drift.** One missed or doubled onset
  shifts the index by one and then *silently* corrupts every subsequent cue,
  because every repetition looks identical. Defending against this is the
  central engineering problem, and it is specific to this piece.

### Performance setup
- 4 violins. Three are **pre-recorded** (isolated mono tracks). One (violin 2)
  is **live**.
- Each violin has a reference note MIDI track and a lighting-cue MIDI track,
  where **each MIDI note number in the lighting track encodes a distinct light**.
- Lighting output is an **ADSR-shaped intensity per light**, sent to
  **MadMapper** (OSC by default).

### Two jobs
1. **Offline (pre-recorded violins):** re-time each violin's lighting cues to a
   new recording in advance, bake the result, and replay it clocked to transport.
2. **Live (violin 2):** follow the live violin in real time and fire its lighting
   cues on-note, robust to arbitrary phasing, without operator input (with a
   manual resync available as backup).

---

## 2. Goals and non-goals

**Goals**
- Reliable, autonomous real-time following of one monophonic violin against a
  known fixed note sequence, robust to phasing, jitter, and occasional
  missed/extra onsets.
- Offline alignment of isolated mono recordings to reference, baked to cues.
- ADSR-shaped per-light output to MadMapper over OSC (MIDI as alternative).
- A preview GUI mirroring the user's existing MIDI/ADSR visualiser.
- A headless, deterministic test suite (incl. synthetic data) that proves
  correctness without user input or audio hardware.

**Non-goals**
- Polyphonic / mixed-track transcription. All inputs are isolated mono violins.
- Source separation.
- Driving DMX/Art-Net directly (MadMapper is the output endpoint; it handles
  fixture output).
- Authoring the lighting design itself — cues are given.

---

## 3. High-level architecture

Two layers. The split is mandatory: it is what makes the system unit-testable
without hardware.

```
┌───────────────────────────────────────────────────────────────┐
│  vplight  (JUCE shell — NOT unit tested, thin)                  │
│   audio device I/O · transport · OSC sink · GUI/preview         │
└───────────────────────────────────────────────────────────────┘
                  │ feeds audio blocks / pulls cue values
                  ▼
┌───────────────────────────────────────────────────────────────┐
│  vpcore  (headless C++17, no JUCE — fully unit tested)          │
│   Score · FeatureExtractor · OfflineAligner · LiveFollower      │
│   AdsrEngine · CueRouter · OutputSink (interface) · Clock       │
│   SyntheticGenerator + WarpModel (test support)                 │
└───────────────────────────────────────────────────────────────┘
```

- `vpcore` has **no dependency on JUCE, no audio device, no GUI, no real wall
  clock**. Time comes from an injected `Clock`. Audio comes in as plain sample
  buffers. Output goes to an abstract `OutputSink`. This guarantees every
  algorithm can be driven deterministically from tests.
- `vplight` wires `vpcore` to real audio I/O, a real OSC sink, a real clock, and
  the GUI.
- Prefer permissively licensed or self-implemented DSP (see §10). Avoid GPL
  dependencies if the binary is to be distributed closed-source.

---

## 4. Data model and inputs

### 4.1 Provided corpus (reference)
The user supplies a folder containing, for each of the 4 violins:
- an **isolated mono audio recording** (the original reference performance),
- a **reference note MIDI** track (the exact notes of that violin),
- a **lighting-cue MIDI** track (note number = light ID), aligned to the
  reference note timeline.

> **ASSUMPTION — confirm against the actual folder.** Expected: one mono WAV
> per violin (e.g. `violin{1..4}.wav`), one `.mid` per violin for notes, one
> `.mid` per violin for lighting. Claude Code must inspect the folder, detect
> the real layout/sample rate/format, and adapt. Do not hardcode names; load via
> a small manifest (JSON) that maps files to roles, generated by inspection and
> confirmed by the user.

### 4.2 Score representation (`vpcore::Score`)
Per violin:
- `notes`: ordered list of `{ refTimeSec, pitchMidi, durationSec }` from the
  note MIDI. This is the **fixed sequence** the follower indexes into.
- `lightCues`: ordered list of `{ refTimeSec, lightId, velocity, durationSec }`
  from the lighting MIDI.
- `noteToCues`: association from each note index to zero or more light cues.

> **ASSUMPTION — confirm.** Lighting cues are associated to notes by onset
> coincidence within a tolerance (default 15 ms): each lighting note is attached
> to the nearest reference note. Support: a note with no cue, and a note with
> multiple cues (chord of lights). The association is computed once from the
> reference and is what gets warped/followed. If the real mapping is explicit
> (e.g. channel or naming convention) rather than time-coincident, use that
> instead.

### 4.3 Light/output mapping
- A config (JSON) maps `lightId` → OSC address (and/or MIDI channel/CC).
- Default OSC schema (configurable, to be matched to the MadMapper control
  surface): continuous intensity `/vp/light/<id>` as a float in `[0,1]` streamed
  at the output rate; optional discrete `/vp/light/<id>/on` and `.../off`.

---

## 5. Core modules (`vpcore`)

### 5.1 `FeatureExtractor`
Streaming, block-based.
- STFT (Hann window). Suggested: window 1024–2048, hop ≈ 5–10 ms at 48 kHz.
  Use a permissively licensed FFT (e.g. KissFFT/PFFFT) or JUCE's FFT *only*
  behind a core-side interface so `vpcore` stays JUCE-free in tests.
- **Onset detection:** spectral flux (or complex-domain) onset envelope with
  adaptive thresholding and peak picking. Expose detection latency explicitly.
- **Pitch detection (monophonic):** YIN or MPM/McLeod pitch method. Robust to
  vibrato. Return f0 + confidence per frame.
- Output: a stream of `Frame{ tSec, onsetStrength, f0Hz, f0Conf }` plus discrete
  `Onset{ tSec, strength }` events.

### 5.2 `OfflineAligner` (the easy half)
- Input: reference features (from reference audio, or synthesized from note
  MIDI) + new-recording features for the **same** violin (mono → clean).
- Method: DTW on chroma + onset-envelope features, with standard monotonicity/
  continuity constraints. A multi-resolution DTW is fine for full-length tracks.
- Output: `WarpPath` — a monotone, queryable map `refTime → perfTime` (and
  inverse), with interpolation between anchors.
- **Baking:** apply the inverse warp to that violin's `lightCues` to produce a
  re-timed cue list on the new performance timeline. Persist as MIDI and/or an
  internal cue file. These are replayed clocked to transport — no following at
  runtime for pre-recorded parts.

### 5.3 `LiveFollower` (the hard half)
Streaming, deterministic given an input frame stream and a `Clock`.

State: current note `index`, local `tempoEstimate`, `confidence`,
`lastOnsetTime`.

Per detected onset:
1. **Advance** index by the nominal step (usually +1).
2. **Validate** using pitch: compare a sliding window of the last *N* detected
   pitches (default N = 4–6) against the expected pitch window at the candidate
   index, over a small search range (±k positions). Choose the index that best
   matches; this catches and corrects single-note **insertions/deletions before
   they propagate**. This pitch-window validation is the primary defense against
   index drift and is reliable *because* the pitch sequence is fixed and cyclic.
3. **Update tempo** from inter-onset intervals vs reference spacing (robust /
   smoothed; must tolerate the deliberate accel/decel of phasing).
4. **Emit** `NoteEvent{ index, tSec, confidence }`.

Additional robustness:
- **Section anchors.** The piece is "stepped"; pattern changes, new entries, and
  resulting-pattern doublings are distinctive. Mark these in the score and allow
  hard re-anchoring of the index when a confident anchor is recognised.
- **Anticipatory scheduling.** When confidence and tempo are stable, schedule the
  *next* cue at the predicted onset time so it lands on-note rather than after
  detection latency. Fall back to reactive firing when tempo is unstable (e.g.
  mid-phase-transition). The ADSR attack ramp (§5.4) further masks residual
  latency.
- **Confidence + recovery.** Track a confidence metric. On sustained low
  confidence, enter a re-acquire mode that re-matches a longer pitch window
  against the whole local neighbourhood. Expose `forceResync(index)` for the
  manual backup control.

> Design note: this follower is intentionally *not* a generic score follower.
> It exploits the fixed cyclic sequence directly, which is both simpler and more
> robust on this specific repertoire than a general HMM/DTW follower.

### 5.4 `AdsrEngine`
- One ADSR generator per light channel. Parameters per channel (A, D, S, R),
  configurable; defaults chosen for an attack short enough to read as on-note.
- API: `trigger(channel, velocity, tSec)`, `release(channel, tSec)`,
  `render(channel, tSec) → float[0,1]`. Sample/block accurate and pure (same
  inputs → same outputs) for testability.
- Retrigger policy on repeated notes and release policy (driven by note duration
  vs a chosen visual decay) are configurable. Match the user's existing
  visualiser behaviour (§7).

### 5.5 `CueRouter`
- Maps `NoteEvent.index` (live) or scheduled baked cues (pre-recorded) →
  `lightId`(s) via the score's `noteToCues`, triggers the `AdsrEngine`, and
  pushes channel values to the `OutputSink` at the output rate (≥ 60 Hz).

### 5.6 `OutputSink` (interface) and `Clock` (interface)
- `OutputSink`: `sendLight(lightId, value)` / discrete on-off. Implemented as
  OSC in the shell; a recording mock in tests captures the full timestamped
  output stream for assertions.
- `Clock`: real wall clock in the shell; a **simulated clock** in tests so the
  "live" path can be fed synthetic audio and advanced deterministically.

---

## 6. Real-time and threading constraints (`vplight`)

- Audio I/O thread is **real-time safe**: no allocations, locks, file/network
  I/O, or logging.
- Audio thread → **lock-free FIFO** of sample blocks → analysis worker thread
  (FFT, onset, pitch, follower) → lock-free FIFO of `NoteEvent`s.
- ADSR rendered at the output rate; OSC sent from a non-RT sender thread/timer.
  OSC must never block the audio thread.
- Targets (48 kHz, block 64–128):
  - Onset detection latency < 25 ms.
  - OSC output update rate ≥ 60 Hz.
- **Headless test mode** reuses the exact same analysis/follower path but feeds
  blocks synchronously under the simulated clock — guaranteeing tests exercise
  production code, deterministically.

---

## 7. Preview GUI (`vplight`)

Mirror the visual language of the user's existing MIDI/ADSR visualiser (the user
will provide its source and/or screenshots; match its layout and ADSR rendering).
Minimum content:
- Per-light **intensity lanes** showing the ADSR envelopes over time (the actual
  output), plus the reference note grid / piano-roll.
- For pre-recorded parts: the baked, warped cue timeline against transport.
- For the live part: a **position cursor** at the current follower index,
  a tempo/confidence readout, and a **manual resync** control (button + optional
  hotkey/MIDI pedal input) that calls `forceResync`.
- Transport controls; device/OSC configuration.

---

## 8. Synthetic data and test strategy

The provided corpus is the **reference**. New performances (offline input #4 and
live input #5) are simulated by warping the reference, giving exact ground truth.

### 8.1 `SyntheticGenerator` + `WarpModel`
Two tiers:
- **Tier 1 — synthetic tones (exact ground truth):** render simple
  violin-like tones (or short note samples) at controlled onset times from a
  `WarpModel`. Ground-truth onsets/pitches are known exactly. Use for
  follower-logic, slip, and tempo tests.
- **Tier 2 — warped real audio (realistic timbre):** time-warp the reference
  recordings by a known `w(t)` (WSOLA or phase vocoder). Ground-truth onsets are
  the warped reference onsets. Use for onset/pitch detector and offline aligner
  tests.

`WarpModel` composition includes:
- global tempo offset; smooth tempo drift;
- **phasing ramps** (accelerate to +1/+2 sixteenths then hold — mimicking the
  piece's stepped structure); local timing jitter (Gaussian);
- **adversarial perturbations:** dropped onset, inserted (spurious) onset, pitch
  error, brief dropout/silence, added broadband noise and light reverb.

Each generated case carries its ground-truth warp + expected cue stream.

### 8.2 Unit / integration tests (no user input, no hardware)
Assert against ground truth with explicit tolerances (tune during build):
- **Onset detector:** precision/recall and timing error on Tier-1.
- **Pitch detector:** accuracy under vibrato and noise.
- **OfflineAligner:** recovers injected warp — median error < 10 ms, p95 < 30 ms.
- **LiveFollower:**
  - 100% index correctness on non-adversarial warps (offset/drift/jitter/phasing).
  - Cue timing error vs ground truth: median < 20 ms, p95 < 40 ms.
  - After a single induced slip (drop/insert), **recovers within ≤ 2 pattern
    cells** and resumes 100% correctness.
  - **No permanent desync** over a full-length synthetic run.
- **AdsrEngine:** envelope matches analytic ADSR within float tolerance;
  retrigger and release policies correct.
- **End-to-end (headless):** feed warped audio for all parts (3 baked offline +
  1 fed frame-wise as "live" under the simulated clock); assert the complete
  timestamped output stream matches ground truth within tolerance, with zero
  user input.

Report metrics (timing-error distributions, index-correctness rate, recovery
time) so tuning is measurable, not vibes.

---

## 9. Milestones

1. `vpcore` data model + MIDI loading + note↔cue association + `AdsrEngine` +
   tests.
2. `FeatureExtractor` + `OfflineAligner` + baking + Tier-2 generator + alignment
   tests.
3. `SyntheticGenerator` / `WarpModel` (both tiers) + ground-truth harness.
4. `LiveFollower` (index + pitch validation + tempo + anchors + resync) +
   headless follower tests against synthetic "live" feed. **Core reliability
   milestone.**
5. `vplight` shell: audio I/O, transport, playback of the 3 pre-recorded tracks,
   OSC sink to MadMapper.
6. Preview GUI mirroring the existing visualiser; manual resync control.
7. Full-piece integration test + tuning of detector/follower/ADSR parameters.

---

## 10. Licensing / dependencies to confirm

- **JUCE:** confirm the license tier appropriate for how this will be
  distributed before relying on it in shippable form.
- **DSP libraries:** prefer permissive (FFT: KissFFT/PFFFT; implement YIN/MPM and
  spectral-flux onset directly — they're small). Avoid GPL libs (e.g. aubio) if
  the product must remain closed-source.

---

## 11. Open questions to confirm before/early in the build

1. **Folder layout & formats** of the provided corpus (filenames, sample rate,
   one mono WAV per violin, `.mid` per violin for notes and lighting?). Generate
   and confirm a manifest.
2. **Lighting↔note association rule:** time-coincident onset (default), or an
   explicit channel/naming mapping? Handle no-cue notes and multi-light chords.
3. **MadMapper control protocol:** OSC (default) vs MIDI; exact address/CC
   scheme to match its control surface.
4. **Existing visualiser:** the user provides source/screenshots; confirm which
   visual elements and ADSR behaviour to match.
5. **Playback ownership:** this app plays back the 3 pre-recorded tracks
   (recommended — their baked cues are then trivially clocked to transport and
   need no following). Confirm, or specify the external transport/sync source if
   not.
6. **Live input routing:** which audio interface / channel carries violin 2.
7. **Does the live violinist phase against the playback** (loose shared
   reference) or freely in their own time? Affects how wide to set the follower's
   tempo window.
