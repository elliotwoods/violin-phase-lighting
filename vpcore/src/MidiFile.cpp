#include "vpcore/MidiFile.h"

#include <algorithm>
#include <fstream>
#include <limits>
#include <map>
#include <stdexcept>

namespace vpcore {
namespace {

// Sequential big-endian reader over a byte buffer with bounds checking.
class ByteReader {
public:
    explicit ByteReader(const std::vector<std::uint8_t>& b) : b_(b) {}

    std::size_t pos() const { return pos_; }
    bool        atEnd() const { return pos_ >= b_.size(); }

    std::uint8_t u8() {
        require(1);
        return b_[pos_++];
    }
    std::uint16_t u16() {
        std::uint16_t v = static_cast<std::uint16_t>(u8()) << 8;
        v |= u8();
        return v;
    }
    std::uint32_t u32() {
        std::uint32_t v = static_cast<std::uint32_t>(u8()) << 24;
        v |= static_cast<std::uint32_t>(u8()) << 16;
        v |= static_cast<std::uint32_t>(u8()) << 8;
        v |= u8();
        return v;
    }

    // Variable-length quantity per the SMF spec.
    std::uint32_t vlq() {
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const std::uint8_t c = u8();
            value = (value << 7) | (c & 0x7Fu);
            if ((c & 0x80u) == 0)
                return value;
        }
        return value;
    }

    void expect(const char* tag) {
        require(4);
        for (int i = 0; i < 4; ++i) {
            if (b_[pos_ + static_cast<std::size_t>(i)] != static_cast<std::uint8_t>(tag[i]))
                throw std::runtime_error(std::string("MIDI: expected chunk '") + tag + "'");
        }
        pos_ += 4;
    }

    void skip(std::size_t n) {
        require(n);
        pos_ += n;
    }

private:
    void require(std::size_t n) const {
        if (pos_ + n > b_.size())
            throw std::runtime_error("MIDI: unexpected end of data");
    }

    const std::vector<std::uint8_t>& b_;
    std::size_t                      pos_ = 0;
};

// A tempo change: at `tick`, microseconds-per-quarter becomes `usPerQuarter`.
struct TempoEvent {
    std::uint32_t tick         = 0;
    std::uint32_t usPerQuarter = 500000; // default 120 bpm
};

// An open note-on awaiting its note-off, keyed by (channel, note).
struct PendingKey {
    int channel;
    int note;
    bool operator<(const PendingKey& o) const {
        return channel != o.channel ? channel < o.channel : note < o.note;
    }
};

} // namespace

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
    ByteReader r(bytes);
    r.expect("MThd");
    const std::uint32_t headerLen = r.u32();
    const std::uint16_t format    = r.u16();
    const std::uint16_t numTracks = r.u16();
    const std::uint16_t division  = r.u16();
    // Header may carry extra bytes in theory; honour the declared length.
    if (headerLen > 6)
        r.skip(headerLen - 6);

    if (division & 0x8000u)
        throw std::runtime_error("MIDI: SMPTE timebase not supported");
    const int ticksPerQuarter = division & 0x7FFFu;
    if (ticksPerQuarter == 0)
        throw std::runtime_error("MIDI: zero ticks-per-quarter");

    MidiData data;
    data.format          = format;
    data.numTracks       = numTracks;
    data.ticksPerQuarter = ticksPerQuarter;

    // First pass collects, per track, the absolute-tick note-on/off events plus a
    // global tempo map. We resolve ticks->seconds after the tempo map is complete.
    struct RawNote {
        std::uint32_t onTick;
        std::uint32_t offTick;
        int           note;
        int           velocity;
        int           channel;
    };
    std::vector<RawNote> rawNotes;
    std::vector<TempoEvent> tempos;

    for (int t = 0; t < numTracks; ++t) {
        r.expect("MTrk");
        const std::uint32_t trackLen = r.u32();
        const std::size_t   trackEnd = r.pos() + trackLen;

        std::uint32_t        tick           = 0;
        std::uint8_t         runningStatus  = 0;
        std::map<PendingKey, RawNote> pending;

        while (r.pos() < trackEnd) {
            tick += r.vlq();
            std::uint8_t status = bytes[r.pos()];
            if (status & 0x80u) {
                r.u8();
                runningStatus = status;
            } else {
                status = runningStatus; // running status: reuse last
            }

            const std::uint8_t type    = status & 0xF0u;
            const int          channel = status & 0x0Fu;

            if (status == 0xFFu) {
                // Meta event.
                const std::uint8_t metaType = r.u8();
                const std::uint32_t len     = r.vlq();
                if (metaType == 0x51u && len == 3) {
                    std::uint32_t us = static_cast<std::uint32_t>(r.u8()) << 16;
                    us |= static_cast<std::uint32_t>(r.u8()) << 8;
                    us |= r.u8();
                    tempos.push_back({tick, us});
                } else {
                    r.skip(len);
                }
            } else if (status == 0xF0u || status == 0xF7u) {
                // SysEx — skip payload.
                const std::uint32_t len = r.vlq();
                r.skip(len);
            } else if (type == 0x90u || type == 0x80u) {
                const int note = r.u8();
                const int vel  = r.u8();
                const PendingKey key{channel, note};
                const bool isOn = (type == 0x90u) && (vel > 0);
                if (isOn) {
                    // A new note-on while one is open: close the previous first.
                    auto it = pending.find(key);
                    if (it != pending.end()) {
                        it->second.offTick = tick;
                        rawNotes.push_back(it->second);
                        pending.erase(it);
                    }
                    pending[key] = RawNote{tick, tick, note, vel, channel};
                } else {
                    auto it = pending.find(key);
                    if (it != pending.end()) {
                        it->second.offTick = tick;
                        rawNotes.push_back(it->second);
                        pending.erase(it);
                    }
                }
            } else if (type == 0xC0u || type == 0xD0u) {
                r.u8(); // one data byte
            } else if (type == 0xA0u || type == 0xB0u || type == 0xE0u) {
                r.u8();
                r.u8(); // two data bytes
            } else {
                // Unknown/realtime byte — best effort: stop this track.
                break;
            }
        }

        // Close any notes still held at end of track.
        for (auto& kv : pending) {
            kv.second.offTick = tick;
            rawNotes.push_back(kv.second);
        }

        // Ensure we are aligned to the declared track end (tolerate trailing junk).
        if (r.pos() < trackEnd)
            r.skip(trackEnd - r.pos());
    }

    // Build a tick->seconds function from the tempo map.
    std::sort(tempos.begin(), tempos.end(),
              [](const TempoEvent& a, const TempoEvent& b) { return a.tick < b.tick; });
    if (tempos.empty() || tempos.front().tick != 0)
        tempos.insert(tempos.begin(), TempoEvent{0, 500000});

    // Each tempo segment i runs from tempos[i].tick until tempos[i+1].tick (or
    // infinity for the last). Accumulate elapsed seconds up to targetTick.
    const double tpq = static_cast<double>(ticksPerQuarter);
    auto tickToSec = [&](std::uint32_t targetTick) -> double {
        double seconds = 0.0;
        for (std::size_t i = 0; i < tempos.size(); ++i) {
            const std::uint32_t segStart = tempos[i].tick;
            if (targetTick <= segStart)
                break;
            const std::uint32_t segEnd =
                (i + 1 < tempos.size()) ? tempos[i + 1].tick
                                        : std::numeric_limits<std::uint32_t>::max();
            const std::uint32_t spanEnd = std::min(targetTick, segEnd);
            const std::uint32_t dt      = spanEnd - segStart;
            seconds += (static_cast<double>(dt) / tpq) *
                       (tempos[i].usPerQuarter / 1'000'000.0);
            if (targetTick <= segEnd)
                break;
        }
        return seconds;
    };

    data.notes.reserve(rawNotes.size());
    for (const auto& rn : rawNotes) {
        MidiNote n;
        n.tSec        = tickToSec(rn.onTick);
        n.durationSec = tickToSec(rn.offTick) - n.tSec;
        if (n.durationSec < 0.0)
            n.durationSec = 0.0;
        n.noteNumber = rn.note;
        n.velocity   = rn.velocity;
        n.channel    = rn.channel;
        data.notes.push_back(n);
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
