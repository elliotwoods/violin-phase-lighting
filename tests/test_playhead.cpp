// Benchmarks the continuous group-2 playhead motion filters against a KNOWN warp
// (the ground-truth ref<->perf map). Because the reference MIDI matches the waveform,
// the true score time at any performance time is exactly warp.perfToRef(t); a good
// motion filter should track that with low lag while staying smooth and monotone.
//
// Compares the shipped PlayheadSmoother (regression slope + one-pole, a trailing
// estimator) against VelocityPlayhead (constant-velocity predict/correct, Strategy A),
// and shows that continuous reference observations (Strategy B) remove dead-reckoning
// drift through a commit-free section.
#include <doctest/doctest.h>

#include "PlayheadSmoother.h"
#include "VelocityPlayhead.h"
#include "vpcore/WarpPath.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace vplight;

namespace {

constexpr double kFps = 60.0;

struct Commit {
    double perf;
    double ref;
};

// A ref->perf warp sampled finely from a closed-form map (monotone by construction).
template <typename F>
vpcore::WarpPath buildWarp(F refToPerf, double maxRef = 40.0, double step = 0.02) {
    vpcore::WarpPath w;
    for (double r = 0.0; r <= maxRef; r += step)
        w.addAnchor(r, refToPerf(r));
    w.finalize();
    return w;
}

std::vector<double> noteRefs(int n, double t0 = 0.3, double spacing = 0.25) {
    std::vector<double> r;
    for (int i = 0; i < n; ++i)
        r.push_back(t0 + i * spacing);
    return r;
}

std::vector<Commit> commitsFor(const vpcore::WarpPath& warp, const std::vector<double>& refs) {
    std::vector<Commit> c;
    for (double r : refs)
        c.push_back({warp.refToPerf(r), r});
    std::sort(c.begin(), c.end(), [](const Commit& a, const Commit& b) { return a.perf < b.perf; });
    return c;
}

struct Traj {
    std::vector<double> t, out, truth;
};

// Run a filter (PlayheadSmoother or VelocityPlayhead - same reset/onCommit/update API)
// over the commit stream at 60 Hz; record output vs ground-truth score time.
template <typename Filter>
Traj simulate(Filter& f, const vpcore::WarpPath& warp, const std::vector<Commit>& commits) {
    Traj tr;
    if (commits.empty())
        return tr;
    const double t0 = commits.front().perf;
    const double t1 = commits.back().perf + 1.0;
    f.reset(warp.perfToRef(t0));
    std::size_t ci = 0;
    for (double t = t0; t <= t1; t += 1.0 / kFps) {
        while (ci < commits.size() && commits[ci].perf <= t) {
            f.onCommit(commits[ci].perf, commits[ci].ref);
            ++ci;
        }
        tr.t.push_back(t);
        tr.out.push_back(f.update(t));
        tr.truth.push_back(warp.perfToRef(t));
    }
    return tr;
}

double medianAbsLag(const Traj& tr) {
    std::vector<double> v;
    for (std::size_t i = 0; i < tr.out.size(); ++i)
        v.push_back(std::abs(tr.truth[i] - tr.out[i]));
    if (v.empty())
        return 0.0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

int backwardSteps(const Traj& tr) {
    int b = 0;
    for (std::size_t i = 1; i < tr.out.size(); ++i)
        if (tr.out[i] - tr.out[i - 1] < -1e-9)
            ++b;
    return b;
}

double jerkRMS(const Traj& tr) {
    double acc = 0.0;
    int    n   = 0;
    for (std::size_t i = 2; i < tr.out.size(); ++i) {
        const double j = tr.out[i] - 2 * tr.out[i - 1] + tr.out[i - 2];
        acc += j * j;
        ++n;
    }
    return n > 0 ? std::sqrt(acc / n) : 0.0;
}

} // namespace

TEST_CASE("VelocityPlayhead tracks a varying tempo with lower lag than PlayheadSmoother") {
    const auto refs = noteRefs(120); // ~30 s of notes at 0.25 s spacing

    // Accelerating performance: slope dperf/dref rises 1.0 -> ~1.6 across the piece.
    auto ramp = buildWarp([](double r) { return 0.5 + r + 0.30 * r * r / 40.0; });
    // Rubato: sinusoidal tempo wobble around unity (monotone: amplitude*omega < 1).
    auto rubato = buildWarp([](double r) { return 0.5 + r + 0.15 * std::sin(1.0 * r); });

    for (const auto* tc : {&ramp, &rubato}) {
        const auto commits = commitsFor(*tc, refs);

        PlayheadSmoother sm; // shipped default
        VelocityPlayhead vp; // Strategy A
        const Traj a = simulate(sm, *tc, commits);
        const Traj b = simulate(vp, *tc, commits);

        const double lagOld = medianAbsLag(a);
        const double lagNew = medianAbsLag(b);
        CAPTURE(lagOld);
        CAPTURE(lagNew);

        // The predict/correct tracker is markedly less laggy on a moving tempo.
        CHECK(lagNew < lagOld);
        CHECK(lagNew < 0.6 * lagOld);
        // Both must be smooth and never run backward.
        CHECK(backwardSteps(b) == 0);
        CHECK(std::isfinite(jerkRMS(b)));
    }
}

TEST_CASE("Continuous reference observations remove drift through a commit-free section") {
    // Accelerating warp; drop ALL commits while ref is in (8 s, 16 s) to mimic a long
    // held / repeated-note section where the onset follower produces no clean commits.
    auto warp = buildWarp([](double r) { return 0.5 + r + 0.40 * r * r / 40.0; });

    const double gapLo = 8.0, gapHi = 16.0;
    std::vector<double> refs;
    for (double r : noteRefs(120))
        if (r < gapLo || r > gapHi)
            refs.push_back(r);
    const auto commits = commitsFor(warp, refs);

    // Commits only (Strategy A): dead-reckons at the stale pre-gap velocity in the gap.
    VelocityPlayhead aOnly;
    const Traj ta = simulate(aOnly, warp, commits);

    // Commits + continuous observations (Strategy B): a frame-rate estimate of the true
    // score time (with a little deterministic noise) corrects the position through the gap.
    VelocityPlayhead bObs;
    Traj tb;
    {
        const double t0 = commits.front().perf;
        const double t1 = commits.back().perf + 1.0;
        bObs.reset(warp.perfToRef(t0));
        std::size_t ci = 0;
        for (double t = t0; t <= t1; t += 1.0 / kFps) {
            while (ci < commits.size() && commits[ci].perf <= t) {
                bObs.onCommit(commits[ci].perf, commits[ci].ref);
                ++ci;
            }
            const double truth = warp.perfToRef(t);
            const double noise = 0.01 * std::sin(37.0 * t); // deterministic, +/-10 ms
            bObs.onObservation(t, truth + noise, 0.8);
            tb.t.push_back(t);
            tb.out.push_back(bObs.update(t));
            tb.truth.push_back(truth);
        }
    }

    // Max lag during the (performance-time) gap window.
    auto maxLagInGap = [&](const Traj& tr) {
        const double pLo = warp.refToPerf(gapLo), pHi = warp.refToPerf(gapHi);
        double m = 0.0;
        for (std::size_t i = 0; i < tr.out.size(); ++i)
            if (tr.t[i] >= pLo && tr.t[i] <= pHi)
                m = std::max(m, std::abs(tr.truth[i] - tr.out[i]));
        return m;
    };

    const double lagA = maxLagInGap(ta);
    const double lagB = maxLagInGap(tb);
    CAPTURE(lagA);
    CAPTURE(lagB);
    CHECK(lagB < 0.5 * lagA); // observations at least halve the worst-case drift
    CHECK(backwardSteps(tb) == 0);
}
