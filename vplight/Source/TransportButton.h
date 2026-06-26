// TransportButton: a small button that paints a crisp vector transport icon (play,
// pause, stop, rewind, skip) rather than relying on platform-dependent unicode media
// glyphs. Shared by the vplight shell and the Test1_FollowTrivial verification app.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace vplight {

class TransportButton : public juce::Button {
public:
    enum class Kind { Rewind, SkipBack, PlayPause, Stop, SkipFwd };

    explicit TransportButton(Kind k) : juce::Button({}), kind_(k) {
        setWantsKeyboardFocus(false); // shortcuts live on the top component, not here
    }

    // Only meaningful for the PlayPause kind: flips the glyph play <-> pause.
    void setPlaying(bool p) {
        if (playing_ != p) {
            playing_ = p;
            repaint();
        }
    }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override {
        auto b = getLocalBounds().toFloat();

        // Rounded plate that brightens on hover / press.
        auto bg = juce::Colour(0xff2a2a2a);
        if (down)
            bg = juce::Colour(0xff505050);
        else if (highlighted)
            bg = juce::Colour(0xff3c3c3c);
        g.setColour(bg);
        g.fillRoundedRectangle(b.reduced(1.0f), 4.0f);

        // Icon, centred in a square inset.
        const float inset = b.getHeight() * 0.30f;
        auto        r     = b.reduced(inset);
        const float l = r.getX(), t = r.getY(), w = r.getWidth(), h = r.getHeight();
        const float cy = r.getCentreY();

        g.setColour(isEnabled() ? juce::Colours::white : juce::Colours::grey);
        juce::Path p;

        switch (kind_) {
            case Kind::PlayPause:
                if (playing_) {
                    const float bw = w * 0.28f;
                    g.fillRect(l, t, bw, h);
                    g.fillRect(r.getRight() - bw, t, bw, h);
                } else {
                    p.startNewSubPath(l, t);
                    p.lineTo(r.getRight(), cy);
                    p.lineTo(l, r.getBottom());
                    p.closeSubPath();
                    g.fillPath(p);
                }
                break;
            case Kind::Stop:
                g.fillRect(r);
                break;
            case Kind::Rewind: {
                // Bar on the left + a left-pointing triangle (jump to start).
                const float bw = w * 0.18f;
                g.fillRect(l, t, bw, h);
                p.startNewSubPath(r.getRight(), t);
                p.lineTo(l + bw, cy);
                p.lineTo(r.getRight(), r.getBottom());
                p.closeSubPath();
                g.fillPath(p);
                break;
            }
            case Kind::SkipBack: {
                // Two stacked left-pointing triangles.
                const float midL = l + w * 0.5f;
                p.startNewSubPath(midL, t);
                p.lineTo(l, cy);
                p.lineTo(midL, r.getBottom());
                p.closeSubPath();
                p.startNewSubPath(r.getRight(), t);
                p.lineTo(midL, cy);
                p.lineTo(r.getRight(), r.getBottom());
                p.closeSubPath();
                g.fillPath(p);
                break;
            }
            case Kind::SkipFwd: {
                // Two stacked right-pointing triangles.
                const float midR = l + w * 0.5f;
                p.startNewSubPath(l, t);
                p.lineTo(midR, cy);
                p.lineTo(l, r.getBottom());
                p.closeSubPath();
                p.startNewSubPath(midR, t);
                p.lineTo(r.getRight(), cy);
                p.lineTo(midR, r.getBottom());
                p.closeSubPath();
                g.fillPath(p);
                break;
            }
        }
    }

private:
    Kind kind_;
    bool playing_ = false;
};

} // namespace vplight
