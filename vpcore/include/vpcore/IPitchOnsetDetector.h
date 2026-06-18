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
    // values; raise onsetThresholdDb for a noisier stage.
    double onsetThresholdDb   = -45.0;
    double releaseThresholdDb = -55.0;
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

} // namespace vpcore
