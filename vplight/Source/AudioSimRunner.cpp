#include "AudioSimRunner.h"

#include <algorithm>
#include <cmath>

namespace vplight {

void AudioSimRunner::prepare(const vpcore::Score& score, std::vector<float> warpedAudio,
                             double sampleRate, vpcore::FollowerConfig followerCfg,
                             DetectorKind detector, vpcore::PitchOnsetConfig pitchCfg) {
    score_      = &score;
    audio_      = std::move(warpedAudio);
    sampleRate_ = sampleRate;
    fedSamples_ = 0;

    vpcore::PitchOnsetConfig pc = pitchCfg;
    pc.sampleRate = sampleRate;
    detector_ = detector == DetectorKind::Stft ? vpcore::makeFeatureDetector(pc)
                                               : vpcore::makeQDetector(pc);
    follower_ = std::make_unique<vpcore::LiveFollower>(score, followerCfg);
    recentFrames_.clear();
    detectedOnsets_.clear();
}

std::vector<vpcore::NoteEvent> AudioSimRunner::advance(double perfTimeSec) {
    std::vector<vpcore::NoteEvent> events;
    if (!detector_ || !follower_ || sampleRate_ <= 0.0)
        return events;

    const std::size_t target = static_cast<std::size_t>(
        std::clamp(perfTimeSec * sampleRate_, 0.0, static_cast<double>(audio_.size())));
    if (target <= fedSamples_)
        return events;

    detector_->feed(audio_.data() + fedSamples_, static_cast<int>(target - fedSamples_));
    fedSamples_ = target;

    for (auto& f : detector_->drainFrames())
        recentFrames_.push_back(f);
    if (recentFrames_.size() > 8192)
        recentFrames_.erase(recentFrames_.begin(),
                            recentFrames_.begin() + (recentFrames_.size() - 8192));

    for (const auto& onset : detector_->drainOnsets()) {
        // Attach the settled pitch around the onset (confidence-weighted modal
        // semitone), which rejects the wrong-semitone attack-transient frames that a
        // single best-frame pick would forward to the follower. Same pairing as the
        // live AudioPipeline worker.
        float bestConf = 0.0f, f0 = 0.0f;
        pairOnsetPitch(recentFrames_, onset.tSec, f0, bestConf);
        detectedOnsets_.push_back(onset.tSec);
        if (auto ev = follower_->onOnset(onset.tSec, f0, bestConf))
            events.push_back(*ev);
    }

    // Time-driven catch-up: when the next note is overdue and either a repeated-pitch
    // run or the locked absolute-time anchor says we should have advanced, step the
    // index on the tempo prediction so a missed onset doesn't drop that note's cue.
    // (Mirrors the live AudioPipeline; bounded internally by maxTimeAdvances.)
    for (int guard = 0; guard < 64; ++guard) {
        auto ev = follower_->onTick(perfTimeSec);
        if (!ev)
            break;
        events.push_back(*ev);
    }
    return events;
}

vpcore::FollowerState AudioSimRunner::followerState() const {
    return follower_ ? follower_->state() : vpcore::FollowerState{};
}

void AudioSimRunner::forceResync(int index) {
    if (follower_)
        follower_->forceResync(index);
}

AudioSimRunner::VoicedPitch AudioSimRunner::latestVoiced(float clarityMin) const {
    for (auto it = recentFrames_.rbegin(); it != recentFrames_.rend(); ++it) {
        if (it->f0Conf >= clarityMin && it->f0Hz > 0.0f) {
            VoicedPitch v;
            v.tSec = it->tSec;
            v.midi = static_cast<int>(std::lround(69.0 + 12.0 * std::log2(it->f0Hz / 440.0)));
            v.conf = it->f0Conf;
            return v;
        }
    }
    return {};
}

} // namespace vplight
