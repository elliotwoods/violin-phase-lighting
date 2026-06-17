#include "vpcore/LiveFollower.h"

#include <algorithm>
#include <cmath>

namespace vpcore {

LiveFollower::LiveFollower(const Score& score, FollowerConfig config)
    : score_(score), config_(config) {}

double LiveFollower::refTime(int index) const {
    const auto& n = score_.notes();
    if (n.empty())
        return 0.0;
    index = std::clamp(index, 0, static_cast<int>(n.size()) - 1);
    return n[static_cast<std::size_t>(index)].refTimeSec;
}

int LiveFollower::scorePitch(int index) const {
    const auto& p = score_.pitchSequence();
    if (index < 0 || index >= static_cast<int>(p.size()))
        return -1;
    return p[static_cast<std::size_t>(index)];
}

// Combined score for the hypothesis "this onset is score index j": agreement of
// the recent detected pitch window with the score around j, plus a timing-
// consistency term. matchRatioOut returns the pure pitch agreement.
double LiveFollower::scoreHypothesis(int j, int detMidi, double tSec, float& matchRatioOut) const {
    const int L = std::min(static_cast<int>(pitchHistory_.size()) + 1, config_.pitchWindowN);
    int matches = 0, total = 0;

    // l = 0 is the current onset (detMidi); l > 0 walks back through history.
    for (int l = 0; l < L; ++l) {
        const int d = (l == 0) ? detMidi
                               : pitchHistory_[pitchHistory_.size() - static_cast<std::size_t>(l)];
        const int s = scorePitch(j - l);
        if (d < 0 || s < 0)
            continue;
        ++total;
        if (std::abs(d - s) <= static_cast<int>(std::lround(config_.pitchTolSemitones)))
            ++matches;
    }
    const float matchRatio = total > 0 ? static_cast<float>(matches) / total : 0.0f;
    matchRatioOut = matchRatio;

    double timingScore = 0.0;
    if (state_.index >= 0 && lastIndexTime_ >= 0.0) {
        const double predicted =
            lastIndexTime_ + (refTime(j) - refTime(state_.index)) * state_.tempoRatio;
        const double err = std::abs(tSec - predicted);
        timingScore = std::exp(-err / std::max(1e-3, config_.timingTolSec));
    }

    // Pitch agreement dominates; timing breaks ties and guards ambiguous patterns.
    return 2.0 * matchRatio + 1.0 * timingScore;
}

std::optional<NoteEvent> LiveFollower::onOnset(double tSec, float f0Hz, float f0Conf) {
    const int M = static_cast<int>(score_.pitchSequence().size());
    if (M == 0)
        return std::nullopt;

    const int detMidi =
        (f0Hz > 0.0f && f0Conf > 0.0f) ? static_cast<int>(std::lround(69.0 + 12.0 * std::log2(f0Hz / 440.0)))
                                       : -1;

    // Search range. Normally centred on the next cell; widen when re-acquiring.
    const int base = state_.index + 1;
    const int k    = (lowConfStreak_ * 1 >= 3) ? config_.reacquireWindow : config_.searchRangeK;
    const int lo   = std::max(0, base - k - 1); // allow staying / small back-steps
    const int hi   = std::min(M - 1, base + k);

    int    bestJ = std::clamp(base, 0, M - 1);
    double bestScore = -1.0;
    float  bestMatch = 0.0f;
    for (int j = lo; j <= hi; ++j) {
        float matchRatio = 0.0f;
        const double sc = scoreHypothesis(j, detMidi, tSec, matchRatio);
        // Tie-break toward the nominal advance (smallest |j - base|).
        const double adjusted = sc - 1e-3 * std::abs(j - base);
        if (adjusted > bestScore) {
            bestScore = adjusted;
            bestJ     = j;
            bestMatch = matchRatio;
        }
    }

    // Spurious-insertion guard: an onset whose own pitch matches nothing at the
    // chosen index, arriving well before the next cell is due, is likely an
    // inserted onset. Ignore it (don't advance, don't pollute the pitch window).
    const bool newestMatches =
        detMidi >= 0 && scorePitch(bestJ) >= 0 &&
        std::abs(detMidi - scorePitch(bestJ)) <= static_cast<int>(std::lround(config_.pitchTolSemitones));
    if (!newestMatches && state_.index >= 0 && lastIndexTime_ >= 0.0) {
        const double expectedCell =
            (refTime(state_.index + 1) - refTime(state_.index)) * state_.tempoRatio;
        const double elapsed = tSec - lastIndexTime_;
        if (expectedCell > 0.0 && elapsed < config_.spuriousEarlyFraction * expectedCell)
            return std::nullopt;
    }

    // Commit to bestJ.
    const int prevIndex = state_.index;
    const double prevTime = lastIndexTime_;

    // Update tempo from the inter-onset interval vs reference spacing.
    if (prevIndex >= 0 && bestJ > prevIndex && prevTime >= 0.0) {
        const double refDt  = refTime(bestJ) - refTime(prevIndex);
        const double perfDt = tSec - prevTime;
        if (refDt > 1e-6 && perfDt > 0.0) {
            const double ratio = perfDt / refDt;
            state_.tempoRatio =
                (1.0 - config_.tempoSmoothing) * state_.tempoRatio + config_.tempoSmoothing * ratio;
        }
    }

    state_.index        = bestJ;
    state_.confidence   = bestMatch;
    state_.lastOnsetTime = tSec;
    lastIndexTime_      = tSec;

    pitchHistory_.push_back(detMidi);
    while (static_cast<int>(pitchHistory_.size()) > config_.pitchWindowN)
        pitchHistory_.pop_front();

    if (bestMatch < config_.lowConfThreshold)
        ++lowConfStreak_;
    else
        lowConfStreak_ = 0;

    ++noteCount_;
    return NoteEvent{bestJ, tSec, bestMatch};
}

void LiveFollower::forceResync(int index) {
    state_.index = std::clamp(index, -1, static_cast<int>(score_.pitchSequence().size()) - 1);
    pitchHistory_.clear();
    lowConfStreak_ = 0;
    state_.confidence = 0.0f;
    // Keep tempoRatio and lastIndexTime so prediction continues smoothly.
}

std::optional<double> LiveFollower::predictedNextOnsetSec() const {
    if (state_.index < 0 || lastIndexTime_ < 0.0)
        return std::nullopt;
    const int next = state_.index + 1;
    if (next >= static_cast<int>(score_.notes().size()))
        return std::nullopt;
    return lastIndexTime_ + (refTime(next) - refTime(state_.index)) * state_.tempoRatio;
}

} // namespace vpcore
