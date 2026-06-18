// Live audio following, wired to the JUCE audio device but keeping the realtime
// thread RT-safe (spec §6): the audio callback only downmixes to mono and pushes
// into a lock-free FIFO and advances a sample counter. A worker thread drains the
// FIFO, runs the Cycfi Q pitch/onset detector + LiveFollower, and publishes
// NoteEvents into a second lock-free FIFO that the message thread consumes.
#pragma once

#include "vpcore/IPitchOnsetDetector.h"
#include "vpcore/LiveFollower.h"
#include "vpcore/Score.h"
#include "vpcore/Types.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <atomic>
#include <memory>
#include <vector>

namespace vplight {

class AudioPipeline : public juce::AudioIODeviceCallback,
                      private juce::Thread {
public:
    AudioPipeline(const vpcore::Score& score, vpcore::FollowerConfig followerCfg = {});
    ~AudioPipeline() override;

    void setInputChannel(int channel) { inputChannel_ = channel; }

    // Current stream time (samples processed / sample rate). Used as the live clock.
    double streamTimeSec() const {
        const double sr = sampleRate_.load();
        return sr > 0.0 ? static_cast<double>(samplesProcessed_.load()) / sr : 0.0;
    }

    // Drain committed NoteEvents (message thread).
    std::vector<vpcore::NoteEvent> drainEvents();

    vpcore::FollowerState followerState();
    void forceResync(int index);

    // juce::AudioIODeviceCallback
    void audioDeviceIOCallbackWithContext(const float* const* inputs, int numInputs,
                                          float* const* outputs, int numOutputs, int numSamples,
                                          const juce::AudioIODeviceCallbackContext& ctx) override;
    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;

private:
    void run() override; // analysis worker

    const vpcore::Score&                     score_;
    vpcore::FollowerConfig                   followerCfg_;
    std::unique_ptr<vpcore::IPitchOnsetDetector> detector_;
    std::unique_ptr<vpcore::LiveFollower>        follower_;

    // Lock-free sample FIFO (audio -> worker).
    juce::AbstractFifo        sampleFifo_{1 << 16};
    std::vector<float>        sampleBuf_ = std::vector<float>(1 << 16, 0.0f);

    // Lock-free event FIFO (worker -> message thread).
    juce::AbstractFifo        eventFifo_{1 << 12};
    std::vector<vpcore::NoteEvent> eventBuf_ = std::vector<vpcore::NoteEvent>(1 << 12);

    std::atomic<double>       sampleRate_{0.0};
    std::atomic<long long>    samplesProcessed_{0};
    int                       inputChannel_ = 0;

    // Worker-thread state for attaching pitch to onsets.
    std::vector<vpcore::Frame> recentFrames_;

    // Follower state published for the GUI.
    std::atomic<int>   pubIndex_{-1};
    std::atomic<float> pubTempo_{1.0f};
    std::atomic<float> pubConfidence_{0.0f};
    std::atomic<int>   forceResyncRequest_{-2}; // -2 = none
};

} // namespace vplight
