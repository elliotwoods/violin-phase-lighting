// Standard MIDI File reader. The note/tempo/timing parse is delegated to Craig
// Sapp's midifile library (BSD-2, third_party/midifile) for robustness across the
// SMF zoo (running status, type 0/1, tempo maps, note pairing). The header word
// (format, track count, division) is still read directly so the SMPTE-timebase and
// zero-TPQ guards — and their error messages — behave exactly as before, and the
// reported `format` is the file's true header value (midifile does not expose it).
#include "vpcore/MidiFile.h"

// midifile headers are declaration-light but predate our strict flags; silence any
// stragglers at the include site. The library's own .cpp files build in their own
// target with warnings off (see third_party/CMakeLists.txt).
#if defined(_MSC_VER)
#  pragma warning(push)
#  pragma warning(disable : 4244 4267 4458 4456)
#endif
#include "MidiFile.h" // smf::MidiFile
#if defined(_MSC_VER)
#  pragma warning(pop)
#endif

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace vpcore {

int MidiData::minNote() const {
    int m = -1;
    for (const auto& n : notes)
        if (m < 0 || n.noteNumber < m)
            m = n.noteNumber;
    return m;
}

int MidiData::maxNote() const {
    int m = -1;
    for (const auto& n : notes)
        if (n.noteNumber > m)
            m = n.noteNumber;
    return m;
}

MidiData parseMidi(const std::vector<std::uint8_t>& bytes) {
    // --- Header: read format/track-count/division straight from the bytes so the
    // guards and the reported format match the file authoritatively. ---
    auto be16 = [&](std::size_t i) -> std::uint16_t {
        return static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[i]) << 8) |
                                          bytes[i + 1]);
    };
    if (bytes.size() < 14 || bytes[0] != 'M' || bytes[1] != 'T' || bytes[2] != 'h' ||
        bytes[3] != 'd')
        throw std::runtime_error("MIDI: expected chunk 'MThd'");

    const std::uint16_t format    = be16(8);
    const std::uint16_t numTracks = be16(10);
    const std::uint16_t division  = be16(12);

    if (division & 0x8000u)
        throw std::runtime_error("MIDI: SMPTE timebase not supported");
    const int ticksPerQuarter = division & 0x7FFFu;
    if (ticksPerQuarter == 0)
        throw std::runtime_error("MIDI: zero ticks-per-quarter");

    // --- Events/timing: hand the raw bytes to midifile. ---
    smf::MidiFile mf;
    {
        std::string s(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        std::istringstream in(s, std::ios::binary);
        mf.read(in);
    }
    if (!mf.status())
        throw std::runtime_error("MIDI: malformed file");

    mf.doTimeAnalysis(); // fills MidiEvent::seconds
    mf.linkNotePairs();  // links note-on -> note-off so durations resolve

    MidiData data;
    data.format          = format;
    data.numTracks       = numTracks;
    data.ticksPerQuarter = ticksPerQuarter;

    for (int t = 0; t < mf.getTrackCount(); ++t) {
        const int n = mf.getEventCount(t);
        for (int i = 0; i < n; ++i) {
            const smf::MidiEvent& ev = mf[t][i];
            if (!ev.isNoteOn() || ev.getVelocity() <= 0)
                continue;
            MidiNote note;
            note.tSec        = ev.seconds;
            note.durationSec = ev.isLinked() ? ev.getDurationInSeconds() : 0.0;
            if (note.durationSec < 0.0)
                note.durationSec = 0.0;
            note.noteNumber = ev.getKeyNumber();
            note.velocity   = ev.getVelocity();
            note.channel    = ev.getChannel();
            data.notes.push_back(note);
        }
    }

    std::sort(data.notes.begin(), data.notes.end(),
              [](const MidiNote& a, const MidiNote& b) {
                  if (a.tSec != b.tSec)
                      return a.tSec < b.tSec;
                  return a.noteNumber < b.noteNumber;
              });

    return data;
}

MidiData readMidiFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f)
        throw std::runtime_error("MIDI: cannot open file: " + path);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)),
                                    std::istreambuf_iterator<char>());
    return parseMidi(bytes);
}

} // namespace vpcore
