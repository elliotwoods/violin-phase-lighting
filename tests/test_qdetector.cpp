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

// A single sustained pitch whose amplitude pulses (a detached re-bow on the SAME
// note, the ~8m40s case). The floor between pulses (0.12, ~-18 dB) stays well above
// the gate's release threshold so the gate never closes, and the pitch never
// changes, so neither the gate-edge nor the pitch-change path can segment it: only
// the envelope re-attack path can. Each period is a raised-cosine note bump
// followed by a quiet floor.
AudioBuffer renderSamePitchPulses(int midi, int pulses, double periodSec, double noteSec,
                                  double sampleRate = 48000.0) {
    AudioBuffer a;
    a.sampleRate           = sampleRate;
    const double freq      = midiToHz(midi);
    const double twoPi     = 6.283185307179586;
    const double floorAmp  = 0.12;
    const double peakAmp   = 0.60;
    const double leadSec   = 0.20; // silence before the first stroke (clean gate edge)
    const double total     = leadSec + pulses * periodSec + 0.2;
    const auto   n         = static_cast<std::size_t>(total * sampleRate);
    a.samples.resize(n, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        if (t < leadSec)
            continue; // leading silence
        const double pos = std::fmod(t - leadSec, periodSec);
        double amp       = floorAmp;
        if (pos < noteSec) {
            const double w = 0.5 * (1.0 - std::cos(twoPi * pos / noteSec)); // 0..1..0
            amp            = floorAmp + (peakAmp - floorAmp) * w;
        }
        a.samples[i] = static_cast<float>(amp * std::sin(twoPi * freq * t));
    }
    return a;
}

int countOnsets(const AudioBuffer& audio, const PitchOnsetConfig& cfg) {
    auto det = makeQDetector(cfg);
    det->feed(audio.samples.data(), static_cast<int>(audio.samples.size()));
    det->finish();
    return static_cast<int>(det->drainOnsets().size());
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

TEST_CASE("QDetector: re-attack path segments repeated same-pitch notes") {
    const int pulses = 8;
    const AudioBuffer audio = renderSamePitchPulses(69, pulses, 0.30, 0.18);

    PitchOnsetConfig base = cfgFor(audio);

    // With the re-attack path disabled (riseRatio <= 1) the gate stays open and the
    // pitch never changes, so the detector sees the whole thing as ONE note.
    PitchOnsetConfig off = base;
    off.reattackRiseRatio = 1.0f;
    const int onsetsOff = countOnsets(audio, off);
    CAPTURE(onsetsOff);
    CHECK(onsetsOff <= 2);

    // With it enabled (default), each detached re-bow is segmented.
    const int onsetsOn = countOnsets(audio, base);
    CAPTURE(onsetsOn);
    CHECK(onsetsOn >= pulses - 2);
    CHECK(onsetsOn <= pulses + 3);
    CHECK(onsetsOn > onsetsOff);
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
