#include "vpcore/WarpPath.h"

#include <algorithm>

namespace vpcore {
namespace {

// Linear interpolation/extrapolation of y over x given sorted (x,y) anchors,
// selecting the coordinate accessors via lambdas.
template <typename GetX, typename GetY>
double interp(const std::vector<WarpAnchor>& a, double x, GetX gx, GetY gy) {
    if (a.empty())
        return x;
    if (a.size() == 1)
        return gy(a[0]) + (x - gx(a[0]));

    // Below range: extrapolate with the first segment's slope.
    if (x <= gx(a.front())) {
        const double x0 = gx(a[0]), x1 = gx(a[1]);
        const double y0 = gy(a[0]), y1 = gy(a[1]);
        const double slope = (x1 - x0) != 0.0 ? (y1 - y0) / (x1 - x0) : 1.0;
        return y0 + (x - x0) * slope;
    }
    // Above range: extrapolate with the last segment's slope.
    if (x >= gx(a.back())) {
        const std::size_t n = a.size();
        const double x0 = gx(a[n - 2]), x1 = gx(a[n - 1]);
        const double y0 = gy(a[n - 2]), y1 = gy(a[n - 1]);
        const double slope = (x1 - x0) != 0.0 ? (y1 - y0) / (x1 - x0) : 1.0;
        return y1 + (x - x1) * slope;
    }
    // Binary search for the bracketing segment.
    std::size_t lo = 0, hi = a.size() - 1;
    while (hi - lo > 1) {
        const std::size_t mid = (lo + hi) / 2;
        if (gx(a[mid]) <= x)
            lo = mid;
        else
            hi = mid;
    }
    const double x0 = gx(a[lo]), x1 = gx(a[hi]);
    const double y0 = gy(a[lo]), y1 = gy(a[hi]);
    if (x1 == x0)
        return y0;
    const double t = (x - x0) / (x1 - x0);
    return y0 + (y1 - y0) * t;
}

} // namespace

void WarpPath::addAnchor(double refTime, double perfTime) {
    anchors_.push_back({refTime, perfTime});
}

void WarpPath::finalize() {
    std::sort(anchors_.begin(), anchors_.end(),
              [](const WarpAnchor& a, const WarpAnchor& b) { return a.refTime < b.refTime; });
    // Enforce strict monotonicity in both coordinates (DTW can produce plateaus).
    std::vector<WarpAnchor> mono;
    mono.reserve(anchors_.size());
    for (const auto& a : anchors_) {
        if (!mono.empty() && (a.refTime <= mono.back().refTime || a.perfTime <= mono.back().perfTime))
            continue;
        mono.push_back(a);
    }
    anchors_.swap(mono);
}

double WarpPath::refToPerf(double refTime) const {
    return interp(
        anchors_, refTime, [](const WarpAnchor& a) { return a.refTime; },
        [](const WarpAnchor& a) { return a.perfTime; });
}

double WarpPath::perfToRef(double perfTime) const {
    return interp(
        anchors_, perfTime, [](const WarpAnchor& a) { return a.perfTime; },
        [](const WarpAnchor& a) { return a.refTime; });
}

} // namespace vpcore
