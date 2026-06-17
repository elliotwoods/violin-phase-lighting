#include <doctest/doctest.h>

#include "vpcore/MidiFile.h"

#include <cstdint>
#include <string>
#include <vector>

using namespace vpcore;
using doctest::Approx;

namespace {
std::string corpus(const std::string& rel) { return std::string(VP_CORPUS_DIR) + "/" + rel; }
} // namespace

TEST_CASE("Parses a hand-built Format-0 file with a tempo change") {
    // TPQ 96, one tempo meta = 1,000,000 us/quarter (60 bpm) -> 1 quarter = 1.0s.
    // Two quarter-note notes: 60 at tick 0..96, 62 at tick 96..192.
    std::vector<std::uint8_t> b = {
        'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96,
        'M', 'T', 'r', 'k', 0, 0, 0, 27,
        0x00, 0xFF, 0x51, 0x03, 0x0F, 0x42, 0x40, // tempo 1,000,000 us
        0x00, 0x90, 0x3C, 0x64,                   // note on 60
        0x60, 0x80, 0x3C, 0x00,                   // note off 60 (delta 96)
        0x00, 0x90, 0x3E, 0x64,                   // note on 62
        0x60, 0x80, 0x3E, 0x00,                   // note off 62
        0x00, 0xFF, 0x2F, 0x00                    // end of track
    };

    const MidiData d = parseMidi(b);
    CHECK(d.format == 0);
    CHECK(d.numTracks == 1);
    CHECK(d.ticksPerQuarter == 96);
    REQUIRE(d.notes.size() == 2);

    CHECK(d.notes[0].noteNumber == 60);
    CHECK(d.notes[0].velocity == 100);
    CHECK(d.notes[0].tSec == Approx(0.0));
    CHECK(d.notes[0].durationSec == Approx(1.0));

    CHECK(d.notes[1].noteNumber == 62);
    CHECK(d.notes[1].tSec == Approx(1.0));
    CHECK(d.notes[1].durationSec == Approx(1.0));

    CHECK(d.minNote() == 60);
    CHECK(d.maxNote() == 62);
}

TEST_CASE("Note-on with velocity 0 acts as note-off") {
    std::vector<std::uint8_t> b = {
        'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96,
        'M', 'T', 'r', 'k', 0, 0, 0, 12,
        0x00, 0x90, 0x40, 0x64, // note on 64
        0x60, 0x90, 0x40, 0x00, // note on 64 vel 0 == off (delta 96)
        0x00, 0xFF, 0x2F, 0x00  // end of track
    };
    const MidiData d = parseMidi(b);
    REQUIRE(d.notes.size() == 1);
    CHECK(d.notes[0].noteNumber == 64);
    CHECK(d.notes[0].durationSec == Approx(0.5)); // default tempo 120bpm, 1 quarter
}

// --- Real corpus characterisation (confirms the manifest pairing on real data) ---

TEST_CASE("Corpus note-MIDI files parse with expected pitch ranges") {
    // All four note tracks share the same playable pitch range [61,76] (16
    // semitones, C#2..E5) per our parser.
    SUBCASE("Solo violin") {
        const MidiData d = readMidiFile(corpus("Source MIDI/MIDI Solo Violin track .mid"));
        CHECK(d.ticksPerQuarter == 96);
        CHECK(d.notes.size() > 0);
        CHECK(d.minNote() == 61);
        CHECK(d.maxNote() == 76);
    }
    SUBCASE("Violin 1 loop") {
        const MidiData d = readMidiFile(corpus("Source MIDI/MIDI Violin 1 track loop .mid"));
        CHECK(d.minNote() == 61);
        CHECK(d.maxNote() == 76);
    }
}

TEST_CASE("Corpus lighting-MIDI files parse with expected light-id ranges") {
    SUBCASE("Violin 4 staircase is 24 contiguous lanes 48..71") {
        const MidiData d = readMidiFile(corpus("Lighting/Violin 4 (24-lane staircase).mid"));
        CHECK(d.minNote() == 48);
        CHECK(d.maxNote() == 71);
    }
    SUBCASE("Violin 3 lighting") {
        const MidiData d = readMidiFile(corpus("Lighting/MIDI Violin 3 loop .mid"));
        CHECK(d.minNote() == 48);
        CHECK(d.maxNote() == 71);
    }
}
