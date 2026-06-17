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

    // Manual backup control: hard-set the index (e.g. operator resync pedal).
    void forceResync(int index);

    FollowerState state() const { return state_; }

    // Predicted performance time of the next cell's onset, when tempo is stable.
    std::optional<double> predictedNextOnsetSec() const;

private:
    double refTime(int index) const;
    int    scorePitch(int index) const;
    double scoreHypothesis(int j, int detMidi, double tSec, float& matchRatioOut) const;

    const Score&    score_;
    FollowerConfig  config_;
    FollowerState   state_;
    std::deque<int> pitchHistory_; // recent detected MIDI pitches (rounded), -1 if unvoiced
    double          lastIndexTime_ = -1.0;
    int             lowConfStreak_ = 0;
    int             noteCount_     = 0;
};

} // namespace vpcore
