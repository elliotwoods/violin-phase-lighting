#include "vpcore/BpmSchedule.h"

#include <cmath>

namespace vpcore {

std::vector<LightCue> scaleCuesToBpm(const std::vector<LightCue>& cues, double targetBpm,
                                     double nativeBpm) {
    const double scale = (targetBpm > 0.0) ? (nativeBpm / targetBpm) : 1.0;
    std::vector<LightCue> out;
    out.reserve(cues.size());
    for (const auto& c : cues) {
        LightCue s = c;
        s.refTimeSec  = c.refTimeSec * scale;
        s.durationSec = c.durationSec * scale;
        out.push_back(s);
    }
    return out;
}

std::vector<LightCue> tileCuesToHorizon(const std::vector<LightCue>& cues, double loopLenSec,
                                        double horizonSec) {
    if (cues.empty() || loopLenSec <= 0.0 || horizonSec <= 0.0)
        return cues;

    const int repeats = static_cast<int>(std::ceil(horizonSec / loopLenSec));
    std::vector<LightCue> out;
    out.reserve(cues.size() * static_cast<std::size_t>(repeats < 1 ? 1 : repeats));
    for (int k = 0; k < repeats; ++k) {
        const double offset = k * loopLenSec;
        if (offset >= horizonSec)
            break;
        for (const auto& c : cues) {
            const double t = c.refTimeSec + offset;
            if (t >= horizonSec)
                continue;
            LightCue s = c;
            s.refTimeSec = t;
            out.push_back(s);
        }
    }
    return out;
}

} // namespace vpcore
