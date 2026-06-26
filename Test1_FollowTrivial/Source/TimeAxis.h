// TimeAxis: the single source of truth for a timeline view's window (start + span on a
// time axis, in seconds) plus the zoom/pan/follow math. One instance per timeline group
// (group 1 = audio/performance time; group 2 = score time, shared by notes + cues), so
// the views in a group render against the same window. Pure value type — no JUCE.
#pragma once

#include <algorithm>

namespace vplight {

struct TimeAxis {
    double viewStartSec = 0.0;
    double viewSpanSec  = 8.5;
    double totalDurSec  = 0.0;
    bool   follow       = true; // keep the playhead anchored while playing

    double maxSpan() const { return std::max(2.0, totalDurSec + 4.0); }

    void clamp() {
        viewSpanSec            = std::clamp(viewSpanSec, 0.25, maxSpan());
        const double maxStart  = std::max(0.0, totalDurSec);
        viewStartSec           = std::clamp(viewStartSec, -2.0, maxStart);
    }

    // Pixel <-> time mapping for a view of width `w` starting at pixel `x0`.
    float xForTime(double t, float x0, float w) const {
        const double span = std::max(1e-6, viewSpanSec);
        return x0 + static_cast<float>((t - viewStartSec) / span) * w;
    }
    double timeForX(float x, float x0, float w) const {
        const double span = std::max(1e-6, viewSpanSec);
        return viewStartSec + (w > 0.0f ? static_cast<double>((x - x0) / w) : 0.0) * span;
    }

    // Zoom keeping `anchorTime` fixed under the cursor; detaches follow.
    void zoomBy(double factor, double anchorTime) {
        follow                = false;
        const double oldSpan  = std::max(1e-6, viewSpanSec);
        const double frac     = (anchorTime - viewStartSec) / oldSpan;
        viewSpanSec           = std::clamp(oldSpan * factor, 0.25, maxSpan());
        viewStartSec          = anchorTime - frac * viewSpanSec;
        clamp();
    }

    // Incremental pan by `dtSeconds` (drag delta in time); detaches follow.
    void panSeconds(double dtSeconds) {
        follow        = false;
        viewStartSec -= dtSeconds;
        clamp();
    }

    void fitAll() {
        follow       = false;
        viewStartSec = 0.0;
        viewSpanSec  = std::max(1.0, totalDurSec);
        clamp();
    }

    // While following, keep the playhead `anchorFrac` of the way in from the left.
    void applyFollow(double playheadSec, double anchorFrac = 0.3) {
        if (follow) {
            viewStartSec = playheadSec - anchorFrac * std::max(1e-6, viewSpanSec);
            clamp();
        }
    }
};

} // namespace vplight
