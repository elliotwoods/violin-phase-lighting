// Backend-agnostic streaming pitch + onset detection. The output is the shared
// Frame/Onset value types (Types.h), so the LiveFollower and the runtime audio
// pipeline are independent of which detector produced them.
//
// Two backends exist:
//   - FeatureExtractor  : hand-rolled STFT spectral-flux onsets + MPM pitch. Still
//                         used for the chroma feature the OfflineAligner needs.
//   - QDetector         : Cycfi Q (BSL-1.0, third_party/q) time-domain pitch
//                         (bitstream autocorrelation) + signal_conditioner onset
//                         gate. Purpose-built for real-time monophonic instruments;
//                         this is the resilient live-detection path.
//
// As with FeatureExtractor, the Onset carries only time + strength; the detected
// pitch lives on the Frames, and the consumer pairs an onset with a nearby frame.
#pragma once

#include "vpcore/Types.h"

#include <memory>
#include <vector>

namespace vpcore {

struct PitchOnsetConfig {
    double sampleRate = 48000.0;
    int    hopSize    = 256;      // frame cadence for f0/confidence reporting (~5.3 ms)

    // Pitch search bounds. The corpus true-note range is MIDI [61,76] (C#4..E5,
    // ~277..659 Hz); lowestHz sits an octave below for violin/open-string headroom
    // (it also governs the analysis window length and hence latency), highestHz a
    // little above the top note's fundamental.
    double lowestHz   = 130.0;
    double highestHz  = 1320.0;

    // Onset gate (Cycfi Q signal_conditioner). Defaults match Q's own sensible
    // values; raise onsetThresholdDb for a noisier stage. releaseThresholdDb sits a
    // little higher than Q's default so the inter-stroke dip of a *detached* re-bow
    // (same pitch played repeatedly) actually closes the gate, giving a per-stroke
    // gate-edge onset; it must stay low enough not to chop a quiet sustained note.
    double onsetThresholdDb   = -45.0;
    double releaseThresholdDb = -50.0;

    // Envelope re-attack onsets. The pitch-change path below is blind to a note
    // repeated at the SAME pitch, and a detached re-bow may not dip far enough to
    // close the gate. This path watches the conditioned signal envelope: when it
    // dips to <= reattackDropRatio of the note's peak and then rises back to
    // >= reattackRiseRatio of that trough (both level-independent ratios), a new
    // attack is emitted, back-dated to the trough, subject to reattackMinIntervalSec
    // spacing. The ratios are deliberately large (~6 dB) so vibrato/legato (which
    // barely change amplitude) never trigger it. Set reattackRiseRatio <= 1 to
    // disable the path.
    float  reattackDropRatio      = 0.5f;  // trough must fall to <= this * segment peak
    float  reattackRiseRatio      = 2.0f;  // env must rise to >= this * trough to fire
    double reattackMinIntervalSec = 0.06;  // min spacing between re-attack onsets

    // Pitch-change onsets. A monophonic legato line holds the energy gate open across
    // a whole slurred phrase, so the gate edge alone yields ONE onset for many notes.
    // To segment per note, the Q detector tracks an EMA-smoothed pitch, quantises it to
    // the nearest semitone, and emits an onset when that settled semitone changes by
    // >= pitchChangeSemitones and holds for pitchHoldFrames frames (periodicity >=
    // pitchClarityMin), at least onsetRefractorySec since the last onset. The EMA +
    // quantise + hold makes it robust to violin vibrato (which would otherwise trigger
    // a false onset every cycle).
    double pitchEmaAlpha        = 0.35; // EMA weight on the newest pitch (vibrato smoothing)
    double pitchChangeSemitones = 1.0;  // min semitone step of the settled pitch
    int    pitchHoldFrames      = 3;    // consecutive frames at the new semitone
    double onsetRefractorySec   = 0.05; // min spacing between successive onsets
    float  pitchClarityMin      = 0.6f; // periodicity below this is ignored for pitch
};

class IPitchOnsetDetector {
public:
    virtual ~IPitchOnsetDetector() = default;

    // Feed a block of mono samples at config.sampleRate.
    virtual void feed(const float* mono, int numSamples) = 0;

    // Signal end of stream (lets a backend flush any buffered tail).
    virtual void finish() = 0;

    // Move out everything produced so far.
    virtual std::vector<Frame> drainFrames() = 0;
    virtual std::vector<Onset> drainOnsets() = 0;

    // Rough analysis latency the follower/scheduler should account for.
    virtual double expectedLatencySec() const = 0;
};

// Cycfi Q backed detector.
std::unique_ptr<IPitchOnsetDetector> makeQDetector(PitchOnsetConfig config = {});

// FeatureExtractor backed detector: the hand-rolled STFT spectral-flux onset +
// MPM pitch path, adapted to the IPitchOnsetDetector seam so it is selectable
// alongside the Q detector. PitchOnsetConfig fields map onto FeatureConfig
// (sampleRate, hopSize, lowest/highestHz -> pitchMin/MaxHz).
std::unique_ptr<IPitchOnsetDetector> makeFeatureDetector(PitchOnsetConfig config = {});

} // namespace vpcore
