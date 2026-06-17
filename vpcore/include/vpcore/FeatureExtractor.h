// Streaming, block-based feature extraction: STFT magnitude -> spectral-flux
// onset envelope (adaptive threshold + peak picking) and monophonic pitch via the
// McLeod Pitch Method (MPM/NSDF, robust to vibrato). Produces a stream of Frames
// and discrete Onset events. JUCE-free; the FFT comes through IRealFft.
#pragma once

#include "vpcore/Fft.h"
#include "vpcore/Types.h"

#include <memory>
#include <vector>

namespace vpcore {

struct FeatureConfig {
    double sampleRate = 48000.0;
    int    fftSize    = 2048;
    int    hopSize    = 256;     // ~5.3 ms at 48 kHz
    double pitchMinHz = 180.0;   // a touch below the corpus low note (~D3)
    double pitchMaxHz = 1400.0;  // above the corpus high note (E5) + harmonics headroom

    // Onset peak picking. A frame is an onset if its flux is the maximum within
    // +/- peakNeighborhood frames and exceeds (scale * trailing-mean + delta). The
    // mean-relative test rejects steady-state spectral-leakage ripple, whose peaks
    // sit close to the local mean, while real onsets spike well above it.
    int    fluxMeanWindow   = 20;    // trailing frames for the adaptive mean
    int    peakNeighborhood = 3;     // frames each side for the local-max test
    float  fluxThresholdScale = 2.2f;
    float  fluxThresholdDelta = 1e-3f;
    double refractorySec = 0.05;     // suppress double-triggers within this window
    // Floor relative to the strongest recent flux: rejects weak sub-onset spectral
    // wobble (envelope/beating) that sits far below true note onsets.
    double peakWindowSec  = 1.0;
    float  peakFraction   = 0.12f;

    // Pitch acceptance: clarity (NSDF peak height) below this -> f0Conf reported but
    // treated as unvoiced by consumers if desired.
    float  clarityThreshold = 0.5f;
};

class FeatureExtractor {
public:
    explicit FeatureExtractor(FeatureConfig config = {});

    // Feed a block of mono samples. Frames/onsets become available as enough
    // samples accumulate; drain them with the methods below.
    void process(const float* mono, int numSamples);

    // Signal end of stream so any buffered lookahead frame is flushed.
    void finish();

    // Move out everything produced so far.
    std::vector<Frame> drainFrames();
    std::vector<Onset> drainOnsets();

    // Detection latency: onset decisions lag the audio by one hop (lookahead) plus
    // half a window of centring. Exposed so the follower/scheduler can account for it.
    double expectedLatencySec() const;

    const FeatureConfig& config() const { return config_; }

private:
    void processFrame();           // consume one fftSize window at readPos_
    void evaluateOnsets(bool flush); // peak-pick onsets up to the available lookahead
    float computePitch(const float* frame, float& clarityOut) const;

    FeatureConfig             config_;
    std::unique_ptr<IRealFft> fft_;
    std::vector<float>        window_;     // Hann
    std::vector<float>        ring_;       // accumulated input
    std::size_t               readPos_ = 0; // index into ring_ of next frame start

    std::vector<float>        prevMag_;
    std::vector<Frame>        frames_;       // onsetStrength holds the spectral flux
    std::vector<Onset>        onsets_;
    std::size_t               onsetCursor_ = 0; // next frame index to peak-pick
    double                    lastOnsetTime_ = -1e9;
    bool                      finished_ = false;
};

} // namespace vpcore
