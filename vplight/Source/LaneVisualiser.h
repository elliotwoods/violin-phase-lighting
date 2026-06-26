// Per-light intensity lanes, mirroring reference/midi-notes-preview/src/renderer.js:
// black background, one full-height grayscale bar per lane, value 0..1 -> rgb(v,v,v).
// lane = lightId - baseNote. An optional position cursor marks the live follower's
// current lane. Optional labels (lane number / note name) and gridlines mirror the
// reference visualiser's display options.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <vector>

namespace vplight {

class LaneVisualiser : public juce::Component {
public:
    void setLayout(int baseNote, int numLanes) {
        baseNote_ = baseNote;
        numLanes_ = juce::jmax(1, numLanes);
        values_.assign(static_cast<std::size_t>(numLanes_), 0.0f);
    }

    // Snapshot of per-light values keyed by lightId. Called from the message thread.
    void setValues(const std::vector<std::pair<int, float>>& lightValues) {
        std::fill(values_.begin(), values_.end(), 0.0f);
        for (const auto& [id, v] : lightValues) {
            const int lane = id - baseNote_;
            if (lane >= 0 && lane < numLanes_)
                values_[static_cast<std::size_t>(lane)] = juce::jlimit(0.0f, 1.0f, v);
        }
    }

    void setCursorLane(int lane) { cursorLane_ = lane; }
    void setShowGrid(bool g) { showGrid_ = g; }
    void setShowNumbers(bool n) { showNumbers_ = n; }
    void setShowNoteNames(bool n) { showNoteNames_ = n; }

    // MIDI note name, e.g. 48 -> "C3" (mirrors the reference visualiser).
    static juce::String noteName(int midi) {
        static const char* names[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                      "F#", "G",  "G#", "A",  "A#", "B"};
        const int pc = ((midi % 12) + 12) % 12;
        const int octave = midi / 12 - 1;
        return juce::String(names[pc]) + juce::String(octave);
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colours::black);
        const float w = static_cast<float>(getWidth()) / numLanes_;
        const float h = static_cast<float>(getHeight());

        for (int i = 0; i < numLanes_; ++i) {
            const float level = values_[static_cast<std::size_t>(i)];
            const int   v = juce::roundToInt(level * 255.0f);
            g.setColour(juce::Colour::fromRGB((juce::uint8)v, (juce::uint8)v, (juce::uint8)v));
            g.fillRect(i * w, 0.0f, w, h);
        }

        if (showGrid_) {
            g.setColour(juce::Colours::white.withAlpha(0.18f));
            for (int i = 1; i < numLanes_; ++i)
                g.drawVerticalLine(juce::roundToInt(i * w), 0.0f, h);
        }

        if (showNumbers_ || showNoteNames_) {
            const float fontSize = juce::jlimit(8.0f, 16.0f, w * 0.4f);
            g.setFont(fontSize);
            for (int i = 0; i < numLanes_; ++i) {
                const float level = values_[static_cast<std::size_t>(i)];
                juce::String text;
                if (showNumbers_)
                    text = juce::String(i + 1);
                if (showNoteNames_) {
                    if (text.isNotEmpty())
                        text += " ";
                    text += noteName(baseNote_ + i);
                }
                // Dark text on bright bars, light text on dark bars (as in renderer.js).
                g.setColour(level > 0.5f ? juce::Colours::black.withAlpha(0.8f)
                                         : juce::Colours::white.withAlpha(0.55f));
                g.drawText(text, juce::Rectangle<float>(i * w, h - fontSize - 4.0f, w, fontSize + 2.0f),
                           juce::Justification::centred, false);
            }
        }

        if (cursorLane_ >= 0 && cursorLane_ < numLanes_) {
            g.setColour(juce::Colours::orange.withAlpha(0.8f));
            g.drawRect(cursorLane_ * w, 0.0f, w, h, 2.0f);
        }
    }

private:
    int                baseNote_ = 48;
    int                numLanes_ = 24;
    std::vector<float> values_{std::vector<float>(24, 0.0f)};
    int                cursorLane_ = -1;
    bool               showGrid_      = false;
    bool               showNumbers_   = false;
    bool               showNoteNames_ = false;
};

} // namespace vplight
