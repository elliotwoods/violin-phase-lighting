#include "vpcore/synth/Scenario.h"

#include "vpcore/synth/SyntheticGenerator.h"

#include <algorithm>
#include <cmath>
#include <random>

namespace vpcore {

std::vector<DetectedOnset> buildOnsetStream(const std::vector<Note>& refNotes,
                                            const WarpPath& warp) {
    std::vector<DetectedOnset> out;
    out.reserve(refNotes.size());
    for (int i = 0; i < static_cast<int>(refNotes.size()); ++i) {
        DetectedOnset d;
        d.tSec      = warp.refToPerf(refNotes[static_cast<std::size_t>(i)].refTimeSec);
        d.f0Hz      = static_cast<float>(midiToHz(refNotes[static_cast<std::size_t>(i)].pitchMidi));
        d.f0Conf    = 1.0f;
        d.trueIndex = i;
        out.push_back(d);
    }
    std::sort(out.begin(), out.end(),
              [](const DetectedOnset& a, const DetectedOnset& b) { return a.tSec < b.tSec; });
    return out;
}

std::vector<DetectedOnset> perturb(const std::vector<DetectedOnset>& clean,
                                   const AdversaryParams& params) {
    std::mt19937 rng(params.seed);
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    std::normal_distribution<double>       jitter(0.0, std::max(0.0, params.jitterSec));
    std::uniform_int_distribution<int>     semis(-3, 3);

    std::vector<DetectedOnset> out;
    out.reserve(clean.size());
    for (const auto& src : clean) {
        if (params.dropProb > 0.0 && uni(rng) < params.dropProb)
            continue; // dropped onset

        DetectedOnset d = src;
        if (params.jitterSec > 0.0)
            d.tSec += jitter(rng);

        if (params.pitchErrorProb > 0.0 && uni(rng) < params.pitchErrorProb) {
            int off = semis(rng);
            if (off == 0)
                off = 1;
            const double midi = 69.0 + 12.0 * std::log2(d.f0Hz / 440.0) + off;
            d.f0Hz   = static_cast<float>(midiToHz(midi));
            d.f0Conf = 0.5f;
        }
        out.push_back(d);

        if (params.insertProb > 0.0 && uni(rng) < params.insertProb) {
            // Spurious onset shortly after, with an arbitrary pitch.
            DetectedOnset ins;
            ins.tSec      = d.tSec + 0.02 + 0.03 * uni(rng);
            ins.f0Hz      = static_cast<float>(midiToHz(60 + (rng() % 16)));
            ins.f0Conf    = 0.6f;
            ins.trueIndex = -1;
            out.push_back(ins);
        }
    }
    std::sort(out.begin(), out.end(),
              [](const DetectedOnset& a, const DetectedOnset& b) { return a.tSec < b.tSec; });
    return out;
}

} // namespace vpcore
