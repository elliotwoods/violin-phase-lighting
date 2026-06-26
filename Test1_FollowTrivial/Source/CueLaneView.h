// CueLaneView: the group-2 lighting-cue timeline. Draws each light cue as a horizontal
// bar (y = lightId - lightLo, x = refTime..refTime+duration) on the SHARED group-2 time
// window (set by the owner via setView, the same window the notes ScoreView uses), with
// an orange playhead. A cue is tinted "lit" while the playhead sits inside its span.
// Zoom/pan/seek gestures are emitted as callbacks so the owner drives the shared axis.
#pragma once

#include "vpcore/Types.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <functional>
#include <vector>

namespace vplight {

class CueLaneView : public juce::Component {
public:
    std::function<void(double timeSec)>                   onSeek;
    std::function<void(double anchorTime, double factor)> onZoom;
    std::function<void(double dtSeconds)>                 onPan;

    void setCues(const std::vector<vpcore::LightCue>* cues) {
        cues_ = cues;
        repaint();
    }
    void setLayout(int lightLo, int lightHi) {
        lo_ = lightLo;
        hi_ = juce::jmax(lightHi, lightLo + 1);
        repaint();
    }
    void setView(double startSec, double spanSec) {
        viewStart_ = startSec;
        viewSpan_  = std::max(0.25, spanSec);
        repaint();
    }
    void setPlayhead(double scoreTimeSec) {
        playhead_ = scoreTimeSec;
        repaint();
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override {
        if (onZoom)
            onZoom(timeForX((float)e.x), w.deltaY > 0 ? 0.85 : 1.0 / 0.85);
    }
    void mouseDown(const juce::MouseEvent& e) override { lastDragX_ = (float)e.x; }
    void mouseDrag(const juce::MouseEvent& e) override {
        const float w = (float)getWidth();
        if (onPan && w > 0.0f)
            onPan((double)((e.x - lastDragX_) / w) * viewSpan_);
        lastDragX_ = (float)e.x;
    }
    void mouseDoubleClick(const juce::MouseEvent& e) override {
        if (onSeek)
            onSeek(juce::jmax(0.0, timeForX((float)e.x)));
    }

    void paint(juce::Graphics& g) override {
        auto b = getLocalBounds().toFloat();
        g.fillAll(juce::Colour::fromRGB(14, 14, 18));

        const float padTop = 16.0f;
        g.setColour(juce::Colours::lightgrey);
        g.setFont(13.0f);
        g.drawText("Lighting cues", b.withHeight(padTop).reduced(8, 0),
                   juce::Justification::centredLeft, true);

        if (cues_ == nullptr || cues_->empty())
            return;

        auto         lane = b.withTrimmedTop(padTop).reduced(0, 2);
        const double t0   = viewStart_;
        const double t1   = t0 + viewSpan_;
        auto xForT = [&](double t) {
            return lane.getX() + static_cast<float>((t - t0) / viewSpan_) * lane.getWidth();
        };
        const int   span_ids = hi_ - lo_ + 1;
        const float rowH     = lane.getHeight() / static_cast<float>(span_ids);
        auto        yForId   = [&](int id) {
            const int row = juce::jlimit(0, span_ids - 1, hi_ - id); // high ids at top
            return lane.getY() + row * rowH;
        };

        for (const auto& c : *cues_) {
            if (c.refTimeSec + c.durationSec < t0 || c.refTimeSec > t1)
                continue;
            const float xa  = xForT(c.refTimeSec);
            const float xb  = juce::jmax(xa + 1.5f, xForT(c.refTimeSec + c.durationSec));
            const float yy  = yForId(c.lightId);
            const bool  lit = playhead_ >= c.refTimeSec && playhead_ < c.refTimeSec + c.durationSec;
            const float alpha = juce::jlimit(0.25f, 1.0f, c.velocity / 127.0f);
            g.setColour(lit ? juce::Colours::orange : juce::Colours::mediumpurple.withAlpha(alpha));
            g.fillRect(juce::Rectangle<float>(xa, yy + 1.0f, xb - xa, juce::jmax(2.0f, rowH - 2.0f)));
        }

        const float px = xForT(playhead_);
        g.setColour(juce::Colours::orange);
        g.drawVerticalLine(juce::roundToInt(px), lane.getY(), lane.getBottom());
    }

private:
    double timeForX(float x) const {
        const float w = static_cast<float>(getWidth());
        return viewStart_ + (w > 0.0f ? (double)(x / w) : 0.0) * viewSpan_;
    }

    const std::vector<vpcore::LightCue>* cues_      = nullptr;
    int                                  lo_        = 48;
    int                                  hi_        = 71;
    double                               viewStart_ = 0.0;
    double                               viewSpan_  = 8.5;
    double                               playhead_  = 0.0;
    float                                lastDragX_ = 0.0f;
};

} // namespace vplight
