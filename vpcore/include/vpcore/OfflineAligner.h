// Offline alignment of an isolated mono performance to its reference recording
// via DTW on chroma + onset-envelope features (spec §5.2). Produces a WarpPath;
// bakeCues re-times a violin's lighting cues onto the new performance timeline.
#pragma once

#include "vpcore/AudioFile.h"
#include "vpcore/Types.h"
#include "vpcore/WarpPath.h"

#include <array>
#include <functional>
#include <vector>

namespace vpcore {

struct AlignConfig {
    double sampleRate = 48000.0;
    int    fftSize    = 2048;
    int    hopSize    = 512;     // coarser than onset detection — alignment needs less time-res
    // Sakoe-Chiba band radius, in seconds, around the diagonal. Bounds cost and
    // forbids implausible jumps. Set <= 0 to disable banding (full DTW).
    double bandRadiusSec = 3.0;
    double onsetWeight   = 1.0;  // weight of the onset-envelope term vs chroma
};

// One alignment feature frame: 12-bin chroma (L2-normalised) + onset envelope.
struct ChromaOnsetFrame {
    double                 tSec = 0.0;
    std::array<float, 12>  chroma{};
    float                  onset = 0.0f;
};

class OfflineAligner {
public:
    // Aligns performance to reference, returning a WarpPath mapping reference time
    // -> performance time. `onProgress` (optional) is called with a 0..1 fraction during
    // the DTW pass; returning false aborts and yields an empty WarpPath (cancellation).
    static WarpPath align(const AudioBuffer& reference, const AudioBuffer& performance,
                          const AlignConfig& config = {},
                          std::function<bool(double)> onProgress = {});

    // Exposed for tests/tuning: compute the per-frame alignment features.
    static std::vector<ChromaOnsetFrame> computeFeatures(const AudioBuffer& audio,
                                                         const AlignConfig& config);
};

// Re-times reference cues onto the performance timeline: each cue's refTimeSec is
// mapped through warp.refToPerf. Order and other fields are preserved.
std::vector<LightCue> bakeCues(const std::vector<LightCue>& refCues, const WarpPath& warp);

} // namespace vpcore
