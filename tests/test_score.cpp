#include <doctest/doctest.h>

#include "vpcore/Manifest.h"
#include "vpcore/Score.h"

#include <string>

using namespace vpcore;

TEST_CASE("Cue association: nearest note within tolerance, no-cue, chord, orphan") {
    // Notes at 0.0, 1.0, 2.0 (pitches 61,62,63).
    std::vector<Note> notes = {
        {0.0, 61, 0.5},
        {1.0, 62, 0.5},
        {2.0, 63, 0.5},
    };
    // Cues:
    //  - 0.005  -> within 15ms of note 0 (single)
    //  - 1.000  -> exact on note 1
    //  - 1.010  -> within 15ms of note 1 (so note 1 has a chord of 2 lights)
    //  - 2.500  -> 500ms from any note -> orphan
    std::vector<LightCue> cues = {
        {0.005, 10, 100, 0.1},
        {1.000, 20, 100, 0.1},
        {1.010, 21, 100, 0.1},
        {2.500, 30, 100, 0.1},
    };

    Score s = Score::fromLists(notes, cues, 0.015);

    CHECK(s.notes().size() == 3);
    CHECK(s.lightCues().size() == 4);

    // Note 0: single cue (the one at 0.005).
    REQUIRE(s.cuesForNote(0).size() == 1);
    CHECK(s.lightCues()[s.cuesForNote(0)[0]].lightId == 10);

    // Note 1: chord of two cues (1.000 and 1.010).
    CHECK(s.cuesForNote(1).size() == 2);

    // Note 2: no cue.
    CHECK(s.cuesForNote(2).empty());

    // The 2.500 cue matched nothing within tolerance -> orphan.
    REQUIRE(s.orphanCues().size() == 1);
    CHECK(s.lightCues()[s.orphanCues()[0]].lightId == 30);
}

TEST_CASE("pitchSequence mirrors the note pitches in order") {
    std::vector<Note> notes = {{0.0, 61, 0.1}, {0.5, 76, 0.1}, {1.0, 61, 0.1}};
    Score s = Score::fromLists(notes, {}, 0.015);
    REQUIRE(s.pitchSequence().size() == 3);
    CHECK(s.pitchSequence()[0] == 61);
    CHECK(s.pitchSequence()[1] == 76);
    CHECK(s.pitchSequence()[2] == 61);
}

TEST_CASE("Tolerance boundary: a cue just outside tolerance is an orphan") {
    std::vector<Note> notes = {{0.0, 61, 0.1}};
    std::vector<LightCue> cues = {{0.016, 10, 100, 0.1}}; // 16ms > 15ms
    Score s = Score::fromLists(notes, cues, 0.015);
    CHECK(s.cuesForNote(0).empty());
    CHECK(s.orphanCues().size() == 1);
}

TEST_CASE("Empty score: all cues are orphans") {
    std::vector<LightCue> cues = {{0.0, 1, 100, 0.1}, {1.0, 2, 100, 0.1}};
    Score s = Score::fromLists({}, cues, 0.015);
    CHECK(s.orphanCues().size() == 2);
}

// --- Full manifest -> Score pipeline on the real corpus (pairing validation) ---

TEST_CASE("Manifest builds all violins; pairing validates; cues associate on real data") {
    const std::string manifestPath = std::string(VP_CORPUS_DIR) + "/data/manifest.json";
    Manifest m = Manifest::loadFromJson(manifestPath);
    REQUIRE(m.violins.size() == 4);

    for (const auto& entry : m.violins) {
        CAPTURE(entry.violinId);
        Score s = Score::build(entry, m);

        // The declared light-id range must match the file (else the pairing is wrong).
        CHECK(s.validationWarnings().empty());

        CHECK(s.notes().size() > 0);
        CHECK(s.lightCues().size() > 0);
        CHECK(static_cast<int>(s.pitchSequence().size()) == static_cast<int>(s.notes().size()));

        // Most lighting cues should attach to a note within 15ms on the reference
        // timeline; a sane association keeps orphans a small minority. This is the
        // empirical confirmation that cues are time-coincident with notes.
        const double orphanRatio =
            static_cast<double>(s.orphanCues().size()) / static_cast<double>(s.lightCues().size());
        CHECK(orphanRatio < 0.5);
    }
}
