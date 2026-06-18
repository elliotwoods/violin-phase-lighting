// Validates the Cycfi Q backed detector (IPitchOnsetDetector / makeQDetector) on
// Tier-1 synthetic tones with known ground truth — the same property-based bars the
// hand-rolled FeatureExtractor is held to (test_features.cpp), proving the Q live
// path before it is trusted in the runtime pipeline.
#include <doctest/doctest.h>

#include "TestKit.h"
#include "vpcore/IPitchOnsetDetector.h"
#include "vpcore/synth/SyntheticGenerator.h"

#include <cmath>
#include <vector>

using namespace vpcore;
using vptest::median;

namespace {

PitchOnsetConfig cfgFor(const AudioBuffer& audio) {
    PitchOnsetConfig c;
    c.sampleRate = audio.sampleRate;
    return c;
}

std::vector<Onset> runOnsets(const AudioBuffer& audio) {
    auto det = makeQDetector(cfgFor(audio));
    det->feed(audio.samples.data(), static_cast<int>(audio.samples.size()));
    det->finish();
    return det->drainOnsets();
}

std::vector<Frame> runFrames(const AudioBuffer& audio) {
    auto det = makeQDetector(cfgFor(audio));
    det->feed(audio.samples.data(), static_cast<int>(audio.samples.size()));
    det->finish();
    return det->drainFrames();
}

} // namespace

TEST_CASE("QDetector: onset precision/recall and timing on Tier-1 tones") {
    std::vector<NoteSpec> notes;
    const int    count   = 12;
    const double spacing = 0.4;
    for (int i = 0; i < count; ++i)
        notes.push_back(NoteSpec{0.3 + i * spacing, 67 + (i % 5), 0.3, 100});

    const AudioBuffer audio = renderTones(notes, ToneOptions{});
    const std::vector<Onset> onsets = runOnsets(audio);

    std::vector<double> gt, det;
    for (const auto& n : notes)
        gt.push_back(n.tSec);
    for (const auto& o : onsets)
        det.push_back(o.tSec);

    // 60 ms match window: Q's envelope gate lags the true attack a little more than
    // the STFT flux path, but well within a musical note cell.
    const vptest::OnsetMatch m = vptest::matchOnsets(gt, det, 0.060);
    CAPTURE(m.detected);
    CAPTURE(m.matched);
    CAPTURE(median(m.timingErrors));
    CHECK(m.recall() >= 0.9);
    CHECK(m.precision() >= 0.9);
    CHECK(median(m.timingErrors) < 0.040); // median onset timing error < 40 ms
}

TEST_CASE("QDetector: accurate pitch on a steady tone and under vibrato") {
    auto pitchErrorSemitones = [](int midi, double vibratoCents) {
        std::vector<NoteSpec> notes = {NoteSpec{0.2, midi, 0.6, 100}};
        ToneOptions topt;
        topt.vibratoCents = vibratoCents;
        const AudioBuffer audio = renderTones(notes, topt);
        const std::vector<Frame> frames = runFrames(audio);

        std::vector<double> errs;
        const double expectedHz = midiToHz(midi);
        for (const auto& f : frames) {
            if (f.tSec < 0.35 || f.tSec > 0.65)
                continue;
            if (f.f0Conf < 0.5f || f.f0Hz <= 0.0f)
                continue;
            errs.push_back(std::abs(12.0 * std::log2(f.f0Hz / expectedHz)));
        }
        return median(errs);
    };

    CHECK(pitchErrorSemitones(69, 0.0) < 0.2);   // steady A4
    CHECK(pitchErrorSemitones(74, 0.0) < 0.2);   // steady D5
    CHECK(pitchErrorSemitones(69, 30.0) < 0.4);  // +/-30 cents vibrato
}

TEST_CASE("QDetector: pitch tolerates additive noise") {
    std::vector<NoteSpec> notes = {NoteSpec{0.2, 71, 0.6, 100}};
    ToneOptions topt;
    topt.noiseLevel = 0.05;
    const AudioBuffer audio = renderTones(notes, topt);
    const std::vector<Frame> frames = runFrames(audio);

    std::vector<double> errs;
    const double expectedHz = midiToHz(71);
    for (const auto& f : frames) {
        if (f.tSec < 0.35 || f.tSec > 0.65 || f.f0Conf < 0.5f || f.f0Hz <= 0.0f)
            continue;
        errs.push_back(std::abs(12.0 * std::log2(f.f0Hz / expectedHz)));
    }
    CHECK(median(errs) < 0.3);
}
