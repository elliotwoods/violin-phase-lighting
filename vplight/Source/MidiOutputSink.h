// MidiOutputSink: owns the MIDI output device and turns light/lane cues into MIDI
// note on/off. Light id == MIDI note number; each violin sends on its own MIDI
// channel (so the overlapping light-id ranges never collide).
//
// Cues are reference-counted per (channel, note): overlapping cues on the same light
// keep the note held until the last one releases, so we never emit a stuck note or
// a premature note-off. The note-on velocity is the first overlapping cue's
// (level-scaled) brightness; the continuous brightness is carried by OSC.
//
// Message-thread only (driven by the GUI timer's CueRouter::tick), like OscOutputSink.
#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include <array>
#include <memory>

namespace vplight {

class MidiOutputSink {
public:
    ~MidiOutputSink() { close(); }

    // Open by device identifier (from juce::MidiOutput::getAvailableDevices()).
    bool open(const juce::String& identifier) {
        allNotesOff();
        out_ = juce::MidiOutput::openDevice(identifier);
        return out_ != nullptr;
    }
    void close() {
        if (out_)
            allNotesOff();
        out_.reset();
    }
    bool         isOpen() const { return out_ != nullptr; }
    juce::String deviceName() const { return out_ ? out_->getName() : juce::String(); }

    void sendNoteOn(int channel, int note, int velocity) {
        if (note < 0 || note > 127)
            return;
        channel  = juce::jlimit(1, 16, channel);
        int& rc  = refcount_[(std::size_t)channel][(std::size_t)note];
        const bool wasOff = (rc == 0);
        ++rc;
        if (wasOff && out_) {
            const int v = juce::jlimit(1, 127, velocity); // 0 would mean note-off
            out_->sendMessageNow(juce::MidiMessage::noteOn(channel, note, (juce::uint8)v));
        }
    }

    void sendNoteOff(int channel, int note) {
        if (note < 0 || note > 127)
            return;
        channel = juce::jlimit(1, 16, channel);
        int& rc = refcount_[(std::size_t)channel][(std::size_t)note];
        if (rc > 0 && --rc == 0 && out_)
            out_->sendMessageNow(juce::MidiMessage::noteOff(channel, note));
    }

    // Silence everything (Stop / device change): all-notes-off on every channel and
    // clear the refcounts so the next run starts clean.
    void allNotesOff() {
        if (out_)
            for (int ch = 1; ch <= 16; ++ch)
                out_->sendMessageNow(juce::MidiMessage::allNotesOff(ch));
        for (auto& chan : refcount_)
            chan.fill(0);
    }

private:
    std::unique_ptr<juce::MidiOutput>       out_;
    std::array<std::array<int, 128>, 17>    refcount_{}; // [channel 1..16][note 0..127]
};

} // namespace vplight
