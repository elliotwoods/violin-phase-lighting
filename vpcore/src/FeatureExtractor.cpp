#include "vpcore/FeatureExtractor.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace vpcore {
namespace {
constexpr double kPi = 3.14159265358979323846;
inline double hzToMidi(double hz) { return 69.0 + 12.0 * std::log2(hz / 440.0); }
} // namespace

FeatureExtractor::FeatureExtractor(FeatureConfig config) : config_(config) {
    if (config_.fftSize <= 0 || config_.hopSize <= 0)
        throw std::invalid_argument("FeatureExtractor: fftSize/hopSize must be positive");
    fft_ = makeRealFft(config_.fftSize);

    // Periodic Hann window (good for STFT overlap).
    window_.resize(static_cast<std::size_t>(config_.fftSize));
    for (int i = 0; i < config_.fftSize; ++i)
        window_[static_cast<std::size_t>(i)] =
            static_cast<float>(0.5 * (1.0 - std::cos(2.0 * kPi * i / config_.fftSize)));
}

double FeatureExtractor::expectedLatencySec() const {
    // The frame timestamp is the window centre (≈ unbiased onset time for a Hann
    // window), but a decision needs one frame of lookahead. The audible latency is
    // therefore one hop plus half a window of buffering.
    return (config_.fftSize * 0.5 + config_.hopSize) / config_.sampleRate;
}

void FeatureExtractor::process(const float* mono, int numSamples) {
    if (numSamples > 0)
        ring_.insert(ring_.end(), mono, mono + numSamples);

    while (readPos_ + static_cast<std::size_t>(config_.fftSize) <= ring_.size()) {
        processFrame();
        readPos_ += static_cast<std::size_t>(config_.hopSize);
    }
    evaluateOnsets(/*flush=*/false);
    // Note: ring_ retains the whole stream so frame timestamps stay absolute. This
    // is fine for offline/headless use; the realtime shell (M5) feeds through a
    // bounded ring instead.
}

void FeatureExtractor::finish() {
    finished_ = true;
    evaluateOnsets(/*flush=*/true);
}

void FeatureExtractor::processFrame() {
    const int   N    = config_.fftSize;
    const float* src = ring_.data() + readPos_;

    std::vector<float> windowed(static_cast<std::size_t>(N));
    for (int i = 0; i < N; ++i)
        windowed[static_cast<std::size_t>(i)] = src[i] * window_[static_cast<std::size_t>(i)];

    std::vector<float> mag;
    fft_->magnitude(windowed.data(), mag);

    // Spectral flux: sum of positive magnitude increases vs the previous frame.
    float flux = 0.0f;
    if (!prevMag_.empty()) {
        const std::size_t bins = mag.size();
        for (std::size_t k = 0; k < bins; ++k) {
            const float d = mag[k] - prevMag_[k];
            if (d > 0.0f)
                flux += d;
        }
    }
    prevMag_ = mag;

    Frame f;
    // Window-centre time: ≈ unbiased onset localisation for a symmetric window.
    f.tSec         = (static_cast<double>(readPos_) + N * 0.5) / config_.sampleRate;
    f.onsetStrength = flux;

    float clarity = 0.0f;
    f.f0Hz   = computePitch(src, clarity);
    f.f0Conf = clarity;

    frames_.push_back(f);
}

void FeatureExtractor::evaluateOnsets(bool flush) {
    const int W   = std::max(1, config_.fluxMeanWindow);
    const int nbr = std::max(1, config_.peakNeighborhood);
    const int peakW = std::max(1, static_cast<int>(config_.peakWindowSec * config_.sampleRate /
                                                   config_.hopSize));

    // A decision for frame i needs `nbr` frames of lookahead for the local-max
    // test. On flush we evaluate the remaining frames with whatever exists.
    const std::size_t avail = frames_.size();
    const std::size_t limit = flush ? avail
                                    : (avail > static_cast<std::size_t>(nbr)
                                           ? avail - static_cast<std::size_t>(nbr)
                                           : 0);

    for (std::size_t i = onsetCursor_; i < limit; ++i) {
        const float flux = frames_[i].onsetStrength;

        // Causal adaptive threshold: scale * trailing mean + delta.
        const std::size_t lo = (i >= static_cast<std::size_t>(W)) ? i - static_cast<std::size_t>(W) : 0;
        double sum = 0.0;
        for (std::size_t k = lo; k <= i; ++k)
            sum += frames_[k].onsetStrength;
        const float mean = static_cast<float>(sum / static_cast<double>(i - lo + 1));

        // Trailing peak flux, for the peak-relative floor.
        const std::size_t plo = (i >= static_cast<std::size_t>(peakW)) ? i - static_cast<std::size_t>(peakW) : 0;
        float trailingMax = 0.0f;
        for (std::size_t k = plo; k <= i; ++k)
            trailingMax = std::max(trailingMax, frames_[k].onsetStrength);

        const float threshold = std::max(config_.fluxThresholdScale * mean + config_.fluxThresholdDelta,
                                         config_.peakFraction * trailingMax);

        // Local maximum over +/- nbr frames (one-sided at the very end on flush).
        bool isLocalMax = true;
        for (int d = -nbr; d <= nbr && isLocalMax; ++d) {
            if (d == 0)
                continue;
            const long j = static_cast<long>(i) + d;
            if (j < 0 || j >= static_cast<long>(avail))
                continue;
            const float other = frames_[static_cast<std::size_t>(j)].onsetStrength;
            if (d < 0 ? other > flux : other >= flux)
                isLocalMax = false;
        }

        const bool fluxOnset  = isLocalMax && flux > threshold;
        // Pitch-change onset (legato boundary): the MPM pitch settles on a new note
        // where the flux barely moved. Evaluated for every frame to keep onsets
        // time-ordered with the flux onsets; backdated to the change start.
        const bool   pitchOnset = updatePitchOnset(frames_[i]);
        const double onsetT     = (pitchOnset && !fluxOnset) ? pitchOnsetTSec_ : frames_[i].tSec;

        if ((fluxOnset || pitchOnset) && onsetT - lastOnsetTime_ >= config_.refractorySec) {
            onsets_.push_back(Onset{onsetT, std::max(flux, 1e-6f)});
            lastOnsetTime_ = onsetT;
        }
    }
    onsetCursor_ = limit;
}

// Tracks an EMA-smoothed MPM pitch quantised to the nearest semitone; returns true on
// the frame where the settled semitone has changed by >= pitchChangeSemitones and held
// pitchHoldFrames frames. Unvoiced frames (clarity < pitchChangeClarityMin) reset the
// tracker so the next voiced note re-establishes. EMA + quantise + hold rejects vibrato.
bool FeatureExtractor::updatePitchOnset(const Frame& fr) {
    if (fr.f0Hz <= 0.0f || fr.f0Conf < config_.pitchChangeClarityMin) {
        pitchEmaMidi_  = std::numeric_limits<double>::quiet_NaN();
        pitchCurNote_  = std::numeric_limits<int>::min();
        pitchCandNote_ = std::numeric_limits<int>::min();
        pitchCandHold_ = 0;
        return false;
    }
    const double midi = hzToMidi(fr.f0Hz);
    if (std::isnan(pitchEmaMidi_)) {
        pitchEmaMidi_  = midi;
        pitchCurNote_  = (int)std::lround(midi);
        pitchCandNote_ = std::numeric_limits<int>::min();
        pitchCandHold_ = 0;
        return false;
    }
    pitchEmaMidi_  = (1.0 - config_.pitchEmaAlpha) * pitchEmaMidi_ + config_.pitchEmaAlpha * midi;
    const int note = (int)std::lround(pitchEmaMidi_);

    if (std::abs(note - pitchCurNote_) <
        std::max(1, (int)std::lround(config_.pitchChangeSemitones))) {
        pitchCandNote_ = std::numeric_limits<int>::min();
        pitchCandHold_ = 0;
        return false;
    }
    if (note == pitchCandNote_) {
        ++pitchCandHold_;
    } else {
        pitchCandNote_      = note;
        pitchCandHold_      = 1;
        pitchCandStartTSec_ = fr.tSec; // backdate the onset to the change start
    }
    if (pitchCandHold_ >= config_.pitchHoldFrames) {
        pitchOnsetTSec_ = pitchCandStartTSec_;
        pitchCurNote_   = note;
        pitchCandNote_  = std::numeric_limits<int>::min();
        pitchCandHold_  = 0;
        return true;
    }
    return false;
}

float FeatureExtractor::computePitch(const float* frame, float& clarityOut) const {
    // McLeod Pitch Method (NSDF). Computes the normalised square difference over
    // the lag range implied by the pitch band, finds the first "key" maximum, and
    // refines it with parabolic interpolation.
    const int   N  = config_.fftSize;
    const int   minTau = std::max(1, static_cast<int>(config_.sampleRate / config_.pitchMaxHz));
    const int   maxTau = std::min(N - 1, static_cast<int>(config_.sampleRate / config_.pitchMinHz) + 1);
    if (maxTau <= minTau) {
        clarityOut = 0.0f;
        return 0.0f;
    }

    std::vector<float> nsdf(static_cast<std::size_t>(maxTau) + 1, 0.0f);
    for (int tau = minTau; tau <= maxTau; ++tau) {
        double acf = 0.0;
        double m   = 0.0;
        const int lim = N - tau;
        for (int j = 0; j < lim; ++j) {
            const float a = frame[j];
            const float b = frame[j + tau];
            acf += static_cast<double>(a) * b;
            m   += static_cast<double>(a) * a + static_cast<double>(b) * b;
        }
        nsdf[static_cast<std::size_t>(tau)] =
            (m > 0.0) ? static_cast<float>(2.0 * acf / m) : 0.0f;
    }

    // Collect local maxima (key maxima) of NSDF in the lag range.
    float globalMax = 0.0f;
    for (int tau = minTau; tau <= maxTau; ++tau)
        globalMax = std::max(globalMax, nsdf[static_cast<std::size_t>(tau)]);
    if (globalMax <= 0.0f) {
        clarityOut = 0.0f;
        return 0.0f;
    }
    const float keyThreshold = 0.9f * globalMax;

    int bestTau = -1;
    for (int tau = minTau + 1; tau < maxTau; ++tau) {
        const float v = nsdf[static_cast<std::size_t>(tau)];
        if (v > nsdf[static_cast<std::size_t>(tau - 1)] &&
            v >= nsdf[static_cast<std::size_t>(tau + 1)]) {
            if (v >= keyThreshold) {
                bestTau = tau;
                break; // first key maximum -> lowest plausible f0 (fundamental)
            }
        }
    }
    if (bestTau < 0) {
        clarityOut = 0.0f;
        return 0.0f;
    }

    // Parabolic interpolation around bestTau for sub-sample accuracy.
    const float y0 = nsdf[static_cast<std::size_t>(bestTau - 1)];
    const float y1 = nsdf[static_cast<std::size_t>(bestTau)];
    const float y2 = nsdf[static_cast<std::size_t>(bestTau + 1)];
    const float denom = (y0 - 2.0f * y1 + y2);
    float       tauRefined = static_cast<float>(bestTau);
    if (std::abs(denom) > 1e-9f) {
        // Clamp the sub-sample offset to ±0.5; a near-flat peak (denom ~ 0, e.g.
        // under vibrato) would otherwise produce a wild, wrong period.
        float offset = 0.5f * (y0 - y2) / denom;
        offset = std::clamp(offset, -0.5f, 0.5f);
        tauRefined += offset;
    }

    clarityOut = y1;
    return tauRefined > 0.0f ? static_cast<float>(config_.sampleRate / tauRefined) : 0.0f;
}

std::vector<Frame> FeatureExtractor::drainFrames() {
    // Non-destructive: onset evaluation (evaluateOnsets / onsetCursor_ / the trailing
    // mean+peak windows) indexes into frames_, so it must persist across drains. We
    // return only the frames not yet handed out and advance a cursor.
    std::vector<Frame> out(frames_.begin() + static_cast<std::ptrdiff_t>(framesDrainedCursor_),
                           frames_.end());
    framesDrainedCursor_ = frames_.size();
    return out;
}
std::vector<Onset> FeatureExtractor::drainOnsets() { return std::move(onsets_); }

} // namespace vpcore
