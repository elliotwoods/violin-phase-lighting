// Symbolic (pitch-sequence) offline alignment. Instead of matching spectral chroma of
// the recording against a synthetic reference (OfflineAligner, weak on real violin), it
// runs the Cycfi Q detector over the performance to get a sequence of (onsetTime, pitch),
// then aligns that DETECTED pitch sequence to the score's note pitches with an
// octave-invariant banded DTW. Each matched note yields a (scoreRefTime, perfOnsetTime)
// anchor, giving a monotone WarpPath (reference/score time <-> performance time). This is
// the same signal the project's `symbolicMatchRate` diagnostic uses (~0.66 vs chroma's
// ~0.33), turned into an alignment.
#pragma once

#include "vpcore/AudioFile.h"
#include "vpcore/IPitchOnsetDetector.h"
#include "vpcore/Score.h"
#include "vpcore/WarpPath.h"

#include <functional>
#include <utility>
#include <vector>

namespace vpcore {

class SymbolicAligner {
public:
    // Aligns `performance` (mono) to `score`. `pitchCfg` configures the Q detector (its
    // sampleRate is overridden with the buffer's). `onProgress` (0..1) may return false
    // to cancel -> empty WarpPath.
    static WarpPath align(const Score& score, const AudioBuffer& performance,
                          const PitchOnsetConfig& pitchCfg = {},
                          std::function<bool(double)> onProgress = {});

    // The detected (onsetTimeSec, pitchMidi) sequence over the performance (exposed for
    // tests / diagnostics). Empty if cancelled or nothing voiced.
    static std::vector<std::pair<double, int>>
    detectPitches(const AudioBuffer& performance, const PitchOnsetConfig& pitchCfg = {},
                  std::function<bool(double)> onProgress = {});
};

} // namespace vpcore
