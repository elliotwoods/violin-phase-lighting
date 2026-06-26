// ScoreView: "where are we in the score?" Shows all four violins' note tracks as a
// piano-roll on a SCORE-TIME (reference-time) axis, with a playhead at the live
// follower's current position. In Simulate it also draws the ground-truth playhead
// and a warp/position readout, so the follower tracking (and any drift/recovery)
// against ground truth is visible. The Solo violin is badged LIVE; the rest are
// baked. Answers user asks #1 (visualize the sim/warp), #3 (score position), #5
// (single vs multi violin).
#pragma once

#include "vpcore/Types.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <cmath>
#include <functional>
#include <vector>

namespace vplight {

class ScoreView : public juce::Component {
public:
    // Notified when the follow-playhead state changes (e.g. the user pans/zooms, which
    // detaches follow) so the owning UI can keep its toggle in sync.
    std::function<void(bool)>   onFollowChanged;
    // Double-click on the score requests a seek to that score time (sim transport).
    std::function<void(double)> onSeek;

    ScoreView() {
        auto add = [this](juce::TextButton& b, std::function<void()> fn) {
            b.setColour(juce::TextButton::buttonColourId, juce::Colour::fromRGB(40, 40, 48));
            b.onClick = std::move(fn);
            addAndMakeVisible(b);
        };
        add(fitBtn_, [this] {
            if (externalView_ && onFitGesture)
                onFitGesture();
            else
                fitAll();
        });
        add(zoomInBtn_, [this] {
            if (externalView_ && onZoomGesture)
                onZoomGesture(centreTime(), 0.8);
            else
                zoomBy(0.8, centreTime());
        });
        add(zoomOutBtn_, [this] {
            if (externalView_ && onZoomGesture)
                onZoomGesture(centreTime(), 1.25);
            else
                zoomBy(1.25, centreTime());
        });
    }

    // ---- external (shared) time-axis support (used by Test1_FollowTrivial) ----
    // When the owner drives the window via setView(), this view stops managing its own
    // zoom/pan/follow: paint uses the supplied window and the gestures below are emitted
    // as callbacks instead of mutating internal state. Unused by vplight (unchanged).
    std::function<void(double anchorTime, double factor)> onZoomGesture;
    std::function<void(double dtSeconds)>                 onPanGesture;
    std::function<void()>                                 onFitGesture;

    void setView(double startSec, double spanSec) {
        externalView_ = true;
        viewStartSec_ = startSec;
        viewSpanSec_  = juce::jmax(0.25, spanSec);
        repaint();
    }

    struct Track {
        juce::String                    label;
        bool                            live = false;
        const std::vector<vpcore::Note>* notes = nullptr; // owned elsewhere (Scores)
        int pitchLo = 60;
        int pitchHi = 78;
    };

    struct State {
        double scoreTimeSec   = 0.0;  // follower position on the reference timeline (playhead)
        double gtScoreTimeSec = -1.0; // ground-truth position (sim); < 0 hides it
        int    followerIndex  = -1;
        int    gtIndex        = -1;
        double perfTimeSec    = 0.0;
        double tempoRatio     = 1.0;
        bool   simMode        = false;
        juce::String infoLine;        // mode / source summary
        juce::String eventLine;       // last perturbation note, if any
    };

    void setTracks(std::vector<Track> tracks) {
        tracks_ = std::move(tracks);
        totalDurationSec_ = 0.0;
        // Precompute each track's pitch range from its notes; track total score length.
        for (auto& t : tracks_) {
            if (!t.notes || t.notes->empty())
                continue;
            int lo = (*t.notes)[0].pitchMidi, hi = lo;
            for (const auto& n : *t.notes) {
                lo = juce::jmin(lo, n.pitchMidi);
                hi = juce::jmax(hi, n.pitchMidi);
                totalDurationSec_ = juce::jmax(totalDurationSec_, n.refTimeSec + n.durationSec);
            }
            t.pitchLo = lo - 1;
            t.pitchHi = hi + 1;
        }
        repaint();
    }

    void setState(const State& s) {
        state_ = s;
        repaint();
    }

    // ---- view (zoom/pan) control, for persistence and the Display-tab toggle ----
    void setViewSpan(double span) {
        viewSpanSec_ = juce::jlimit(0.5, maxSpan(), span);
        repaint();
    }
    double viewSpan() const { return viewSpanSec_; }

    void setFollow(bool follow) {
        if (followPlayhead_ == follow)
            return;
        followPlayhead_ = follow;
        if (onFollowChanged)
            onFollowChanged(follow);
        repaint();
    }
    bool follow() const { return followPlayhead_; }

    void resized() override {
        const int bw = 30, bh = 18, pad = 4;
        const int y  = pad; // inside the info bar's top-right (mini-map sits below it)
        int       x  = getWidth() - pad - bw;
        zoomOutBtn_.setBounds(x, y, bw, bh);
        x -= bw + pad;
        zoomInBtn_.setBounds(x, y, bw, bh);
        x -= bw + pad + 12;
        fitBtn_.setBounds(x, y, bw + 12, bh);
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override {
        const double anchor = timeForX(static_cast<float>(e.x));
        const double factor = w.deltaY > 0 ? 0.85 : 1.0 / 0.85;
        if (externalView_ && onZoomGesture)
            onZoomGesture(anchor, factor);
        else
            zoomBy(factor, anchor);
    }

    void mouseDown(const juce::MouseEvent& e) override {
        // Mini-map drag: pan by the box, resize by its edges. (vplight path only.)
        if (!externalView_ && miniBand().contains(static_cast<float>(e.x), static_cast<float>(e.y))) {
            const float ex   = static_cast<float>(e.x);
            const float vx0  = xForMiniTime(viewStartSec_);
            const float vx1  = xForMiniTime(viewStartSec_ + juce::jmax(0.1, viewSpanSec_));
            const float edge = 5.0f;
            setFollow(false);
            if (std::abs(ex - vx0) <= edge)
                miniDrag_ = MiniDrag::ResizeL;
            else if (std::abs(ex - vx1) <= edge)
                miniDrag_ = MiniDrag::ResizeR;
            else if (ex > vx0 && ex < vx1) {
                miniDrag_       = MiniDrag::Move;
                miniGrabOffset_ = timeForMiniX(ex) - viewStartSec_;
            } else {
                // Clicked outside the box: recentre the window there, then move.
                miniDrag_       = MiniDrag::Move;
                miniGrabOffset_ = 0.5 * juce::jmax(0.1, viewSpanSec_);
                viewStartSec_   = timeForMiniX(ex) - miniGrabOffset_;
                clampView();
                repaint();
            }
            return;
        }
        miniDrag_      = MiniDrag::None;
        dragStartX_    = static_cast<float>(e.x);
        dragStartView_ = viewStartSec_;
    }

    void mouseDrag(const juce::MouseEvent& e) override {
        if (miniDrag_ != MiniDrag::None) {
            const double t = timeForMiniX(static_cast<float>(e.x));
            if (miniDrag_ == MiniDrag::Move) {
                viewStartSec_ = t - miniGrabOffset_;
                clampView();
            } else if (miniDrag_ == MiniDrag::ResizeL) {
                const double t1 = viewStartSec_ + juce::jmax(0.1, viewSpanSec_);
                viewSpanSec_    = juce::jlimit(0.5, maxSpan(), t1 - t);
                viewStartSec_   = t1 - viewSpanSec_;
                clampView();
            } else { // ResizeR
                viewSpanSec_ = juce::jlimit(0.5, maxSpan(), t - viewStartSec_);
            }
            repaint();
            return;
        }
        const double span = juce::jmax(0.1, viewSpanSec_);
        const float  w    = static_cast<float>(getWidth());
        if (externalView_) {
            if (onPanGesture && w > 0.0f)
                onPanGesture((e.x - dragStartX_) / w * span); // incremental
            dragStartX_ = static_cast<float>(e.x);
            return;
        }
        setFollow(false);
        const double dt = w > 0.0f ? (e.x - dragStartX_) / w * span : 0.0;
        viewStartSec_   = dragStartView_ - dt;
        clampView();
        repaint();
    }

    void mouseUp(const juce::MouseEvent&) override { miniDrag_ = MiniDrag::None; }

    void mouseMove(const juce::MouseEvent& e) override {
        // Affordance: resize cursor near the viewport edges, drag cursor inside it.
        juce::MouseCursor cur = juce::MouseCursor::NormalCursor;
        if (!externalView_ && miniBand().contains(static_cast<float>(e.x), static_cast<float>(e.y))) {
            const float ex   = static_cast<float>(e.x);
            const float vx0  = xForMiniTime(viewStartSec_);
            const float vx1  = xForMiniTime(viewStartSec_ + juce::jmax(0.1, viewSpanSec_));
            if (std::abs(ex - vx0) <= 5.0f || std::abs(ex - vx1) <= 5.0f)
                cur = juce::MouseCursor::LeftRightResizeCursor;
            else if (ex > vx0 && ex < vx1)
                cur = juce::MouseCursor::DraggingHandCursor;
        }
        setMouseCursor(cur);
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override {
        if (onSeek)
            onSeek(juce::jmax(0.0, timeForX(static_cast<float>(e.x))));
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour::fromRGB(14, 14, 18));

        auto bounds = getLocalBounds().toFloat();
        auto infoArea = bounds.removeFromTop(kInfoH);
        drawInfo(g, infoArea);

        // Mini-map overview ruler (one shared strip governing all tracks).
        auto miniArea = bounds.removeFromTop(kMiniH);

        if (tracks_.empty()) {
            g.setColour(juce::Colours::grey);
            g.drawText("No score loaded", bounds, juce::Justification::centred);
            return;
        }

        drawMiniMap(g, miniArea);

        // Score-time window: follow the playhead (kept ~30% in from the left) or use
        // the user's panned/zoomed view.
        const double span = juce::jmax(0.1, viewSpanSec_);
        if (followPlayhead_ && !externalView_)
            viewStartSec_ = state_.scoreTimeSec - 0.3 * span;
        const double t0 = viewStartSec_;
        const double t1 = t0 + span;
        const float  x0 = bounds.getX(), wpx = bounds.getWidth();
        auto xForTime = [&](double t) { return x0 + static_cast<float>((t - t0) / span) * wpx; };

        const float rowH = bounds.getHeight() / static_cast<float>(tracks_.size());
        for (std::size_t r = 0; r < tracks_.size(); ++r) {
            const Track& tk = tracks_[r];
            const float ry = bounds.getY() + r * rowH;
            juce::Rectangle<float> row(x0, ry, wpx, rowH);
            drawTrack(g, tk, row, t0, t1, xForTime, static_cast<int>(r));
        }

        // Ground-truth playhead (sim): drawn under the follower playhead.
        if (state_.simMode && state_.gtScoreTimeSec >= 0.0) {
            const float gx = xForTime(state_.gtScoreTimeSec);
            g.setColour(juce::Colours::limegreen.withAlpha(0.7f));
            g.drawVerticalLine(juce::roundToInt(gx), bounds.getY(), bounds.getBottom());
        }
        // Follower playhead.
        const float px = xForTime(state_.scoreTimeSec);
        g.setColour(juce::Colours::orange);
        g.drawVerticalLine(juce::roundToInt(px), bounds.getY(), bounds.getBottom());
    }

private:
    void drawInfo(juce::Graphics& g, juce::Rectangle<float> area) {
        g.setColour(juce::Colour::fromRGB(24, 24, 30));
        g.fillRect(area);
        g.setColour(juce::Colours::white);
        g.setFont(14.0f);
        g.drawText(state_.infoLine, area.reduced(8, 2).removeFromTop(20),
                   juce::Justification::centredLeft, true);
        g.setColour(juce::Colours::orange.withAlpha(0.9f));
        g.setFont(12.0f);
        juce::String pos = "score t=" + juce::String(state_.scoreTimeSec, 2) + "s";
        if (state_.simMode) {
            pos += "  perf t=" + juce::String(state_.perfTimeSec, 2) +
                   "s  warp x" + juce::String(state_.tempoRatio, 3) + "  idx " +
                   juce::String(state_.followerIndex);
            if (state_.gtIndex >= 0)
                pos += " (gt " + juce::String(state_.gtIndex) + ")" +
                       (state_.followerIndex == state_.gtIndex ? juce::String(" OK")
                                                               : juce::String(" DRIFT"));
        }
        g.drawText(pos, area.reduced(8, 2).removeFromBottom(18),
                   juce::Justification::centredLeft, true);
        if (state_.eventLine.isNotEmpty()) {
            g.setColour(juce::Colours::yellow.withAlpha(0.9f));
            g.drawText(state_.eventLine, area.reduced(8, 2),
                       juce::Justification::centredRight, true);
        }
    }

    // Overview ruler: full timeline with faint note marks, a draggable viewport box,
    // and the playhead tick(s). All time->x via xForMiniTime (covers the whole range).
    void drawMiniMap(juce::Graphics& g, juce::Rectangle<float> area) {
        g.setColour(juce::Colour::fromRGB(10, 10, 14));
        g.fillRect(area);

        // Faint full-range note marks (the "map"): every note across all tracks.
        g.setColour(juce::Colours::slategrey.withAlpha(0.5f));
        const float my = area.getY() + 2.0f, mh = area.getHeight() - 4.0f;
        for (const auto& tk : tracks_) {
            if (!tk.notes)
                continue;
            for (const auto& n : *tk.notes) {
                const float xa = xForMiniTime(n.refTimeSec);
                const float xb = juce::jmax(xa + 1.0f, xForMiniTime(n.refTimeSec + n.durationSec));
                g.fillRect(juce::Rectangle<float>(xa, my, xb - xa, mh));
            }
        }

        // Viewport box: the currently-visible window.
        const float vx0 = xForMiniTime(viewStartSec_);
        const float vx1 = xForMiniTime(viewStartSec_ + juce::jmax(0.1, viewSpanSec_));
        juce::Rectangle<float> box(vx0, area.getY(), juce::jmax(2.0f, vx1 - vx0), area.getHeight());
        g.setColour(juce::Colours::white.withAlpha(0.12f));
        g.fillRect(box);
        g.setColour(juce::Colours::white.withAlpha(0.7f));
        g.drawRect(box, 1.0f);
        // Brighter edge handles to signal they are draggable.
        g.setColour(juce::Colours::orange.withAlpha(0.8f));
        g.fillRect(juce::Rectangle<float>(box.getX() - 1.0f, box.getY(), 3.0f, box.getHeight()));
        g.fillRect(juce::Rectangle<float>(box.getRight() - 2.0f, box.getY(), 3.0f, box.getHeight()));

        // Ground-truth + follower playhead ticks (match the main view's colours).
        if (state_.simMode && state_.gtScoreTimeSec >= 0.0) {
            g.setColour(juce::Colours::limegreen.withAlpha(0.7f));
            g.drawVerticalLine(juce::roundToInt(xForMiniTime(state_.gtScoreTimeSec)),
                               area.getY(), area.getBottom());
        }
        g.setColour(juce::Colours::orange);
        g.drawVerticalLine(juce::roundToInt(xForMiniTime(state_.scoreTimeSec)),
                           area.getY(), area.getBottom());
    }

    template <typename XFn>
    void drawTrack(juce::Graphics& g, const Track& tk, juce::Rectangle<float> row, double t0,
                   double t1, XFn xForTime, int rowIndex) {
        // Row background + separator.
        g.setColour(rowIndex % 2 ? juce::Colour::fromRGB(18, 18, 24)
                                 : juce::Colour::fromRGB(20, 20, 26));
        g.fillRect(row);
        g.setColour(juce::Colours::black);
        g.drawHorizontalLine(juce::roundToInt(row.getY()), row.getX(), row.getRight());

        const float padTop = 16.0f; // label strip
        juce::Rectangle<float> noteArea = row.withTrimmedTop(padTop).reduced(0, 2);
        const int   pLo = tk.pitchLo, pHi = juce::jmax(tk.pitchHi, tk.pitchLo + 1);
        auto yForPitch = [&](int pitch) {
            const float f = (pitch - pLo) / static_cast<float>(pHi - pLo);
            return noteArea.getBottom() - juce::jlimit(0.0f, 1.0f, f) * noteArea.getHeight();
        };

        if (tk.notes) {
            const juce::Colour base = tk.live ? juce::Colours::deepskyblue : juce::Colours::slategrey;
            for (int i = 0; i < static_cast<int>(tk.notes->size()); ++i) {
                const auto& n = (*tk.notes)[static_cast<std::size_t>(i)];
                if (n.refTimeSec + n.durationSec < t0 || n.refTimeSec > t1)
                    continue;
                const float xa = xForTime(n.refTimeSec);
                const float xb = juce::jmax(xa + 1.5f, xForTime(n.refTimeSec + n.durationSec));
                const float yy = yForPitch(n.pitchMidi);
                const bool isFollower = tk.live && i == state_.followerIndex;
                const bool isGt = tk.live && state_.simMode && i == state_.gtIndex;
                g.setColour(isFollower ? juce::Colours::orange : base.withAlpha(0.75f));
                g.fillRect(juce::Rectangle<float>(xa, yy - 2.0f, xb - xa, 4.0f));
                if (isGt && !isFollower) {
                    g.setColour(juce::Colours::limegreen);
                    g.drawRect(juce::Rectangle<float>(xa, yy - 3.0f, xb - xa, 6.0f), 1.0f);
                }
            }
        }

        // Label / badge.
        g.setColour(tk.live ? juce::Colours::deepskyblue : juce::Colours::lightgrey);
        g.setFont(13.0f);
        juce::String badge = tk.label + (tk.live ? "   [LIVE / following]" : "   [baked]");
        g.drawText(badge, row.withHeight(padTop).reduced(8, 0), juce::Justification::centredLeft,
                   true);
    }

    // ---- zoom/pan helpers ----
    double maxSpan() const { return juce::jmax(2.0, totalDurationSec_ + 4.0); }
    double centreTime() const { return viewStartSec_ + 0.5 * juce::jmax(0.1, viewSpanSec_); }

    double timeForX(float x) const {
        const float w = static_cast<float>(getWidth());
        return viewStartSec_ + (w > 0.0f ? (x / w) : 0.0f) * juce::jmax(0.1, viewSpanSec_);
    }

    // ---- mini-map (overview ruler) helpers ----
    // The strip sits directly below the info bar and spans the full width.
    juce::Rectangle<float> miniBand() const {
        auto b = getLocalBounds().toFloat();
        b.removeFromTop(kInfoH);
        return b.removeFromTop(kMiniH);
    }
    // Mini range always contains the viewport, even when it spills past the score
    // (pre-roll start can be negative, post-roll past the total duration).
    double miniStart() const { return juce::jmin(0.0, viewStartSec_); }
    double miniEnd() const {
        return juce::jmax(totalDurationSec_, viewStartSec_ + juce::jmax(0.1, viewSpanSec_));
    }
    float xForMiniTime(double t) const {
        auto         band = miniBand();
        const double s = miniStart(), span = juce::jmax(0.1, miniEnd() - s);
        return band.getX() + static_cast<float>((t - s) / span) * band.getWidth();
    }
    double timeForMiniX(float x) const {
        auto         band = miniBand();
        const double s = miniStart(), span = juce::jmax(0.1, miniEnd() - s);
        const float  w = band.getWidth();
        return s + (w > 0.0f ? ((x - band.getX()) / w) : 0.0) * span;
    }

    void clampView() {
        const double maxStart = juce::jmax(0.0, totalDurationSec_);
        viewStartSec_ = juce::jlimit(-2.0, maxStart, viewStartSec_);
    }

    void zoomBy(double factor, double anchorTime) {
        setFollow(false);
        const double oldSpan = juce::jmax(0.1, viewSpanSec_);
        const double frac     = (anchorTime - viewStartSec_) / oldSpan;
        viewSpanSec_          = juce::jlimit(0.5, maxSpan(), oldSpan * factor);
        viewStartSec_         = anchorTime - frac * viewSpanSec_;
        clampView();
        repaint();
    }

    void fitAll() {
        setFollow(false);
        viewStartSec_ = 0.0;
        viewSpanSec_  = juce::jmax(1.0, totalDurationSec_);
        repaint();
    }

    static constexpr float kInfoH = 44.0f;
    static constexpr float kMiniH = 26.0f; // overview ruler height (below the info bar)

    enum class MiniDrag { None, Move, ResizeL, ResizeR };
    MiniDrag miniDrag_       = MiniDrag::None;
    double   miniGrabOffset_ = 0.0; // time from viewStart to the grab point (Move)

    std::vector<Track> tracks_;
    State              state_;

    // View (zoom/pan) state.
    double viewSpanSec_      = 8.5; // ~ the old 2.5 pre + 6.0 post-roll
    double viewStartSec_     = 0.0;
    bool   followPlayhead_   = true;
    bool   externalView_     = false; // owner drives the window via setView()
    double totalDurationSec_ = 0.0;
    float  dragStartX_       = 0.0f;
    double dragStartView_    = 0.0;

    juce::TextButton fitBtn_{"Fit"}, zoomInBtn_{"+"}, zoomOutBtn_{"-"};
};

} // namespace vplight
