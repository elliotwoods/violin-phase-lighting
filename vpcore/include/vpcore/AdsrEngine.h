// Per-light ADSR generator. A faithful C++ port of
// reference/midi-notes-preview/src/envelope.js: time-based, linear ramps, each
// ramp starting from the CURRENT value (smooth retrigger / release mid-fade).
// Pure and deterministic: identical (trigger/release/render) call sequences yield
// identical output, which is what makes it unit-testable against analytic ADSR.
#pragma once

#include "vpcore/Types.h"

#include <vector>

namespace vpcore {

// Single-channel envelope. Mirrors the JS Envelope class one-to-one.
class Envelope {
public:
    enum class Stage { Idle, Attack, Decay, Sustain, Release };

    // velocity 0..127. Begins (or retriggers) the attack from the current value.
    void noteOn(int velocity, double nowSec, const AdsrParams& p);

    // Begins release from the current value. No-op if already idle.
    void noteOff(double nowSec);

    // Advance to `nowSec` and return the current level in [0,1].
    float sample(double nowSec, const AdsrParams& p);

    Stage stage() const { return stage_; }
    float value() const { return value_; }

private:
    void enter(Stage s, double nowSec);

    Stage  stage_          = Stage::Idle;
    float  value_          = 0.0f; // current output level 0..1
    float  peak_           = 1.0f; // velocity-scaled attack target
    double stageStart_     = 0.0;  // time the current stage began (seconds)
    float  stageStartValue_ = 0.0f; // value at the start of the current stage
};

// A bank of independent envelopes addressed by light id (channel). Light ids are
// expected to be small non-negative integers (MIDI note numbers); the bank grows
// to accommodate the highest id seen.
class AdsrEngine {
public:
    explicit AdsrEngine(AdsrParams params = {}) : params_(params) {}

    void setParams(const AdsrParams& p) { params_ = p; }
    const AdsrParams& params() const { return params_; }

    void trigger(int channel, int velocity, double tSec);
    void release(int channel, double tSec);

    // Sample one channel's envelope at tSec. Returns 0 for never-touched channels.
    float render(int channel, double tSec);

    // Highest channel index ever addressed + 1 (for iteration in renderers).
    int channelCount() const { return static_cast<int>(envelopes_.size()); }

private:
    Envelope& at(int channel);

    AdsrParams            params_;
    std::vector<Envelope> envelopes_;
};

} // namespace vpcore
