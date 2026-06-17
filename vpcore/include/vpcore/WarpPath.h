// A monotone, queryable time map between a reference timeline and a performance
// timeline, defined by anchor pairs and linearly interpolated between them.
#pragma once

#include <vector>

namespace vpcore {

struct WarpAnchor {
    double refTime  = 0.0;
    double perfTime = 0.0;
};

class WarpPath {
public:
    void addAnchor(double refTime, double perfTime);

    // Sorts and enforces monotonicity (drops non-increasing anchors). Call once
    // after all anchors are added.
    void finalize();

    bool empty() const { return anchors_.empty(); }
    const std::vector<WarpAnchor>& anchors() const { return anchors_; }

    // Maps a reference time to the performance timeline (and vice versa). Outside
    // the anchored range, extrapolates using the nearest segment's slope.
    double refToPerf(double refTime) const;
    double perfToRef(double perfTime) const;

private:
    std::vector<WarpAnchor> anchors_;
};

} // namespace vpcore
