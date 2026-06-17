// CueRouter: turns follower NoteEvents (live) and scheduled baked cues
// (pre-recorded) into AdsrEngine triggers, then streams the rendered per-light
// intensities to an OutputSink at the output rate (spec §5.5).
//
// The host calls tick() repeatedly (>= 60 Hz). tick() reads the clock, fires any
// due baked cues and releases, renders active channels, and emits values that have
// changed (bounding the output stream while staying continuous).
#pragma once

#include "vpcore/AdsrEngine.h"
#include "vpcore/Clock.h"
#include "vpcore/OutputSink.h"
#include "vpcore/Score.h"
#include "vpcore/Types.h"

#include <map>
#include <vector>

namespace vpcore {

class CueRouter {
public:
    CueRouter(const Score& score, AdsrEngine& adsr, OutputSink& sink, Clock& clock,
              double outputHz = 60.0);

    // Live path: a follower committed to an index -> trigger that note's cues now.
    void onNoteEvent(const NoteEvent& event);

    // Pre-recorded path: schedule a baked cue list (performance-timeline times).
    void scheduleBaked(const std::vector<LightCue>& cues);

    // Advance to the current clock time: fire due scheduled events, render, emit.
    void tick();

    double outputHz() const { return outputHz_; }

private:
    void triggerCue(const LightCue& cue, double tSec);

    struct TimedAction {
        double t;
        int    lightId;
        int    velocity; // >0 trigger, -1 release
    };

    const Score& score_;
    AdsrEngine&  adsr_;
    OutputSink&  sink_;
    Clock&       clock_;
    double       outputHz_;
    double       changeEpsilon_ = 1.0f / 512.0f;

    std::vector<TimedAction> scheduled_;     // sorted by time; baked triggers/releases
    std::size_t              scheduledPos_ = 0;
    std::map<int, float>     lastSent_;       // last value emitted per light
    std::vector<int>         activeChannels_; // channels ever triggered
    std::map<int, bool>      isActive_;
};

} // namespace vpcore
