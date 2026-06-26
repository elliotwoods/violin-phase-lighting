// SimPlayer: plays a mono buffer (the warped performance audio, or synth tones for
// the Event source) out the output device, and doubles as the Simulate-mode master
// clock. The GUI reads positionSec() each timer tick and uses it as the simulation
// performance time, so transport play/pause/seek/speed stay perfectly in sync with
// what is heard. Resampling from the source rate to the device rate (and the speed
// multiplier) is done by linear interpolation, so speeds != 1x shift pitch
// tape-style, which is acceptable for a rehearsal/simulation tool.
//
// RT-safe: the audio callback only touches atomics and a SpinLock try-lock that the
// (rare) message-thread buffer swap holds; on contention it simply outputs silence
// for that block.
#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include <atomic>
#include <vector>

namespace vplight {

class SimPlayer : public juce::AudioIODeviceCallback {
public:
    // Replace the buffer (message thread). Resets position and stops playback.
    void setBuffer(std::vector<float> samples, double sampleRate) {
        const juce::SpinLock::ScopedLockType sl(lock_);
        buffer_     = std::move(samples);
        sourceRate_ = sampleRate;
        posSamples_ = 0.0;
        playing_    = false;
    }

    void play()  { if (!buffer_.empty()) playing_ = true; }
    void pause() { playing_ = false; }
    void stop()  { playing_ = false; posSamples_ = 0.0; }

    void setSpeed(double s) { speed_ = juce::jlimit(0.05, 8.0, s); }
    bool isPlaying() const { return playing_.load(); }

    double durationSec() const {
        return sourceRate_ > 0.0 ? static_cast<double>(buffer_.size()) / sourceRate_ : 0.0;
    }
    double positionSec() const {
        return sourceRate_ > 0.0 ? posSamples_.load() / sourceRate_ : 0.0;
    }
    void setPosition(double sec) {
        const double n = static_cast<double>(buffer_.size());
        posSamples_ = juce::jlimit(0.0, n, sec * sourceRate_);
    }
    bool atEnd() const {
        const double n = static_cast<double>(buffer_.size());
        return n <= 0.0 || posSamples_.load() >= n - 1.0;
    }

    void audioDeviceAboutToStart(juce::AudioIODevice* device) override {
        deviceRate_ = device != nullptr ? device->getCurrentSampleRate() : 48000.0;
        if (deviceRate_ <= 0.0)
            deviceRate_ = 48000.0;
    }
    void audioDeviceStopped() override {}

    void audioDeviceIOCallbackWithContext(const float* const* /*inputs*/, int /*numInputs*/,
                                          float* const* outputs, int numOutputs, int numSamples,
                                          const juce::AudioIODeviceCallbackContext&) override {
        for (int ch = 0; ch < numOutputs; ++ch)
            if (outputs[ch] != nullptr)
                juce::FloatVectorOperations::clear(outputs[ch], numSamples);

        if (!playing_.load())
            return;

        const juce::SpinLock::ScopedTryLockType sl(lock_);
        if (!sl.isLocked())
            return;

        const int n = static_cast<int>(buffer_.size());
        if (n < 2 || sourceRate_ <= 0.0) {
            playing_ = false;
            return;
        }

        // Advance through the SOURCE buffer per output sample, accounting for both the
        // device/source rate ratio and the playback speed.
        const double step = speed_.load() * (sourceRate_ / deviceRate_);
        double       pos  = posSamples_.load();
        for (int i = 0; i < numSamples; ++i) {
            if (pos >= static_cast<double>(n - 1)) {
                pos      = static_cast<double>(n);
                playing_ = false;
                break;
            }
            const int   i0   = static_cast<int>(pos);
            const float frac = static_cast<float>(pos - i0);
            const float s    = buffer_[(size_t)i0] * (1.0f - frac) + buffer_[(size_t)i0 + 1] * frac;
            for (int ch = 0; ch < numOutputs; ++ch)
                if (outputs[ch] != nullptr)
                    outputs[ch][i] = s;
            pos += step;
        }
        posSamples_ = pos;
    }

private:
    juce::SpinLock      lock_;
    std::vector<float>  buffer_;
    double              sourceRate_ = 0.0;
    double              deviceRate_ = 48000.0;
    std::atomic<double> posSamples_{0.0};
    std::atomic<double> speed_{1.0};
    std::atomic<bool>   playing_{false};
};

} // namespace vplight
