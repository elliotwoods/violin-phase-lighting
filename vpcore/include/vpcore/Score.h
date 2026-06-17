// Score: the per-violin reference data the rest of the system indexes into.
//  - notes:     the fixed note sequence (drives the LiveFollower).
//  - lightCues: the lighting cues (light id = MIDI note number).
//  - noteToCues: which cues belong to each note, by onset coincidence.
// See spec §4.2.
#pragma once

#include "vpcore/Manifest.h"
#include "vpcore/Types.h"

#include <string>
#include <vector>

namespace vpcore {

class Score {
public:
    // Builds a Score for one violin from its note + lighting MIDI files. Throws if
    // a file cannot be read. If the entry declares a light-id range, a mismatch
    // against the actual lighting MIDI is recorded in validationWarnings().
    static Score build(const ViolinEntry& entry, const Manifest& manifest);

    // Builds directly from in-memory note/cue lists (used by tests and synth).
    static Score fromLists(std::vector<Note> notes, std::vector<LightCue> cues,
                           double assocToleranceSec = 0.015);

    const std::vector<Note>&     notes() const { return notes_; }
    const std::vector<LightCue>& lightCues() const { return lightCues_; }

    // Indices into lightCues() associated with note `noteIndex` (0..N cues).
    const std::vector<int>& cuesForNote(int noteIndex) const;

    // Cue indices that matched no note within tolerance (kept, still bakeable).
    const std::vector<int>& orphanCues() const { return orphanCues_; }

    // The fixed cyclic pitch sequence used by the follower for index validation.
    const std::vector<int>& pitchSequence() const { return pitchSequence_; }

    // Optional note indices marking distinctive section boundaries (anchors).
    const std::vector<int>& sectionAnchors() const { return sectionAnchors_; }

    // Human-readable problems found while building (e.g. light-id range mismatch).
    const std::vector<std::string>& validationWarnings() const { return warnings_; }

    int    violinId() const { return violinId_; }
    ViolinRole role() const { return role_; }

private:
    void associate(double toleranceSec);

    int                           violinId_ = 0;
    ViolinRole                    role_     = ViolinRole::Loop;
    std::vector<Note>             notes_;
    std::vector<LightCue>         lightCues_;
    std::vector<std::vector<int>> noteToCues_;
    std::vector<int>              orphanCues_;
    std::vector<int>              pitchSequence_;
    std::vector<int>              sectionAnchors_;
    std::vector<std::string>      warnings_;
    static const std::vector<int> kEmpty_;
};

} // namespace vpcore
