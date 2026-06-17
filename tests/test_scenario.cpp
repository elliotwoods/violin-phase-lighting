#include <doctest/doctest.h>

#include "vpcore/synth/Scenario.h"
#include "vpcore/synth/SyntheticGenerator.h"
#include "vpcore/synth/WarpModel.h"

#include <vector>

using namespace vpcore;
using doctest::Approx;

namespace {
std::vector<Note> simpleNotes(int n) {
    std::vector<Note> notes;
    for (int i = 0; i < n; ++i)
        notes.push_back(Note{0.2 + i * 0.25, 67 + (i % 5), 0.2});
    return notes;
}
} // namespace

TEST_CASE("Clean onset stream maps every note through the warp in order") {
    const std::vector<Note> notes = simpleNotes(20);
    WarpModel model(WarpParams{1.1, 0.0, 30.0, {}}, notes.back().refTimeSec + 0.5);
    const std::vector<DetectedOnset> stream = buildOnsetStream(notes, model.groundTruth());

    REQUIRE(stream.size() == notes.size());
    for (std::size_t i = 0; i < stream.size(); ++i) {
        CHECK(stream[i].trueIndex == static_cast<int>(i));
        CHECK(stream[i].tSec == Approx(model.refToPerf(notes[i].refTimeSec)));
        CHECK(stream[i].f0Hz == Approx(static_cast<float>(midiToHz(notes[i].pitchMidi))));
    }
}

TEST_CASE("Adversary drops, inserts, and corrupts pitches deterministically") {
    const std::vector<Note> notes = simpleNotes(100);
    WarpModel model(WarpParams{1.0, 0.0, 30.0, {}}, notes.back().refTimeSec + 0.5);
    const std::vector<DetectedOnset> clean = buildOnsetStream(notes, model.groundTruth());

    AdversaryParams ap;
    ap.dropProb       = 0.1;
    ap.insertProb     = 0.1;
    ap.pitchErrorProb = 0.1;
    ap.jitterSec      = 0.005;
    ap.seed           = 42;

    const std::vector<DetectedOnset> a = perturb(clean, ap);
    const std::vector<DetectedOnset> b = perturb(clean, ap);

    // Deterministic for a fixed seed.
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].tSec == Approx(b[i].tSec));
        CHECK(a[i].trueIndex == b[i].trueIndex);
    }

    // Some onsets dropped, some inserted (trueIndex == -1 present).
    int inserts = 0, reals = 0;
    for (const auto& d : a) {
        if (d.trueIndex < 0)
            ++inserts;
        else
            ++reals;
    }
    CHECK(reals < static_cast<int>(notes.size())); // some were dropped
    CHECK(inserts > 0);                            // some were inserted

    // Output stays time-sorted.
    for (std::size_t i = 1; i < a.size(); ++i)
        CHECK(a[i].tSec >= a[i - 1].tSec);
}
