// LiveFollower: real-time index tracking against the fixed cyclic note sequence
// (spec §5.3). It is intentionally NOT a generic score follower — it exploits the
// known pitch sequence directly. The dominant failure mode for Violin Phase is
// index drift (a missed/doubled onset silently corrupts every later cue), so the
// primary defence is sliding pitch-window validation over a small search range,
// which catches single insertions/deletions before they propagate.
//
// Pure and deterministic given the onset/pitch stream: no clock, no I/O.
#pragma once

#include "vpcore/Score.h"
#include "vpcore/Types.h"

#include <deque>
#include <optional>

namespace vpcore {

struct FollowerConfig {
    int    pitchWindowN     = 5;    // detected pitches compared against the score
    int    searchRangeK     = 3;    // +/- index positions searched around the prediction
    float  pitchTolSemitones = 0.6f;
    double tempoSmoothing   = 0.3;  // EMA factor for the tempo estimate
    float  lowConfThreshold = 0.4f; // sustained confidence below this -> re-acquire
    int    reacquireWindow  = 16;   // search radius when re-acquiring
    // An onset arriving earlier than this fraction of the expected cell time, whose
    // pitch matches nothing, is treated as spurious (insertion) and ignored.
    double spuriousEarlyFraction = 0.5;
    double timingTolSec     = 0.08; // scale for the timing-consistency score

    // Relative weights of pitch agreement vs timing consistency in hypothesis scoring.
    // Pitch dominates by default; for well-aligned material (e.g. the trivial follow
    // test) a higher timing weight stops the follower jumping forward to a matching
    // repetition of a repetitive score.
    double pitchWeight  = 2.0;
    double timingWeight = 1.0;

    // Absolute-time anchor (off by default). When the performance and reference share
    // one timeline (the trivial follow test), the onset time itself says roughly where
    // we are. With anchorWeight > 0 the follower learns the constant offset between
    // onset time and reference time and biases the search toward the index whose
    // reference time matches the current onset time, so it cannot silently slip a
    // whole cell in a highly repetitive score. anchorTolSec sets how sharply the bias
    // falls off; anchorOffsetSmoothing is the EMA rate at which the offset adapts.
    double anchorWeight          = 0.0;
    double anchorTolSec          = 0.30;
    double anchorOffsetSmoothing = 0.05;
    // The anchor maps perf time <-> ref time as perf = ref*tempoRatio + offset. The
    // ratio is the follower's own (clamped to this range so a corrupted estimate can
    // never run the predicted index off the end). [1,1] pins it to a constant offset
    // (the stable default for exact-tempo recordings); widening it lets a steady tempo
    // difference track, but the live tempoRatio estimate is noisy, so prefer the DTW
    // align path for genuinely different tempi.
    double anchorTempoMin        = 1.0;
    double anchorTempoMax        = 1.0;

    // Time-driven advance through a repeated-pitch run (see onTick). In a section
    // where the same note is re-bowed many times, a missed onset would otherwise
    // stall the follower. When the next onset is overdue and the upcoming score
    // pitches are equal, onTick steps the index on the tempo prediction so cues keep
    // flowing. Scoped to repeated runs so normal passages stay purely onset-driven.
    double timeAdvanceOverdueFraction = 0.5;  // wait this fraction of a cell past due
    double timeAdvanceGraceSec        = 0.08; // ...but at least this long
    int    maxTimeAdvances            = 8;    // cap consecutive inferred advances
    // Anchor-driven gap fill (onTick, case (b)) is held to a stricter overdue margin
    // than a repeated-pitch run: it only steps when the next note is at least this
    // fraction of a cell overdue, so a fixed-ratio anchor's normal lead on a slower
    // tempo cannot creep the index ahead of the audio - it fires only on a real miss.
    double anchorAdvanceOverdueFraction = 1.0;
};

struct FollowerState {
    int    index        = -1;
    double tempoRatio   = 1.0;   // performance seconds per reference second
    float  confidence   = 0.0f;
    double lastOnsetTime = -1.0;
};

class LiveFollower {
public:
    LiveFollower(const Score& score, FollowerConfig config = {});

    // Feed one detected onset (with its detected pitch). Returns the committed
    // NoteEvent, or nullopt if the onset was judged spurious.
    std::optional<NoteEvent> onOnset(double tSec, float f0Hz, float f0Conf);

    // Advance the clock without a detected onset. Inside a repeated-pitch run, if the
    // next onset is overdue, step the index on the tempo prediction and return the
    // inferred NoteEvent (confidence 0) so cues keep flowing; nullopt otherwise. The
    // caller supplies the current time, keeping this class clock-free.
    std::optional<NoteEvent> onTick(double nowSec);

    // Manual backup control: hard-set the index (e.g. operator resync pedal).
    void forceResync(int index);

    FollowerState state() const { return state_; }

    // Predicted performance time of the next cell's onset, when tempo is stable.
    std::optional<double> predictedNextOnsetSec() const;

private:
    double refTime(int index) const;
    double anchorRatio() const; // tempoRatio clamped to the anchor's allowed range
    int    scorePitch(int index) const;
    int    indexNearestRefTime(double refTimeSec) const;
    double scoreHypothesis(int j, int detMidi, double tSec, float& matchRatioOut) const;

    const Score&    score_;
    FollowerConfig  config_;
    FollowerState   state_;
    std::deque<int> pitchHistory_; // recent detected MIDI pitches (rounded), -1 if unvoiced
    double          lastIndexTime_ = -1.0;
    int             lowConfStreak_ = 0;
    int             noteCount_     = 0;
    int             timeAdvanceRun_ = 0;    // consecutive onTick advances since last onset
    double          anchorOffset_  = 0.0;   // EMA of (onsetTime - refTime*tempoRatio)
    bool            hasAnchor_     = false; // anchorOffset_ initialised yet?
};

} // namespace vpcore
