#include "vpcore/Score.h"

#include "vpcore/MidiFile.h"

#include <algorithm>
#include <cmath>

namespace vpcore {

const std::vector<int> Score::kEmpty_{};

Score Score::fromLists(std::vector<Note> notes, std::vector<LightCue> cues,
                       double assocToleranceSec) {
    Score s;
    s.notes_     = std::move(notes);
    s.lightCues_ = std::move(cues);
    std::sort(s.notes_.begin(), s.notes_.end(),
              [](const Note& a, const Note& b) { return a.refTimeSec < b.refTimeSec; });
    std::sort(s.lightCues_.begin(), s.lightCues_.end(),
              [](const LightCue& a, const LightCue& b) { return a.refTimeSec < b.refTimeSec; });
    s.pitchSequence_.reserve(s.notes_.size());
    for (const auto& n : s.notes_)
        s.pitchSequence_.push_back(n.pitchMidi);
    s.associate(assocToleranceSec);
    return s;
}

Score Score::build(const ViolinEntry& entry, const Manifest& manifest) {
    const MidiData noteMidi  = readMidiFile(manifest.resolve(entry.noteMidiFile));
    const MidiData lightMidi = readMidiFile(manifest.resolve(entry.lightMidiFile));

    std::vector<Note> notes;
    notes.reserve(noteMidi.notes.size());
    for (const auto& mn : noteMidi.notes)
        notes.push_back(Note{mn.tSec, mn.noteNumber, mn.durationSec});

    std::vector<LightCue> cues;
    cues.reserve(lightMidi.notes.size());
    for (const auto& mn : lightMidi.notes)
        cues.push_back(LightCue{mn.tSec, mn.noteNumber, mn.velocity, mn.durationSec});

    Score s = fromLists(std::move(notes), std::move(cues), manifest.cueAssocToleranceSec);
    s.violinId_ = entry.violinId;
    s.role_     = entry.role;

    // Validate the declared light-id range against reality.
    if (entry.lightIdMin >= 0 && entry.lightIdMax >= 0) {
        const int lo = lightMidi.minNote();
        const int hi = lightMidi.maxNote();
        if (lo != entry.lightIdMin || hi != entry.lightIdMax) {
            s.warnings_.push_back(
                "light-id range mismatch for violin " + std::to_string(entry.violinId) +
                ": manifest [" + std::to_string(entry.lightIdMin) + "," +
                std::to_string(entry.lightIdMax) + "] vs file [" + std::to_string(lo) +
                "," + std::to_string(hi) + "]");
        }
    }
    return s;
}

void Score::associate(double toleranceSec) {
    noteToCues_.assign(notes_.size(), {});
    orphanCues_.clear();
    if (notes_.empty()) {
        for (int c = 0; c < static_cast<int>(lightCues_.size()); ++c)
            orphanCues_.push_back(c);
        return;
    }

    // Notes are sorted by time; for each cue, find the nearest note onset. A
    // forward pointer keeps the whole pass O(n+m).
    std::size_t hint = 0;
    for (int c = 0; c < static_cast<int>(lightCues_.size()); ++c) {
        const double t = lightCues_[static_cast<std::size_t>(c)].refTimeSec;
        // Advance hint to the first note at or after t.
        while (hint + 1 < notes_.size() && notes_[hint].refTimeSec < t)
            ++hint;
        // Candidate nearest is hint or hint-1.
        std::size_t best = hint;
        double bestDist  = std::abs(notes_[hint].refTimeSec - t);
        if (hint > 0) {
            const double d = std::abs(notes_[hint - 1].refTimeSec - t);
            if (d < bestDist) {
                best     = hint - 1;
                bestDist = d;
            }
        }
        if (bestDist <= toleranceSec)
            noteToCues_[best].push_back(c);
        else
            orphanCues_.push_back(c);
    }

    // Section anchors are populated by higher-level analysis (M4); empty for now.
    sectionAnchors_.clear();
}

const std::vector<int>& Score::cuesForNote(int noteIndex) const {
    if (noteIndex < 0 || noteIndex >= static_cast<int>(noteToCues_.size()))
        return kEmpty_;
    return noteToCues_[static_cast<std::size_t>(noteIndex)];
}

} // namespace vpcore
