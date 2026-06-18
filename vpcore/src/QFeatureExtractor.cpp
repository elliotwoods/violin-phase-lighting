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

#include <cstddef>

namespace vpcore {
namespace {

namespace q = cycfi::q;
using namespace cycfi::q::literals;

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

            // Onset = gate rising edge. Strength is the signal envelope at the edge.
            if (gate && !prevGate_) {
                float strength = conditioner_.signal_env();
                if (!(strength > 0.0f))
                    strength = 1.0f;
                onsets_.push_back(Onset{t, strength});
            }
            prevGate_ = gate;

            if (sampleIndex_ % hop == 0) {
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
    PitchOnsetConfig       cfg_;
    float                  sps_;
    q::signal_conditioner  conditioner_;
    q::pitch_detector      pitch_;

    std::vector<Frame>     frames_;
    std::vector<Onset>     onsets_;
    long long              sampleIndex_ = 0;
    bool                   prevGate_    = false;
};

} // namespace

std::unique_ptr<IPitchOnsetDetector> makeQDetector(PitchOnsetConfig config) {
    return std::make_unique<QDetector>(config);
}

} // namespace vpcore

#if defined(_MSC_VER)
#  pragma warning(pop)
#endif
