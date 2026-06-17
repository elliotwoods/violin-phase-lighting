// Minimal Standard MIDI File reader (formats 0 and 1, metrical timebase). The
// corpus is Format-0 / single-track / 96 TPQ, but we parse the general case and
// build a tempo map so tick->seconds is correct even if tempo changes.
//
// Rolled by hand on purpose (spec §10): the parse is small and a dependency would
// leak into the public surface and risk a non-permissive license.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vpcore {

// A raw note extracted from a track: note-on paired with its matching note-off
// (or note-on velocity 0). Times are in seconds, resolved through the tempo map.
struct MidiNote {
    double tSec        = 0.0;
    double durationSec = 0.0;
    int    noteNumber  = 0;
    int    velocity    = 0; // velocity of the note-on
    int    channel     = 0;
};

struct MidiData {
    int    format         = 0;
    int    numTracks      = 0;
    int    ticksPerQuarter = 0;
    // All notes from all tracks, sorted by onset time then note number.
    std::vector<MidiNote> notes;

    // Convenience: inclusive [min,max] note-number range across notes, or {-1,-1}
    // when there are no notes.
    int minNote() const;
    int maxNote() const;
};

// Reads and decodes an SMF. Throws std::runtime_error on malformed input or if the
// file uses an SMPTE timebase (not used by this corpus).
MidiData readMidiFile(const std::string& path);

// Decodes from an in-memory buffer (used by tests and by readMidiFile).
MidiData parseMidi(const std::vector<std::uint8_t>& bytes);

} // namespace vpcore
