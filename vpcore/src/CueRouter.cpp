#include "vpcore/CueRouter.h"

#include <algorithm>
#include <cmath>

namespace vpcore {

CueRouter::CueRouter(const Score& score, AdsrEngine& adsr, OutputSink& sink, Clock& clock,
                     double outputHz)
    : score_(score), adsr_(adsr), sink_(sink), clock_(clock), outputHz_(outputHz) {}

void CueRouter::triggerCue(const LightCue& cue, double tSec) {
    adsr_.trigger(cue.lightId, cue.velocity, tSec);
    // Discrete trigger for the MIDI transport (OSC stays on the continuous render
    // path below). The matching release is emitted from tick() when the scheduled
    // release action (velocity -1) fires.
    sink_.sendLightOn(cue.lightId, cue.velocity);
    if (!isActive_[cue.lightId]) {
        isActive_[cue.lightId] = true;
        activeChannels_.push_back(cue.lightId);
    }
    // Schedule the release at the end of the cue's (visual) duration.
    const double releaseAt = tSec + std::max(0.0, cue.durationSec);
    scheduled_.push_back({releaseAt, cue.lightId, -1});
    std::sort(scheduled_.begin() + static_cast<std::ptrdiff_t>(scheduledPos_), scheduled_.end(),
              [](const TimedAction& a, const TimedAction& b) {
                  if (a.t != b.t)
                      return a.t < b.t;
                  // At equal times, a trigger must precede a release so a zero-duration
                  // cue emits note-on then note-off (std::sort is not stable).
                  return (a.velocity >= 0) && (b.velocity < 0);
              });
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
              [](const TimedAction& a, const TimedAction& b) {
                  if (a.t != b.t)
                      return a.t < b.t;
                  // At equal times, a trigger must precede a release so a zero-duration
                  // cue emits note-on then note-off (std::sort is not stable).
                  return (a.velocity >= 0) && (b.velocity < 0);
              });
    scheduledPos_ = 0;
}

void CueRouter::tick() {
    const double now = clock_.nowSec();

    // Fire all scheduled actions due at or before now.
    while (scheduledPos_ < scheduled_.size() && scheduled_[scheduledPos_].t <= now + 1e-9) {
        const TimedAction& a = scheduled_[scheduledPos_];
        if (a.velocity >= 0) {
            adsr_.trigger(a.lightId, a.velocity, a.t);
            sink_.sendLightOn(a.lightId, a.velocity); // baked trigger -> MIDI note-on
        } else {
            adsr_.release(a.lightId, a.t);
            sink_.sendLightOff(a.lightId); // trigger's matching release -> MIDI note-off
        }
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
