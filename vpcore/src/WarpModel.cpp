#include "vpcore/synth/WarpModel.h"

#include <algorithm>
#include <cmath>

namespace vpcore {
namespace {
constexpr double kPi = 3.14159265358979323846;
} // namespace

double WarpModel::speedAt(double refTime) const {
    double s = params_.globalTempo;
    if (params_.driftAmount != 0.0 && params_.driftPeriodSec > 0.0)
        s *= (1.0 + params_.driftAmount * std::sin(2.0 * kPi * refTime / params_.driftPeriodSec));
    for (const auto& b : params_.phasing)
        if (refTime >= b.startRef && refTime < b.endRef)
            s += b.extraRatio;
    return std::max(0.05, s); // keep strictly positive / monotone
}

WarpModel::WarpModel(WarpParams params, double refDurationSec, int integrationHz)
    : params_(std::move(params)), refDuration_(refDurationSec) {
    const double dt = 1.0 / std::max(1, integrationHz);
    double perf = 0.0;
    path_.addAnchor(0.0, 0.0);
    // dPerf = dRef / speed  (faster performance => less perf time per ref second).
    for (double ref = dt; ref <= refDurationSec + 1e-9; ref += dt) {
        const double speedMid = speedAt(ref - dt * 0.5);
        perf += dt / speedMid;
        path_.addAnchor(ref, perf);
    }
    perfDuration_ = perf;
    path_.finalize();
}

} // namespace vpcore
