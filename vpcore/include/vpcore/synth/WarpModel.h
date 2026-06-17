// WarpModel: a synthetic, known-ground-truth time map from reference time to
// performance time. Composes a global tempo offset, smooth tempo drift, and
// localised "phasing" speed bumps (mimicking Reich's stepped accel/hold). It is
// the ground truth a generated performance is built from and that the
// OfflineAligner / LiveFollower must recover (spec §8.1).
#pragma once

#include "vpcore/WarpPath.h"

#include <vector>

namespace vpcore {

// A localised tempo boost over [startRef, endRef): the performance runs faster by
// `extraRatio` there, gaining a lead (phase) it then holds afterwards.
struct PhasingBump {
    double startRef   = 0.0;
    double endRef     = 0.0;
    double extraRatio = 0.0; // e.g. 0.05 = +5% speed during the bump
};

struct WarpParams {
    double globalTempo     = 1.0;  // >1 => performance faster (shorter)
    double driftAmount     = 0.0;  // fractional sinusoidal tempo drift amplitude
    double driftPeriodSec  = 30.0;
    std::vector<PhasingBump> phasing;
};

class WarpModel {
public:
    // Builds the time map by integrating the instantaneous speed over [0, refDur].
    WarpModel(WarpParams params, double refDurationSec, int integrationHz = 1000);

    double refToPerf(double refTime) const { return path_.refToPerf(refTime); }
    double perfToRef(double perfTime) const { return path_.perfToRef(perfTime); }
    double perfDurationSec() const { return perfDuration_; }
    double refDurationSec() const { return refDuration_; }

    // The ground-truth warp as a queryable, sampled path.
    const WarpPath& groundTruth() const { return path_; }

    // Instantaneous performance-speed multiplier at a reference time.
    double speedAt(double refTime) const;

private:
    WarpParams params_;
    double     refDuration_  = 0.0;
    double     perfDuration_ = 0.0;
    WarpPath   path_;
};

} // namespace vpcore
