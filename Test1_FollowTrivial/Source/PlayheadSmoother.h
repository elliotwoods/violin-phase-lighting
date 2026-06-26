// PlayheadSmoother: turns the follower's discrete note commits into a smooth, monotone
// score-time for the group-2 playhead. The old approach (re-anchor to the committed
// note + last-2-note rate + clamp) jumped at every commit; this instead fits a line to
// the last N commits (perfTime -> refTime) for a stable local tempo, then chases that
// target with a non-decreasing one-pole so commit-time updates never show as a jump.
//
// Shared by the app (MainComponent) and the headless smoothness self-test so the
// measured behaviour is exactly what ships.
#pragma once

#include <algorithm>
#include <cmath>
#include <deque>

namespace vplight {

struct PlayheadSmootherConfig {
    // Defaults chosen by the self-test smoothness sweep (Stage 7): N=6 / alpha=0.12 gave
    // the lowest jerk and max-step AND the lowest lag on both recordings.
    int    windowN  = 6;     // commits in the regression window
    double alpha    = 0.12;  // one-pole gain per update() (~60 Hz -> ~130 ms time constant)
    double slopeMin = 0.25;  // tempo clamp (reference seconds per performance second)
    double slopeMax = 4.0;
};

class PlayheadSmoother {
public:
    explicit PlayheadSmoother(PlayheadSmootherConfig cfg = {}) : cfg_(cfg) {}
    void setConfig(const PlayheadSmootherConfig& c) { cfg_ = c; }

    // Start fresh, displaying scoreT0 (e.g. the sought position).
    void reset(double scoreT0 = 0.0) {
        commits_.clear();
        disp_ = scoreT0;
        init_ = false;
    }

    // Record a follower commit: a note with reference time `refTime` recognised at
    // performance time `perfTime`. Ignores non-advancing perf times.
    void onCommit(double perfTime, double refTime) {
        if (!commits_.empty() && perfTime <= commits_.back().t)
            return;
        commits_.push_back({perfTime, refTime});
        while (static_cast<int>(commits_.size()) > std::max(2, cfg_.windowN))
            commits_.pop_front();
    }

    // Smoothed, non-decreasing score time for the current performance time. Call once
    // per frame.
    double update(double perfTime) {
        const double target = targetAt(perfTime);
        if (!init_) {
            disp_ = target;
            init_ = true;
            return disp_;
        }
        double next = disp_ + (target - disp_) * cfg_.alpha;
        if (next < disp_) // monotone: a playhead never runs backward
            next = disp_;
        disp_ = next;
        return disp_;
    }

    // The (unsmoothed) regression estimate of score time at performance time t.
    double targetAt(double t) const {
        if (commits_.empty())
            return disp_;
        if (commits_.size() == 1)
            return commits_.back().r;

        const double n = static_cast<double>(commits_.size());
        double tMean = 0.0, rMean = 0.0;
        for (const auto& c : commits_) {
            tMean += c.t;
            rMean += c.r;
        }
        tMean /= n;
        rMean /= n;
        double stt = 0.0, str = 0.0;
        for (const auto& c : commits_) {
            const double dt = c.t - tMean;
            stt += dt * dt;
            str += dt * (c.r - rMean);
        }
        double slope = stt > 1e-9 ? str / stt : 1.0;
        slope        = std::clamp(slope, cfg_.slopeMin, cfg_.slopeMax);
        return rMean + slope * (t - tMean); // line through the window centroid
    }

private:
    struct Commit {
        double t; // performance (recording) time
        double r; // score reference time
    };
    PlayheadSmootherConfig cfg_;
    std::deque<Commit>     commits_;
    double                 disp_ = 0.0;
    bool                   init_ = false;
};

} // namespace vplight
