// Cycfi Q backed pitch + onset detector (see IPitchOnsetDetector.h). Q is a
// header-only, time-domain DSP library (BSL-1.0) purpose-built for real-time
// monophonic instrument tracking; it replaces the hand-rolled MPM pitch and
// spectral-flux onset on the live path. The signal is fed sample-by-sample:
//   conditioned = signal_conditioner(s)   // high-pass, smooth, gate, compress
//   gate        = signal_conditioner.gate()
//   pitch_detector(conditioned)           // bitstream-autocorrelation pitch
// An onset is the rising edge of the gate; a Frame (f0 + confidence) is emitted
// every hopSize samples so consumers can pair an onset with a nearby pitch.
#include "vpcore/IPitchOnsetDetector.h"

// Q pulls in heavy template/constexpr DSP headers that trip a few MSVC /W4
// diagnostics in third-party code. The narrowing warnings (C4267) fire where Q's
// templates are *instantiated* (in the member functions below), not just at the
// include, so the suppression stays active for the whole translation unit
// (closed with warning(pop) at end of file).
#if defined(_MSC_VER)
#  pragma warning(push)
#  pragma warning(disable : 4244 4267 4305 4127 4458 4456 4459 4324 4100)
#endif
#include <q/support/literals.hpp>
#include <q/pitch/pitch_detector.hpp>
#include <q/fx/signal_conditioner.hpp>

#include <climits>
#include <cmath>
#include <cstddef>
#include <limits>

namespace vpcore {
namespace {

namespace q = cycfi::q;
using namespace cycfi::q::literals;

inline double hzToMidi(double hz) { return 69.0 + 12.0 * std::log2(hz / 440.0); }

q::signal_conditioner::config makeConditionerConfig(const PitchOnsetConfig& cfg) {
    q::signal_conditioner::config c{};
    c.gate_onset_threshold   = q::decibel{cfg.onsetThresholdDb, q::direct_unit};
    c.gate_release_threshold = q::decibel{cfg.releaseThresholdDb, q::direct_unit};
    return c;
}

class QDetector : public IPitchOnsetDetector {
public:
    explicit QDetector(PitchOnsetConfig cfg)
        : cfg_(cfg)
        , sps_(static_cast<float>(cfg.sampleRate))
        , conditioner_(makeConditionerConfig(cfg),
                       q::frequency{cfg.lowestHz},
                       q::frequency{cfg.highestHz},
                       sps_)
        , pitch_(q::frequency{cfg.lowestHz},
                 q::frequency{cfg.highestHz},
                 sps_,
                 q::decibel{cfg.onsetThresholdDb, q::direct_unit}) {}

    void feed(const float* mono, int numSamples) override {
        const int hop = cfg_.hopSize > 0 ? cfg_.hopSize : 1;
        for (int i = 0; i < numSamples; ++i) {
            const double t = static_cast<double>(sampleIndex_) / cfg_.sampleRate;

            const float conditioned = conditioner_(mono[i]);
            const bool  gate        = conditioner_.gate();
            pitch_(conditioned);

            const float f0   = pitch_.get_frequency();
            const float conf = pitch_.periodicity();

            // Onset path 1: gate rising edge (a re-articulated / detached attack).
            if (gate && !prevGate_) {
                float strength = conditioner_.signal_env();
                if (!(strength > 0.0f))
                    strength = 1.0f;
                emitOnset(t, strength);
                // Re-establish pitch tracking from scratch for the new gated segment.
                emaMidi_     = std::numeric_limits<double>::quiet_NaN();
                candNote_    = INT_MIN;
                candHold_    = 0;
                resetReattack();
            }
            if (!gate && prevGate_) {
                // Gate closed: drop pitch state so the next note re-establishes cleanly.
                emaMidi_     = std::numeric_limits<double>::quiet_NaN();
                candNote_    = INT_MIN;
                candHold_    = 0;
                resetReattack();
            }
            prevGate_ = gate;

            // Onset paths 2 & 3 within a held gate, evaluated at the frame cadence so
            // pitchHoldFrames counts frames.
            if (sampleIndex_ % hop == 0) {
                // Path 2: pitch-change (legato note boundary).
                if (gate && f0 > 0.0f && conf >= cfg_.pitchClarityMin)
                    updatePitchOnset(t, hzToMidi(f0), conditioner_.signal_env());
                // Path 3: envelope re-attack (a detached re-bow at the same pitch,
                // which path 2 cannot see and the gate may not have closed for). Uses
                // the PRE-compressor envelope: signal_env() is post-compressor and the
                // conditioner's 6:1 compressor flattens the inter-stroke dip we rely on.
                if (gate)
                    updateReattackOnset(t, conditioner_.pre_env());
                else
                    resetReattack();

                Frame fr;
                fr.tSec          = t;
                fr.onsetStrength = gate ? conditioner_.signal_env() : 0.0f;
                fr.f0Hz          = f0;
                fr.f0Conf        = conf;
                frames_.push_back(fr);
            }
            ++sampleIndex_;
        }
    }

    void finish() override {}

    std::vector<Frame> drainFrames() override {
        std::vector<Frame> out;
        out.swap(frames_);
        return out;
    }

    std::vector<Onset> drainOnsets() override {
        std::vector<Onset> out;
        out.swap(onsets_);
        return out;
    }

    double expectedLatencySec() const override {
        // The BACF pitch analysis spans roughly two periods of the lowest frequency;
        // report that as the dominant detection latency.
        return cfg_.lowestHz > 0.0 ? 2.0 / cfg_.lowestHz : 0.0;
    }

private:
    void emitOnset(double t, float strength) {
        if (!(strength > 0.0f))
            strength = 1.0f;
        onsets_.push_back(Onset{t, strength});
        lastOnsetTime_ = t;
    }

    // Tracks an EMA-smoothed pitch, quantised to the nearest semitone; emits an onset
    // when the settled semitone changes by >= pitchChangeSemitones and holds for
    // pitchHoldFrames frames past the refractory. EMA + quantise + hold rejects vibrato.
    void updatePitchOnset(double t, double midi, float env) {
        if (std::isnan(emaMidi_)) { // first voiced frame of this gated segment
            emaMidi_     = midi;
            currentNote_ = (int)std::lround(midi);
            candNote_    = INT_MIN;
            candHold_    = 0;
            return;
        }
        emaMidi_ = (1.0 - cfg_.pitchEmaAlpha) * emaMidi_ + cfg_.pitchEmaAlpha * midi;
        const int note = (int)std::lround(emaMidi_);

        if (std::abs(note - currentNote_) < std::max(1, (int)std::lround(cfg_.pitchChangeSemitones))) {
            candNote_ = INT_MIN; // back at / near the current note
            candHold_ = 0;
            return;
        }
        if (note == candNote_) {
            ++candHold_;
        } else {
            candNote_  = note;
            candHold_  = 1;
            candStart_ = t; // backdate the onset to when the change began (low latency)
        }
        if (candHold_ >= cfg_.pitchHoldFrames &&
            (candStart_ - lastOnsetTime_) >= cfg_.onsetRefractorySec) {
            emitOnset(candStart_, env);
            currentNote_ = note;
            candNote_    = INT_MIN;
            candHold_    = 0;
            resetReattack(); // the new note becomes the re-attack baseline
        }
    }

    // Clears the re-attack envelope baselines; the next voiced frame re-seeds them.
    void resetReattack() { reattackPeak_ = -1.0f; }

    // Tracks the conditioned envelope across a held note and emits an onset when a
    // detached re-bow (same pitch) shows up as a dip-then-rise. Both tests are
    // ratios so they are level-independent; disabled when reattackRiseRatio <= 1.
    // An "armed" flag gates one onset per dip: the path arms only after the envelope
    // has fallen well below the note's peak (an inter-stroke gap), so the continued
    // climb to a single note's own peak cannot double-fire.
    void updateReattackOnset(double t, float env) {
        if (cfg_.reattackRiseRatio <= 1.0f || !(env > 0.0f))
            return;
        if (reattackPeak_ < 0.0f) { // first voiced frame after a reset: seed baselines
            reattackPeak_    = env;
            reattackTrough_  = env;
            reattackTroughT_ = t;
            reattackArmed_   = false;
            return;
        }
        if (env >= reattackPeak_) {
            // Still rising (incl. the initial attack from silence): drag the trough up
            // with the peak so the attack ramp is never mistaken for a dip-then-rise.
            reattackPeak_    = env;
            reattackTrough_  = env;
            reattackTroughT_ = t;
        } else if (env < reattackTrough_) {
            reattackTrough_  = env; // a genuine fall after the peak = the inter-stroke dip
            reattackTroughT_ = t;
        }
        // Arm once a real dip below the peak has been seen (the gap between strokes).
        if (!reattackArmed_ && reattackTrough_ <= cfg_.reattackDropRatio * reattackPeak_)
            reattackArmed_ = true;
        // Fire on the rise out of that dip, then disarm until the next dip.
        if (reattackArmed_ && env >= reattackTrough_ * cfg_.reattackRiseRatio &&
            (t - lastOnsetTime_) >= cfg_.reattackMinIntervalSec) {
            emitOnset(reattackTroughT_, env); // back-date to the attack start (low latency)
            reattackArmed_   = false;
            reattackPeak_    = env;           // new note's baseline starts here
            reattackTrough_  = env;
            reattackTroughT_ = t;
        }
    }

    PitchOnsetConfig       cfg_;
    float                  sps_;
    q::signal_conditioner  conditioner_;
    q::pitch_detector      pitch_;

    std::vector<Frame>     frames_;
    std::vector<Onset>     onsets_;
    long long              sampleIndex_ = 0;
    bool                   prevGate_    = false;

    // Pitch-change onset state.
    double                 emaMidi_       = std::numeric_limits<double>::quiet_NaN();
    int                    currentNote_   = INT_MIN;
    int                    candNote_      = INT_MIN;
    int                    candHold_      = 0;
    double                 candStart_     = 0.0;
    double                 lastOnsetTime_ = -1e9;

    // Envelope re-attack onset state (negative peak = needs re-seeding).
    float                  reattackPeak_    = -1.0f;
    float                  reattackTrough_  = 0.0f;
    double                 reattackTroughT_ = 0.0;
    bool                   reattackArmed_   = false;
};

} // namespace

std::unique_ptr<IPitchOnsetDetector> makeQDetector(PitchOnsetConfig config) {
    return std::make_unique<QDetector>(config);
}

} // namespace vpcore

#if defined(_MSC_VER)
#  pragma warning(pop)
#endif
