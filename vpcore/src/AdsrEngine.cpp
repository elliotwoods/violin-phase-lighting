#include "vpcore/AdsrEngine.h"

#include <algorithm>

namespace vpcore {

void Envelope::enter(Stage s, double nowSec) {
    stage_           = s;
    stageStart_      = nowSec;
    stageStartValue_ = value_;
}

void Envelope::noteOn(int velocity, double nowSec, const AdsrParams& p) {
    const float v = std::clamp(velocity, 0, 127) / 127.0f;
    peak_ = static_cast<float>(p.brightMin + (p.brightMax - p.brightMin) * v);
    enter(Stage::Attack, nowSec);
}

void Envelope::noteOff(double nowSec) {
    if (stage_ == Stage::Idle)
        return;
    enter(Stage::Release, nowSec);
}

float Envelope::sample(double nowSec, const AdsrParams& p) {
    const double elapsed = nowSec - stageStart_; // seconds

    switch (stage_) {
    case Stage::Idle:
        value_ = 0.0f;
        break;

    case Stage::Attack: {
        const double dur = p.attack;
        if (dur <= 0.0 || elapsed >= dur) {
            value_ = peak_;
            enter(Stage::Decay, nowSec);
        } else {
            const float t = static_cast<float>(elapsed / dur);
            value_ = stageStartValue_ + (peak_ - stageStartValue_) * t;
        }
        break;
    }

    case Stage::Decay: {
        const float  target = static_cast<float>(peak_ * p.sustain);
        const double dur    = p.decay;
        if (dur <= 0.0 || elapsed >= dur) {
            value_ = target;
            enter(Stage::Sustain, nowSec);
        } else {
            const float t = static_cast<float>(elapsed / dur);
            value_ = stageStartValue_ + (target - stageStartValue_) * t;
        }
        break;
    }

    case Stage::Sustain:
        // Hold at the (live) sustain level until note-off.
        value_ = static_cast<float>(peak_ * p.sustain);
        break;

    case Stage::Release: {
        const double dur = p.release;
        if (dur <= 0.0 || elapsed >= dur) {
            value_ = 0.0f;
            enter(Stage::Idle, nowSec);
        } else {
            const float t = static_cast<float>(elapsed / dur);
            value_ = stageStartValue_ * (1.0f - t);
        }
        break;
    }
    }

    return value_;
}

Envelope& AdsrEngine::at(int channel) {
    if (channel < 0)
        channel = 0;
    if (channel >= static_cast<int>(envelopes_.size()))
        envelopes_.resize(static_cast<std::size_t>(channel) + 1);
    return envelopes_[static_cast<std::size_t>(channel)];
}

void AdsrEngine::trigger(int channel, int velocity, double tSec) {
    at(channel).noteOn(velocity, tSec, params_);
}

void AdsrEngine::release(int channel, double tSec) {
    at(channel).noteOff(tSec);
}

float AdsrEngine::render(int channel, double tSec) {
    if (channel < 0 || channel >= static_cast<int>(envelopes_.size()))
        return 0.0f;
    return envelopes_[static_cast<std::size_t>(channel)].sample(tSec, params_);
}

} // namespace vpcore
