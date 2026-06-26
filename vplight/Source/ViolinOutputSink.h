// ViolinOutputSink: one per violin, sitting between that violin's CueRouter and the
// shared transports. It applies the violin's live "level" and fans a single cue out
// three ways:
//   - MIDI : discrete note on/off on the violin's channel (velocity = level-scaled
//            brightness), via the shared MidiOutputSink.
//   - OSC  : continuous ADSR level at /vp/violin/<n>/light/<id> (value * level),
//            via this violin's own OscOutputSink (its address prefix is preset).
//   - preview: a snapshot of the latest per-light level for the lane strip.
// The OSC value and the preview are the SAME number, so the preview mirrors the OSC
// levels exactly (the discrete MIDI triggers ride on top of that continuous level).
//
// Message-thread only (driven by CueRouter::tick on the GUI timer).
#pragma once

#include "MidiOutputSink.h"
#include "OscOutputSink.h"

#include "vpcore/Levels.h"
#include "vpcore/OutputSink.h"

#include <atomic>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vplight {

class ViolinOutputSink : public vpcore::OutputSink {
public:
    // level may be null (treated as 1.0). osc/midi may be null (that transport is
    // simply skipped); the snapshot is always maintained for the preview.
    void configure(int violinId, int midiChannel, std::atomic<float>* level, OscOutputSink* osc,
                   MidiOutputSink* midi) {
        violinId_ = violinId;
        channel_  = midiChannel;
        level_    = level;
        osc_      = osc;
        midi_     = midi;
    }

    void sendLight(int lightId, float value) override {
        const float v   = vpcore::applyLevel(value, lvl());
        latest_[lightId] = v;
        if (osc_)
            osc_->sendLight(lightId, v);
    }

    void sendLightOn(int lightId, int velocity) override {
        if (midi_)
            midi_->sendNoteOn(channel_, lightId, vpcore::velocityFromBrightness(velocity, lvl()));
    }

    void sendLightOff(int lightId) override {
        if (midi_)
            midi_->sendNoteOff(channel_, lightId);
    }

    // Force every currently-lit light to 0 over OSC and clear the preview snapshot.
    // Used on Stop/Seek: the MIDI side is silenced by MidiOutputSink::allNotesOff(),
    // but the continuous OSC values would otherwise stick at their last level.
    void blackout() {
        for (auto& kv : latest_) {
            if (kv.second != 0.0f && osc_)
                osc_->sendLight(kv.first, 0.0f);
            kv.second = 0.0f;
        }
    }

    // Latest per-light level for the lane strip (lightId -> value), message thread.
    std::vector<std::pair<int, float>> snapshot() const { return {latest_.begin(), latest_.end()}; }

    int violinId() const { return violinId_; }
    int midiChannel() const { return channel_; }

private:
    float lvl() const { return level_ ? level_->load() : 1.0f; }

    int                            violinId_ = 0;
    int                            channel_  = 1;
    std::atomic<float>*            level_    = nullptr;
    OscOutputSink*                 osc_      = nullptr;
    MidiOutputSink*                midi_     = nullptr;
    std::unordered_map<int, float> latest_;
};

} // namespace vplight
