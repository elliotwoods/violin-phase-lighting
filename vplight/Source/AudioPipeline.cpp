#include "AudioPipeline.h"

#include <algorithm>
#include <cmath>

namespace vplight {

AudioPipeline::AudioPipeline(const vpcore::Score& score, vpcore::FollowerConfig followerCfg)
    : juce::Thread("vp-analysis"), score_(score), followerCfg_(followerCfg) {}

AudioPipeline::~AudioPipeline() {
    stopThread(2000);
}

void AudioPipeline::audioDeviceAboutToStart(juce::AudioIODevice* device) {
    const double sr = device->getCurrentSampleRate();
    sampleRate_.store(sr);
    samplesProcessed_.store(0);

    vpcore::PitchOnsetConfig pc;
    pc.sampleRate = sr;
    detector_ = vpcore::makeQDetector(pc);
    follower_ = std::make_unique<vpcore::LiveFollower>(score_, followerCfg_);
    recentFrames_.clear();

    sampleFifo_.reset();
    eventFifo_.reset();
    startThread(juce::Thread::Priority::high);
}

void AudioPipeline::audioDeviceStopped() {
    stopThread(2000);
    sampleRate_.store(0.0);
}

void AudioPipeline::audioDeviceIOCallbackWithContext(const float* const* inputs, int numInputs,
                                                     float* const* outputs, int numOutputs,
                                                     int numSamples,
                                                     const juce::AudioIODeviceCallbackContext&) {
    // Clear outputs (this pipeline only listens; playback is mixed elsewhere).
    for (int ch = 0; ch < numOutputs; ++ch)
        if (outputs[ch])
            juce::FloatVectorOperations::clear(outputs[ch], numSamples);

    if (numInputs <= 0)
        return;
    const int ch = juce::jlimit(0, numInputs - 1, inputChannel_);
    const float* in = inputs[ch];
    if (in == nullptr)
        return;

    // Push mono input into the lock-free FIFO (no allocation, no locks).
    int start1, size1, start2, size2;
    sampleFifo_.prepareToWrite(numSamples, start1, size1, start2, size2);
    if (size1 > 0)
        std::copy(in, in + size1, sampleBuf_.begin() + start1);
    if (size2 > 0)
        std::copy(in + size1, in + size1 + size2, sampleBuf_.begin() + start2);
    sampleFifo_.finishedWrite(size1 + size2);

    samplesProcessed_.fetch_add(numSamples);
}

void AudioPipeline::run() {
    const double sr = sampleRate_.load();
    std::vector<float> chunk;
    while (!threadShouldExit()) {
        // Honour a pending manual resync.
        const int rs = forceResyncRequest_.exchange(-2);
        if (rs != -2 && follower_)
            follower_->forceResync(rs);

        const int ready = sampleFifo_.getNumReady();
        if (ready <= 0) {
            wait(3);
            continue;
        }
        chunk.resize(static_cast<std::size_t>(ready));
        int start1, size1, start2, size2;
        sampleFifo_.prepareToRead(ready, start1, size1, start2, size2);
        if (size1 > 0)
            std::copy(sampleBuf_.begin() + start1, sampleBuf_.begin() + start1 + size1, chunk.begin());
        if (size2 > 0)
            std::copy(sampleBuf_.begin() + start2, sampleBuf_.begin() + start2 + size2,
                      chunk.begin() + size1);
        sampleFifo_.finishedRead(size1 + size2);

        detector_->feed(chunk.data(), static_cast<int>(chunk.size()));

        // Collect frames (for pitch) and onsets.
        for (auto& f : detector_->drainFrames())
            recentFrames_.push_back(f);
        const auto onsets = detector_->drainOnsets();
        if (recentFrames_.size() > 4096)
            recentFrames_.erase(recentFrames_.begin(),
                                recentFrames_.begin() + (recentFrames_.size() - 4096));

        for (const auto& onset : onsets) {
            // Attach the pitch from the most confident frame shortly after the onset.
            float bestConf = 0.0f, f0 = 0.0f;
            for (const auto& fr : recentFrames_) {
                if (fr.tSec < onset.tSec - 0.005 || fr.tSec > onset.tSec + 0.04)
                    continue;
                if (fr.f0Conf > bestConf) {
                    bestConf = fr.f0Conf;
                    f0       = fr.f0Hz;
                }
            }
            if (auto ev = follower_->onOnset(onset.tSec, f0, bestConf)) {
                int s1, z1, s2, z2;
                eventFifo_.prepareToWrite(1, s1, z1, s2, z2);
                if (z1 > 0)
                    eventBuf_[static_cast<std::size_t>(s1)] = *ev;
                eventFifo_.finishedWrite(z1 + z2);
            }
        }

        // Time-driven advance: inside a repeated-note run, keep cues flowing even
        // when a re-bow was missed. onTick is a no-op outside such runs. "now" comes
        // from the input sample count (same timebase as the detector's onset times).
        const double sr2 = sampleRate_.load();
        if (sr2 > 0.0 && follower_) {
            const double now = static_cast<double>(samplesProcessed_.load()) / sr2;
            while (auto ev = follower_->onTick(now)) {
                int s1, z1, s2, z2;
                eventFifo_.prepareToWrite(1, s1, z1, s2, z2);
                if (z1 > 0)
                    eventBuf_[static_cast<std::size_t>(s1)] = *ev;
                eventFifo_.finishedWrite(z1 + z2);
            }
        }

        const auto st = follower_->state();
        pubIndex_.store(st.index);
        pubTempo_.store(static_cast<float>(st.tempoRatio));
        pubConfidence_.store(st.confidence);
    }
    juce::ignoreUnused(sr);
}

std::vector<vpcore::NoteEvent> AudioPipeline::drainEvents() {
    std::vector<vpcore::NoteEvent> out;
    const int ready = eventFifo_.getNumReady();
    if (ready <= 0)
        return out;
    int s1, z1, s2, z2;
    eventFifo_.prepareToRead(ready, s1, z1, s2, z2);
    for (int i = 0; i < z1; ++i)
        out.push_back(eventBuf_[static_cast<std::size_t>(s1 + i)]);
    for (int i = 0; i < z2; ++i)
        out.push_back(eventBuf_[static_cast<std::size_t>(s2 + i)]);
    eventFifo_.finishedRead(z1 + z2);
    return out;
}

vpcore::FollowerState AudioPipeline::followerState() {
    vpcore::FollowerState st;
    st.index      = pubIndex_.load();
    st.tempoRatio = pubTempo_.load();
    st.confidence = pubConfidence_.load();
    return st;
}

void AudioPipeline::forceResync(int index) { forceResyncRequest_.store(index); }

} // namespace vplight
