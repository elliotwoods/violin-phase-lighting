// WaveformView: the group-1 (audio) timeline. Draws a min/max peak envelope of the
// loaded mono buffer over the current view window [viewStart, viewStart+span] with an
// orange playhead at the audio position. Zoomable/pannable: wheel/drag/double-click are
// emitted as gestures so the owner updates the (group-1) TimeAxis and pushes it back via
// setView(). A coarse min/max envelope is precomputed once in setBuffer.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <functional>
#include <vector>

namespace vplight {

class WaveformView : public juce::Component {
public:
    std::function<void(double timeSec)>                   onSeek;
    std::function<void(double anchorTime, double factor)> onZoom;
    std::function<void(double dtSeconds)>                 onPan;

    void setBuffer(const std::vector<float>& mono, double sampleRate) {
        sampleRate_  = sampleRate;
        durationSec_ = sampleRate > 0.0 ? static_cast<double>(mono.size()) / sampleRate : 0.0;
        viewStart_   = 0.0;
        viewSpan_    = std::max(0.25, durationSec_);
        buckets_.clear();
        if (sampleRate > 0.0 && !mono.empty()) {
            buckets_.reserve(mono.size() / kBucketSamples + 1);
            for (std::size_t i = 0; i < mono.size(); i += kBucketSamples) {
                const std::size_t end = std::min(mono.size(), i + kBucketSamples);
                float             mn = mono[i], mx = mono[i];
                for (std::size_t j = i + 1; j < end; ++j) {
                    mn = std::min(mn, mono[j]);
                    mx = std::max(mx, mono[j]);
                }
                buckets_.push_back({mn, mx});
            }
        }
        repaint();
    }

    void setView(double startSec, double spanSec) {
        viewStart_ = startSec;
        viewSpan_  = std::max(0.25, spanSec);
        repaint();
    }
    void setPlayhead(double sec) {
        playheadSec_ = sec;
        repaint();
    }
    // Faint vertical markers at the given performance times (e.g. the DTW-warped score
    // note grid laid onto the recording). Empty clears them.
    void setMarkers(const std::vector<double>& perfTimes) {
        markers_ = perfTimes;
        repaint();
    }
    double durationSec() const { return durationSec_; }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override {
        if (onZoom)
            onZoom(timeForX((float)e.x), w.deltaY > 0 ? 0.85 : 1.0 / 0.85);
    }
    void mouseDown(const juce::MouseEvent& e) override {
        lastDragX_  = (float)e.x;
        wasDragged_ = false;
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        wasDragged_   = true;
        const float w = (float)getWidth();
        if (onPan && w > 0.0f)
            onPan((double)((e.x - lastDragX_) / w) * viewSpan_);
        lastDragX_ = (float)e.x;
    }
    void mouseUp(const juce::MouseEvent& e) override {
        // A click (no drag) skips playback to that point in the composition.
        if (!wasDragged_ && onSeek && durationSec_ > 0.0)
            onSeek(juce::jlimit(0.0, durationSec_, timeForX((float)e.x)));
    }
    void mouseDoubleClick(const juce::MouseEvent& e) override {
        if (onSeek && durationSec_ > 0.0)
            onSeek(juce::jlimit(0.0, durationSec_, timeForX((float)e.x)));
    }

    void paint(juce::Graphics& g) override {
        auto b = getLocalBounds().toFloat();
        g.fillAll(juce::Colour::fromRGB(16, 18, 22));
        if (buckets_.empty() || durationSec_ <= 0.0 || sampleRate_ <= 0.0) {
            g.setColour(juce::Colours::grey);
            g.drawText("No audio loaded", b, juce::Justification::centred);
            return;
        }

        const float midY = b.getCentreY();
        const float halfH = b.getHeight() * 0.5f - 2.0f;
        g.setColour(juce::Colours::white.withAlpha(0.12f));
        g.drawHorizontalLine(juce::roundToInt(midY), b.getX(), b.getRight());

        g.setColour(juce::Colours::deepskyblue.withAlpha(0.85f));
        const int    wpx       = juce::jmax(1, getWidth());
        const double bucketSec = static_cast<double>(kBucketSamples) / sampleRate_;
        const int    maxB      = static_cast<int>(buckets_.size()) - 1;
        for (int x = 0; x < wpx; ++x) {
            const double tA = timeForX((float)x);
            const double tB = timeForX((float)(x + 1));
            if (tB < 0.0 || tA > durationSec_)
                continue;
            int bA = (int)std::floor(std::max(0.0, tA) / bucketSec);
            int bB = (int)std::floor(std::min(durationSec_, tB) / bucketSec);
            bA     = std::clamp(bA, 0, maxB);
            bB     = std::clamp(std::max(bB, bA), 0, maxB);
            float mn = buckets_[(size_t)bA].mn, mx = buckets_[(size_t)bA].mx;
            for (int k = bA + 1; k <= bB; ++k) {
                mn = std::min(mn, buckets_[(size_t)k].mn);
                mx = std::max(mx, buckets_[(size_t)k].mx);
            }
            const float y0 = midY - juce::jlimit(-1.0f, 1.0f, mx) * halfH;
            const float y1 = midY - juce::jlimit(-1.0f, 1.0f, mn) * halfH;
            g.drawVerticalLine(x, std::min(y0, y1), std::max(y0, y1) + 1.0f);
        }

        // Warp markers (e.g. DTW-aligned score note grid) - faint green ticks.
        if (!markers_.empty()) {
            g.setColour(juce::Colours::limegreen.withAlpha(0.35f));
            const double t0 = viewStart_, t1 = viewStart_ + viewSpan_;
            for (double t : markers_) {
                if (t < t0 || t > t1)
                    continue;
                g.drawVerticalLine(juce::roundToInt(xForTime(t)), b.getY(), b.getBottom());
            }
        }

        const float px = xForTime(playheadSec_);
        g.setColour(juce::Colours::orange);
        g.drawVerticalLine(juce::roundToInt(px), b.getY(), b.getBottom());
    }

private:
    struct Peak {
        float mn;
        float mx;
    };
    static constexpr std::size_t kBucketSamples = 512;

    double timeForX(float x) const {
        const float w = static_cast<float>(getWidth());
        return viewStart_ + (w > 0.0f ? (double)(x / w) : 0.0) * viewSpan_;
    }
    float xForTime(double t) const {
        return static_cast<float>((t - viewStart_) / std::max(1e-6, viewSpan_)) *
               static_cast<float>(getWidth());
    }

    std::vector<Peak> buckets_;
    double            sampleRate_  = 0.0;
    double            durationSec_ = 0.0;
    double            viewStart_   = 0.0;
    double            viewSpan_    = 1.0;
    double            playheadSec_ = 0.0;
    float             lastDragX_   = 0.0f;
    bool              wasDragged_  = false;
    std::vector<double> markers_;
};

} // namespace vplight
