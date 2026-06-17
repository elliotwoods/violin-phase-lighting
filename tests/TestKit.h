// Shared, header-only test utilities: ground-truth metrics so tuning is
// measurable, not vibes (spec §8.2). Used across feature, follower, and
// end-to-end tests.
#pragma once

#include "vpcore/Types.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace vptest {

inline double median(std::vector<double> v) {
    if (v.empty())
        return 0.0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

inline double percentile(std::vector<double> v, double pct) {
    if (v.empty())
        return 0.0;
    std::sort(v.begin(), v.end());
    const std::size_t idx =
        std::min(v.size() - 1, static_cast<std::size_t>(pct * (v.size() - 1) + 0.5));
    return v[idx];
}

// Result of matching detected event times to a ground-truth set within a tolerance
// (greedy nearest, one-to-one).
struct OnsetMatch {
    int    matched = 0;
    int    groundTruth = 0;
    int    detected = 0;
    std::vector<double> timingErrors; // |detected - gt| for matched pairs

    double recall() const { return groundTruth ? double(matched) / groundTruth : 0.0; }
    double precision() const { return detected ? double(matched) / detected : 0.0; }
};

inline OnsetMatch matchOnsets(const std::vector<double>& gt, const std::vector<double>& detected,
                              double tolSec) {
    OnsetMatch m;
    m.groundTruth = static_cast<int>(gt.size());
    m.detected    = static_cast<int>(detected.size());
    std::vector<bool> used(detected.size(), false);
    for (double g : gt) {
        int best = -1;
        double bestDist = tolSec + 1.0;
        for (int d = 0; d < static_cast<int>(detected.size()); ++d) {
            if (used[static_cast<std::size_t>(d)])
                continue;
            const double dist = std::abs(detected[static_cast<std::size_t>(d)] - g);
            if (dist < bestDist) {
                bestDist = dist;
                best = d;
            }
        }
        if (best >= 0 && bestDist <= tolSec) {
            used[static_cast<std::size_t>(best)] = true;
            m.timingErrors.push_back(bestDist);
            ++m.matched;
        }
    }
    return m;
}

// Fraction of emitted NoteEvents whose index equals the expected index.
inline double indexCorrectness(const std::vector<vpcore::NoteEvent>& events,
                               const std::vector<int>& expectedIndexPerEvent) {
    if (events.empty())
        return 0.0;
    const std::size_t n = std::min(events.size(), expectedIndexPerEvent.size());
    int correct = 0;
    for (std::size_t i = 0; i < n; ++i)
        if (events[i].index == expectedIndexPerEvent[i])
            ++correct;
    return static_cast<double>(correct) / static_cast<double>(n);
}

// Number of events after a disturbance until the index is correct and stays correct
// (the recovery length, in pattern cells). Returns -1 if it never recovers.
inline int recoveryLength(const std::vector<vpcore::NoteEvent>& events,
                          const std::vector<int>& expected, std::size_t disturbanceAt) {
    const std::size_t n = std::min(events.size(), expected.size());
    for (std::size_t i = disturbanceAt; i < n; ++i) {
        bool allCorrect = true;
        for (std::size_t j = i; j < n; ++j)
            if (events[j].index != expected[j]) {
                allCorrect = false;
                break;
            }
        if (allCorrect)
            return static_cast<int>(i - disturbanceAt);
    }
    return -1;
}

} // namespace vptest
