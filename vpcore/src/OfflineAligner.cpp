#include "vpcore/OfflineAligner.h"

#include "vpcore/Fft.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace vpcore {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kInf = std::numeric_limits<double>::infinity();

std::vector<float> hann(int n) {
    std::vector<float> w(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
        w[static_cast<std::size_t>(i)] = static_cast<float>(0.5 * (1.0 - std::cos(2.0 * kPi * i / n)));
    return w;
}

} // namespace

std::vector<ChromaOnsetFrame> OfflineAligner::computeFeatures(const AudioBuffer& audio,
                                                              const AlignConfig& config) {
    const int N   = config.fftSize;
    const int hop = config.hopSize;
    const double sr = audio.sampleRate > 0.0 ? audio.sampleRate : config.sampleRate;
    auto fft = makeRealFft(N);
    const std::vector<float> win = hann(N);

    // Precompute the pitch class for each FFT bin.
    const int bins = N / 2 + 1;
    std::vector<int> binPc(static_cast<std::size_t>(bins), -1);
    for (int k = 1; k < bins; ++k) {
        const double f = static_cast<double>(k) * sr / N;
        if (f < 50.0 || f > 5000.0)
            continue;
        const double midi = 69.0 + 12.0 * std::log2(f / 440.0);
        int pc = static_cast<int>(std::lround(midi)) % 12;
        if (pc < 0)
            pc += 12;
        binPc[static_cast<std::size_t>(k)] = pc;
    }

    std::vector<ChromaOnsetFrame> out;
    if (static_cast<int>(audio.samples.size()) < N)
        return out;

    std::vector<float> windowed(static_cast<std::size_t>(N));
    std::vector<float> mag;
    std::vector<float> prevMag;
    for (std::size_t start = 0; start + static_cast<std::size_t>(N) <= audio.samples.size();
         start += static_cast<std::size_t>(hop)) {
        for (int i = 0; i < N; ++i)
            windowed[static_cast<std::size_t>(i)] =
                audio.samples[start + static_cast<std::size_t>(i)] * win[static_cast<std::size_t>(i)];
        fft->magnitude(windowed.data(), mag);

        ChromaOnsetFrame fr;
        fr.tSec = (static_cast<double>(start) + N * 0.5) / sr;
        for (int k = 1; k < bins; ++k) {
            const int pc = binPc[static_cast<std::size_t>(k)];
            if (pc >= 0)
                fr.chroma[static_cast<std::size_t>(pc)] += mag[static_cast<std::size_t>(k)];
        }
        // L2-normalise chroma.
        double norm = 0.0;
        for (float c : fr.chroma)
            norm += static_cast<double>(c) * c;
        norm = std::sqrt(norm);
        if (norm > 1e-9)
            for (auto& c : fr.chroma)
                c = static_cast<float>(c / norm);

        // Spectral flux onset envelope.
        float flux = 0.0f;
        if (!prevMag.empty())
            for (std::size_t k = 0; k < mag.size(); ++k) {
                const float d = mag[k] - prevMag[k];
                if (d > 0.0f)
                    flux += d;
            }
        fr.onset = flux;
        prevMag  = mag;
        out.push_back(fr);
    }

    // Normalise onset envelope to [0,1] across the track.
    float maxOnset = 0.0f;
    for (const auto& fr : out)
        maxOnset = std::max(maxOnset, fr.onset);
    if (maxOnset > 0.0f)
        for (auto& fr : out)
            fr.onset /= maxOnset;

    return out;
}

WarpPath OfflineAligner::align(const AudioBuffer& reference, const AudioBuffer& performance,
                               const AlignConfig& config, std::function<bool(double)> onProgress) {
    if (onProgress && !onProgress(0.02))
        return {};
    const std::vector<ChromaOnsetFrame> R = computeFeatures(reference, config);
    const std::vector<ChromaOnsetFrame> P = computeFeatures(performance, config);
    if (onProgress && !onProgress(0.15))
        return {};

    WarpPath warp;
    const int n = static_cast<int>(R.size());
    const int m = static_cast<int>(P.size());
    if (n == 0 || m == 0)
        return warp;

    const double hopDur = config.hopSize / (reference.sampleRate > 0.0 ? reference.sampleRate
                                                                       : config.sampleRate);
    const int band = config.bandRadiusSec > 0.0
                         ? std::max(1, static_cast<int>(config.bandRadiusSec / hopDur))
                         : std::max(n, m);

    auto cost = [&](int i, int j) -> double {
        double dot = 0.0;
        for (int c = 0; c < 12; ++c)
            dot += static_cast<double>(R[static_cast<std::size_t>(i)].chroma[static_cast<std::size_t>(c)]) *
                   P[static_cast<std::size_t>(j)].chroma[static_cast<std::size_t>(c)];
        const double chromaDist = 1.0 - dot; // both L2-normalised, nonnegative
        const double onsetDist =
            std::abs(R[static_cast<std::size_t>(i)].onset - P[static_cast<std::size_t>(j)].onset);
        return chromaDist + config.onsetWeight * onsetDist;
    };

    // Accumulated cost with a proportional Sakoe-Chiba band around the diagonal.
    std::vector<std::vector<double>> D(static_cast<std::size_t>(n),
                                       std::vector<double>(static_cast<std::size_t>(m), kInf));
    auto jCenter = [&](int i) {
        return (n > 1) ? static_cast<int>(std::lround(static_cast<double>(i) * (m - 1) / (n - 1))) : 0;
    };

    for (int i = 0; i < n; ++i) {
        if (onProgress && (i % 64 == 0) &&
            !onProgress(0.15 + 0.8 * static_cast<double>(i) / static_cast<double>(n)))
            return {};
        const int c   = jCenter(i);
        const int jlo = std::max(0, c - band);
        const int jhi = std::min(m - 1, c + band);
        for (int j = jlo; j <= jhi; ++j) {
            const double local = cost(i, j);
            if (i == 0 && j == 0) {
                D[0][0] = local;
                continue;
            }
            double best = kInf;
            if (i > 0)
                best = std::min(best, D[static_cast<std::size_t>(i - 1)][static_cast<std::size_t>(j)]);
            if (j > 0)
                best = std::min(best, D[static_cast<std::size_t>(i)][static_cast<std::size_t>(j - 1)]);
            if (i > 0 && j > 0)
                best = std::min(best, D[static_cast<std::size_t>(i - 1)][static_cast<std::size_t>(j - 1)]);
            if (best == kInf)
                best = (i == 0 || j == 0) ? 0.0 : kInf; // band edge fallback
            D[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] = local + best;
        }
    }

    // Backtrack from (n-1, m-1).
    int i = n - 1, j = m - 1;
    std::vector<WarpAnchor> rev;
    while (i > 0 || j > 0) {
        rev.push_back({R[static_cast<std::size_t>(i)].tSec, P[static_cast<std::size_t>(j)].tSec});
        const double diag = (i > 0 && j > 0) ? D[static_cast<std::size_t>(i - 1)][static_cast<std::size_t>(j - 1)] : kInf;
        const double up   = (i > 0) ? D[static_cast<std::size_t>(i - 1)][static_cast<std::size_t>(j)] : kInf;
        const double left = (j > 0) ? D[static_cast<std::size_t>(i)][static_cast<std::size_t>(j - 1)] : kInf;
        if (diag <= up && diag <= left) {
            --i;
            --j;
        } else if (up <= left) {
            --i;
        } else {
            --j;
        }
    }
    rev.push_back({R[0].tSec, P[0].tSec});

    for (auto it = rev.rbegin(); it != rev.rend(); ++it)
        warp.addAnchor(it->refTime, it->perfTime);
    warp.finalize();
    return warp;
}

std::vector<LightCue> bakeCues(const std::vector<LightCue>& refCues, const WarpPath& warp) {
    std::vector<LightCue> baked;
    baked.reserve(refCues.size());
    for (const auto& c : refCues) {
        LightCue b = c;
        const double start = warp.refToPerf(c.refTimeSec);
        const double end   = warp.refToPerf(c.refTimeSec + c.durationSec);
        b.refTimeSec  = start;
        b.durationSec = std::max(0.0, end - start);
        baked.push_back(b);
    }
    return baked;
}

} // namespace vpcore
