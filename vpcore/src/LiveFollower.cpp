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

double LiveFollower::anchorRatio() const {
    return std::clamp(state_.tempoRatio, config_.anchorTempoMin, config_.anchorTempoMax);
}

int LiveFollower::scorePitch(int index) const {
    const auto& p = score_.pitchSequence();
    if (index < 0 || index >= static_cast<int>(p.size()))
        return -1;
    return p[static_cast<std::size_t>(index)];
}

// Index of the note whose reference time is closest to refTimeSec (notes are sorted
// ascending by refTimeSec). Used by the absolute-time anchor to centre the search.
int LiveFollower::indexNearestRefTime(double refTimeSec) const {
    const auto& n = score_.notes();
    if (n.empty())
        return 0;
    int lo = 0, hi = static_cast<int>(n.size()) - 1;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (n[static_cast<std::size_t>(mid)].refTimeSec < refTimeSec)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo > 0 && std::abs(n[static_cast<std::size_t>(lo - 1)].refTimeSec - refTimeSec) <=
                      std::abs(n[static_cast<std::size_t>(lo)].refTimeSec - refTimeSec))
        return lo - 1;
    return lo;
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

    // Absolute-time anchor: bias toward the index whose reference time matches the
    // onset time (given the learned offset). Off unless anchorWeight > 0.
    double anchorScore = 0.0;
    if (config_.anchorWeight > 0.0 && hasAnchor_) {
        const double predictedPerf = anchorOffset_ + refTime(j) * anchorRatio();
        const double err           = std::abs(tSec - predictedPerf);
        anchorScore                = std::exp(-err / std::max(1e-3, config_.anchorTolSec));
    }

    // Pitch agreement vs timing consistency vs absolute anchor, weighted (FollowerConfig).
    return config_.pitchWeight * matchRatio + config_.timingWeight * timingScore +
           config_.anchorWeight * anchorScore;
}

std::optional<NoteEvent> LiveFollower::onOnset(double tSec, float f0Hz, float f0Conf) {
    const int M = static_cast<int>(score_.pitchSequence().size());
    if (M == 0)
        return std::nullopt;

    const int detMidi =
        (f0Hz > 0.0f && f0Conf > 0.0f) ? static_cast<int>(std::lround(69.0 + 12.0 * std::log2(f0Hz / 440.0)))
                                       : -1;

    // Search range. Normally centred on the next cell; widen when re-acquiring. With
    // the absolute-time anchor on, centre instead on the index whose reference time
    // matches the onset time, so the follower stays locked to audio time and recovers
    // from slips automatically rather than drifting through a repetitive score.
    int base = state_.index + 1;
    if (config_.anchorWeight > 0.0 && hasAnchor_) {
        // Anchor: perf = ref*ratio + offset, so ref = (perf - offset)/ratio. The ratio
        // is clamped so a bad estimate can never push the predicted index off the end.
        const double ratio = anchorRatio();
        base               = indexNearestRefTime((tSec - anchorOffset_) / ratio);
    }
    const int k = (lowConfStreak_ * 1 >= 3) ? config_.reacquireWindow : config_.searchRangeK;
    int       lo   = std::max(0, base - k - 1); // allow staying / small back-steps
    const int hi   = std::min(M - 1, base + k);

    // Inside a repeated-pitch run every candidate has the same pitch, so the pitch
    // window can't tell positions apart and a noisy onset could slip the index
    // backwards. Forbid back-jumps below the current index while in a run.
    const bool inRun = state_.index >= 0 && state_.index + 1 < M && scorePitch(state_.index) >= 0 &&
                       scorePitch(state_.index + 1) == scorePitch(state_.index);
    if (inRun)
        lo = std::max(lo, state_.index);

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

    // Learn / adapt the absolute-time offset (onset time vs reference time).
    if (config_.anchorWeight > 0.0) {
        const double obs = tSec - refTime(bestJ) * anchorRatio();
        if (!hasAnchor_) {
            anchorOffset_ = obs;
            hasAnchor_    = true;
        } else {
            anchorOffset_ = (1.0 - config_.anchorOffsetSmoothing) * anchorOffset_ +
                            config_.anchorOffsetSmoothing * obs;
        }
    }

    if (bestMatch < config_.lowConfThreshold)
        ++lowConfStreak_;
    else
        lowConfStreak_ = 0;

    timeAdvanceRun_ = 0; // a real onset re-anchors the time-driven fallback
    ++noteCount_;
    return NoteEvent{bestJ, tSec, bestMatch};
}

std::optional<NoteEvent> LiveFollower::onTick(double nowSec) {
    // Only meaningful once we are tracking and have a tempo/time reference.
    if (state_.index < 0 || lastIndexTime_ < 0.0)
        return std::nullopt;
    const int M    = static_cast<int>(score_.pitchSequence().size());
    const int next = state_.index + 1;
    if (next >= M)
        return std::nullopt;
    if (timeAdvanceRun_ >= config_.maxTimeAdvances)
        return std::nullopt;

    const auto predicted = predictedNextOnsetSec();
    if (!predicted)
        return std::nullopt;

    // Decide whether it is safe to step the index without a detected onset:
    //  (a) Repeated-pitch run: onset detection is weakest here (a missed re-bow at the
    //      same pitch would otherwise stall the follower), and the pitch is unchanged
    //      so stepping cannot land on the wrong pitch.
    //  (b) Absolute-time anchor locked: when the performance shares the reference
    //      timeline (the aligned case), the learned offset says exactly which index the
    //      audio is on. If that index has moved past us while onsets were missed, fill
    //      the gap so every note's cue still fires.
    // With neither condition met we stay purely onset-driven.
    const bool inRun =
        scorePitch(state_.index) >= 0 && scorePitch(next) == scorePitch(state_.index);
    bool anchorWantsAdvance = false;
    if (config_.anchorWeight > 0.0 && hasAnchor_) {
        const int predIdx = indexNearestRefTime((nowSec - anchorOffset_) / anchorRatio());
        anchorWantsAdvance = predIdx > state_.index;
    }
    if (!inRun && !anchorWantsAdvance)
        return std::nullopt;

    // Wait until the next onset is overdue by a margin before stepping on faith. A
    // repeated-pitch run only needs the small default margin; an anchor-driven gap
    // fill demands a full extra cell overdue, so it fires only on a genuinely missed
    // note (not the normal lead a fixed-ratio anchor shows on a slower-than-reference
    // tempo, which would otherwise let the index creep ahead of the audio).
    const double cell        = (refTime(next) - refTime(state_.index)) * state_.tempoRatio;
    const double overdueFrac = inRun ? config_.timeAdvanceOverdueFraction
                                     : std::max(config_.timeAdvanceOverdueFraction,
                                                config_.anchorAdvanceOverdueFraction);
    const double grace =
        std::max(config_.timeAdvanceGraceSec, overdueFrac * std::max(0.0, cell));
    if (nowSec < *predicted + grace)
        return std::nullopt;

    // Step exactly one cell, keeping the clock phase-aligned to the tempo grid.
    state_.index      = next;
    lastIndexTime_    = *predicted;
    state_.confidence = 0.0f; // mark this as inferred, not detected
    ++timeAdvanceRun_;
    ++noteCount_;

    // No detected pitch; push the score's own pitch so the window stays consistent.
    pitchHistory_.push_back(scorePitch(next));
    while (static_cast<int>(pitchHistory_.size()) > config_.pitchWindowN)
        pitchHistory_.pop_front();

    return NoteEvent{next, *predicted, 0.0f};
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
