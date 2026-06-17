#include "vpcore/CueRouter.h"

#include <algorithm>
#include <cmath>

namespace vpcore {

CueRouter::CueRouter(const Score& score, AdsrEngine& adsr, OutputSink& sink, Clock& clock,
                     double outputHz)
    : score_(score), adsr_(adsr), sink_(sink), clock_(clock), outputHz_(outputHz) {}

void CueRouter::triggerCue(const LightCue& cue, double tSec) {
    adsr_.trigger(cue.lightId, cue.velocity, tSec);
    if (!isActive_[cue.lightId]) {
        isActive_[cue.lightId] = true;
        activeChannels_.push_back(cue.lightId);
    }
    // Schedule the release at the end of the cue's (visual) duration.
    const double releaseAt = tSec + std::max(0.0, cue.durationSec);
    scheduled_.push_back({releaseAt, cue.lightId, -1});
    std::sort(scheduled_.begin() + static_cast<std::ptrdiff_t>(scheduledPos_), scheduled_.end(),
              [](const TimedAction& a, const TimedAction& b) { return a.t < b.t; });
}

void CueRouter::onNoteEvent(const NoteEvent& event) {
    const double now = clock_.nowSec();
    for (int cueIdx : score_.cuesForNote(event.index)) {
        const LightCue& cue = score_.lightCues()[static_cast<std::size_t>(cueIdx)];
        triggerCue(cue, now);
    }
}

void CueRouter::scheduleBaked(const std::vector<LightCue>& cues) {
    for (const auto& c : cues) {
        scheduled_.push_back({c.refTimeSec, c.lightId, c.velocity});       // trigger
        scheduled_.push_back({c.refTimeSec + std::max(0.0, c.durationSec), // release
                              c.lightId, -1});
        if (!isActive_[c.lightId]) {
            isActive_[c.lightId] = true;
            activeChannels_.push_back(c.lightId);
        }
    }
    std::sort(scheduled_.begin(), scheduled_.end(),
              [](const TimedAction& a, const TimedAction& b) { return a.t < b.t; });
    scheduledPos_ = 0;
}

void CueRouter::tick() {
    const double now = clock_.nowSec();

    // Fire all scheduled actions due at or before now.
    while (scheduledPos_ < scheduled_.size() && scheduled_[scheduledPos_].t <= now + 1e-9) {
        const TimedAction& a = scheduled_[scheduledPos_];
        if (a.velocity >= 0)
            adsr_.trigger(a.lightId, a.velocity, a.t);
        else
            adsr_.release(a.lightId, a.t);
        ++scheduledPos_;
    }

    // Render active channels and emit values that changed since last tick.
    sink_.beginBatch(now);
    for (int ch : activeChannels_) {
        const float v = adsr_.render(ch, now);
        auto it = lastSent_.find(ch);
        if (it == lastSent_.end() || std::abs(it->second - v) >= changeEpsilon_) {
            sink_.sendLight(ch, v);
            lastSent_[ch] = v;
        }
    }
}

} // namespace vpcore
