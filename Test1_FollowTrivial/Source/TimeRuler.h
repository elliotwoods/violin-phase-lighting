// TimeRuler: a thin horizontal ruler for a timeline group. Draws adaptive tick marks
// labelled with BOTH clock time (m:ss) and bar:beat (from secondsPerBeat), plus the
// playhead, for a given TimeAxis window. It is also the group's zoom/pan controller:
// mouse wheel zooms (anchored at the cursor), drag pans, double-click seeks - emitted
// as callbacks so the owner updates the shared axis and re-pushes it to every view.
#pragma once

#include "TimeAxis.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <cmath>
#include <functional>

namespace vplight {

class TimeRuler : public juce::Component {
public:
    std::function<void(double anchorTime, double factor)> onZoom;
    std::function<void(double dtSeconds)>                 onPan;
    std::function<void(double timeSec)>                   onSeek;

    void setAxis(const TimeAxis& ax, double playheadSec) {
        axis_     = ax;
        playhead_ = playheadSec;
        repaint();
    }
    void setMusic(double secondsPerBeat, int beatsPerBar) {
        secPerBeat_ = secondsPerBeat;
        beatsPerBar_ = juce::jmax(1, beatsPerBar);
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override {
        if (onZoom)
            onZoom(axis_.timeForX((float)e.x, 0.0f, (float)getWidth()),
                   w.deltaY > 0 ? 0.85 : 1.0 / 0.85);
    }
    void mouseDown(const juce::MouseEvent& e) override { lastDragX_ = (float)e.x; }
    void mouseDrag(const juce::MouseEvent& e) override {
        const float w = (float)getWidth();
        if (onPan && w > 0.0f)
            onPan((double)((e.x - lastDragX_) / w) * juce::jmax(1e-6, axis_.viewSpanSec));
        lastDragX_ = (float)e.x;
    }
    void mouseDoubleClick(const juce::MouseEvent& e) override {
        if (onSeek)
            onSeek(juce::jmax(0.0, axis_.timeForX((float)e.x, 0.0f, (float)getWidth())));
    }

    void paint(juce::Graphics& g) override {
        auto b = getLocalBounds().toFloat();
        g.fillAll(juce::Colour::fromRGB(24, 24, 30));
        g.setColour(juce::Colours::white.withAlpha(0.15f));
        g.drawHorizontalLine(juce::roundToInt(b.getBottom() - 1), b.getX(), b.getRight());

        const float  w    = b.getWidth();
        const double t0   = axis_.viewStartSec;
        const double span = juce::jmax(1e-6, axis_.viewSpanSec);
        const double t1   = t0 + span;
        if (w <= 1.0f)
            return;

        // Adaptive tick step: aim for a labelled tick every ~90 px.
        const double targetTicks = juce::jmax(3.0, (double)w / 90.0);
        const double rawStep      = span / targetTicks;
        const double step         = niceStep(rawStep);
        const bool   sub          = step < 1.0;

        g.setFont(11.0f);
        const double first = std::ceil(t0 / step) * step;
        for (double t = first; t <= t1 + 1e-6; t += step) {
            const float x = axis_.xForTime(t, 0.0f, w);
            g.setColour(juce::Colours::white.withAlpha(0.22f));
            g.drawVerticalLine(juce::roundToInt(x), b.getY() + 2.0f, b.getBottom());

            juce::Rectangle<float> lbl(x + 2.0f, b.getY(), 86.0f, b.getHeight());
            g.setColour(juce::Colours::lightgrey);
            g.drawText(clock(t, sub), lbl.removeFromTop(b.getHeight() * 0.55f),
                       juce::Justification::topLeft, false);
            if (secPerBeat_ > 1e-6) {
                g.setColour(juce::Colours::mediumpurple.withAlpha(0.85f));
                g.drawText(barBeat(t), lbl, juce::Justification::topLeft, false);
            }
        }

        // Playhead.
        const float px = axis_.xForTime(playhead_, 0.0f, w);
        if (px >= b.getX() - 1.0f && px <= b.getRight() + 1.0f) {
            g.setColour(juce::Colours::orange);
            g.drawVerticalLine(juce::roundToInt(px), b.getY(), b.getBottom());
        }
    }

private:
    static double niceStep(double raw) {
        static const double steps[] = {0.05, 0.1, 0.2, 0.25, 0.5, 1.0,  2.0,   5.0,
                                       10.0, 15.0, 30.0, 60.0, 120.0, 300.0, 600.0};
        for (double s : steps)
            if (s >= raw)
                return s;
        return 600.0;
    }
    static juce::String clock(double t, bool sub) {
        if (t < 0)
            t = 0;
        const int    m = (int)(t / 60.0);
        const double s = t - m * 60.0;
        if (sub)
            return juce::String(m) + ":" + juce::String(s, 1).paddedLeft('0', 4);
        return juce::String(m) + ":" + juce::String((int)std::round(s)).paddedLeft('0', 2);
    }
    juce::String barBeat(double t) const {
        if (t < 0)
            t = 0;
        const int beat      = (int)std::floor(t / secPerBeat_);
        const int bar       = beat / beatsPerBar_ + 1;
        const int beatInBar = beat % beatsPerBar_ + 1;
        return juce::String(bar) + "." + juce::String(beatInBar);
    }

    TimeAxis axis_;
    double   playhead_   = 0.0;
    double   secPerBeat_ = 0.0;
    int      beatsPerBar_ = 4;
    float    lastDragX_  = 0.0f;
};

} // namespace vplight
