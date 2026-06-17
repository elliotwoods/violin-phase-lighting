#include "vpcore/synth/SyntheticGenerator.h"

#include <algorithm>
#include <cmath>
#include <random>

namespace vpcore {
namespace {
constexpr double kPi = 3.14159265358979323846;
} // namespace

double midiToHz(double midi) { return 440.0 * std::pow(2.0, (midi - 69.0) / 12.0); }

AudioBuffer renderTones(const std::vector<NoteSpec>& notes, const ToneOptions& opt) {
    AudioBuffer buf;
    buf.sampleRate = opt.sampleRate;

    double endSec = opt.tailSec;
    for (const auto& n : notes)
        endSec = std::max(endSec, n.tSec + n.durationSec + opt.releaseSec + opt.tailSec);
    const std::size_t total = static_cast<std::size_t>(std::ceil(endSec * opt.sampleRate)) + 1;
    buf.samples.assign(total, 0.0f);

    std::mt19937 rng(opt.seed);
    std::normal_distribution<float> noise(0.0f, 1.0f);

    for (const auto& n : notes) {
        const double f0    = midiToHz(n.pitchMidi);
        const double amp   = std::clamp(n.velocity, 1, 127) / 127.0;
        const std::size_t startS = static_cast<std::size_t>(std::llround(n.tSec * opt.sampleRate));
        const double durTotal = n.durationSec + opt.releaseSec;
        const std::size_t lenS = static_cast<std::size_t>(std::llround(durTotal * opt.sampleRate));

        // Integrate phase from instantaneous frequency so vibrato is true FM (using
        // f(t)*t as phase would be a chirp, biasing the detected pitch).
        double phase = 0.0;
        for (std::size_t i = 0; i < lenS; ++i) {
            const std::size_t idx = startS + i;
            if (idx >= buf.samples.size())
                break;
            const double t = static_cast<double>(i) / opt.sampleRate;

            // ADSR-ish amplitude envelope (linear attack, hold, linear release).
            double env = 1.0;
            if (t < opt.attackSec)
                env = t / opt.attackSec;
            else if (t > n.durationSec)
                env = std::max(0.0, 1.0 - (t - n.durationSec) / opt.releaseSec);

            double f = f0;
            if (opt.vibratoCents > 0.0)
                f *= std::pow(2.0, (opt.vibratoCents / 1200.0) *
                                       std::sin(2.0 * kPi * opt.vibratoHz * t));

            double s = 0.0;
            for (int h = 1; h <= opt.harmonics; ++h)
                s += (1.0 / h) * std::sin(h * phase);
            buf.samples[idx] += static_cast<float>(amp * env * s);

            phase += 2.0 * kPi * f / opt.sampleRate;
        }
    }

    if (opt.noiseLevel > 0.0)
        for (auto& s : buf.samples)
            s += static_cast<float>(opt.noiseLevel) * noise(rng);

    // Normalise to avoid clipping while keeping deterministic scaling.
    float peak = 0.0f;
    for (float s : buf.samples)
        peak = std::max(peak, std::abs(s));
    if (peak > 1e-6f) {
        const float g = 0.9f / peak;
        for (auto& s : buf.samples)
            s *= g;
    }
    return buf;
}

AudioBuffer warpAudio(const AudioBuffer& reference, const WarpPath& warp,
                      const WarpAudioOptions& opt) {
    AudioBuffer out;
    out.sampleRate = reference.sampleRate;
    if (reference.samples.empty() || warp.empty())
        return out;

    const double sr = reference.sampleRate;
    const int    W  = opt.windowSize;
    const int    Hs = W / 2; // 50% overlap -> Hann sums to unity
    const double refDur  = static_cast<double>(reference.samples.size()) / sr;
    const double perfDur = warp.refToPerf(refDur);
    const std::size_t outLen = static_cast<std::size_t>(std::ceil(perfDur * sr)) + static_cast<std::size_t>(W);
    out.samples.assign(outLen, 0.0f);

    std::vector<float> hann(static_cast<std::size_t>(W));
    for (int i = 0; i < W; ++i)
        hann[static_cast<std::size_t>(i)] = static_cast<float>(0.5 * (1.0 - std::cos(2.0 * kPi * i / W)));

    const auto& ref = reference.samples;
    for (std::size_t synthPos = 0; synthPos + static_cast<std::size_t>(W) <= out.samples.size();
         synthPos += static_cast<std::size_t>(Hs)) {
        const double synthTime = static_cast<double>(synthPos + static_cast<std::size_t>(W) / 2) / sr;
        const double refTime   = warp.perfToRef(synthTime);
        const long   center    = static_cast<long>(std::llround(refTime * sr));
        const long   grainStart = center - W / 2;
        for (int i = 0; i < W; ++i) {
            const long ri = grainStart + i;
            if (ri < 0 || ri >= static_cast<long>(ref.size()))
                continue;
            out.samples[synthPos + static_cast<std::size_t>(i)] +=
                ref[static_cast<std::size_t>(ri)] * hann[static_cast<std::size_t>(i)];
        }
    }
    return out;
}

std::vector<NoteSpec> warpNotes(const std::vector<Note>& refNotes, const WarpPath& warp) {
    std::vector<NoteSpec> out;
    out.reserve(refNotes.size());
    for (const auto& n : refNotes) {
        const double start = warp.refToPerf(n.refTimeSec);
        const double end   = warp.refToPerf(n.refTimeSec + n.durationSec);
        out.push_back(NoteSpec{start, n.pitchMidi, std::max(0.0, end - start), 100});
    }
    return out;
}

} // namespace vpcore
