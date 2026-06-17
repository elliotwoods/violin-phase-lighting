#include <doctest/doctest.h>

#include "TestKit.h"
#include "vpcore/FeatureExtractor.h"
#include "vpcore/synth/SyntheticGenerator.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace vpcore;
using doctest::Approx;
using vptest::median;

namespace {

std::vector<Onset> runOnsets(const AudioBuffer& audio, const FeatureConfig& cfg) {
    FeatureExtractor fe(cfg);
    fe.process(audio.samples.data(), static_cast<int>(audio.samples.size()));
    fe.finish();
    return fe.drainOnsets();
}

std::vector<Frame> runFrames(const AudioBuffer& audio, const FeatureConfig& cfg) {
    FeatureExtractor fe(cfg);
    fe.process(audio.samples.data(), static_cast<int>(audio.samples.size()));
    fe.finish();
    return fe.drainFrames();
}

} // namespace

TEST_CASE("Onset detector: precision/recall and timing on Tier-1 tones") {
    std::vector<NoteSpec> notes;
    const int   count   = 12;
    const double spacing = 0.4;
    for (int i = 0; i < count; ++i)
        notes.push_back(NoteSpec{0.3 + i * spacing, 67 + (i % 5), 0.3, 100});

    ToneOptions topt;
    const AudioBuffer audio = renderTones(notes, topt);

    const std::vector<Onset> onsets = runOnsets(audio, FeatureConfig{});

    std::vector<double> gt, det;
    for (const auto& n : notes)
        gt.push_back(n.tSec);
    for (const auto& o : onsets)
        det.push_back(o.tSec);

    const vptest::OnsetMatch m = vptest::matchOnsets(gt, det, 0.040);
    CAPTURE(m.detected);
    CAPTURE(m.matched);
    CHECK(m.recall() >= 0.9);
    CHECK(m.precision() >= 0.9);
    CHECK(median(m.timingErrors) < 0.025); // median timing error < 25 ms
}

TEST_CASE("Pitch detector: accurate on a steady tone and under vibrato") {
    auto pitchErrorSemitones = [](int midi, double vibratoCents) {
        std::vector<NoteSpec> notes = {NoteSpec{0.2, midi, 0.6, 100}};
        ToneOptions topt;
        topt.vibratoCents = vibratoCents;
        const AudioBuffer audio = renderTones(notes, topt);
        const std::vector<Frame> frames = runFrames(audio, FeatureConfig{});

        // Sample frames in the steady middle of the note (0.35..0.65 s).
        std::vector<double> errs;
        const double expectedHz = midiToHz(midi);
        for (const auto& f : frames) {
            if (f.tSec < 0.35 || f.tSec > 0.65)
                continue;
            if (f.f0Conf < 0.5f || f.f0Hz <= 0.0f)
                continue;
            const double semis = 12.0 * std::log2(f.f0Hz / expectedHz);
            errs.push_back(std::abs(semis));
        }
        return median(errs);
    };

    CHECK(pitchErrorSemitones(69, 0.0) < 0.2);   // steady A4
    CHECK(pitchErrorSemitones(74, 0.0) < 0.2);   // steady D5
    CHECK(pitchErrorSemitones(69, 30.0) < 0.4);  // ±30 cents vibrato
}

TEST_CASE("Pitch detector tolerates additive noise") {
    std::vector<NoteSpec> notes = {NoteSpec{0.2, 71, 0.6, 100}};
    ToneOptions topt;
    topt.noiseLevel = 0.05; // broadband noise
    const AudioBuffer audio = renderTones(notes, topt);
    const std::vector<Frame> frames = runFrames(audio, FeatureConfig{});

    std::vector<double> errs;
    const double expectedHz = midiToHz(71);
    for (const auto& f : frames) {
        if (f.tSec < 0.35 || f.tSec > 0.65 || f.f0Conf < 0.5f || f.f0Hz <= 0.0f)
            continue;
        errs.push_back(std::abs(12.0 * std::log2(f.f0Hz / expectedHz)));
    }
    CHECK(median(errs) < 0.3);
}
