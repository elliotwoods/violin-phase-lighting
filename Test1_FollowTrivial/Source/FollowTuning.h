// Shared follow-chain tuning for the trivial (time-aligned) follow test, used by
// both the app (MainComponent) and the headless self-test (SelfTest.h).
#pragma once

#include "vpcore/IPitchOnsetDetector.h"
#include "vpcore/LiveFollower.h"
#include "vpcore/Score.h"
#include "vpcore/Types.h"
#include "vpcore/synth/SyntheticGenerator.h" // midiToHz

#include <algorithm>
#include <vector>

namespace vplight {

// The corpus MIDI carries no tempo event, so it parses at the SMF default 120 BPM even
// though the notes are quantised to 140 BPM - every time is stretched 140/120. The real
// recordings play at the true tempo, so we rescale the score's note/cue times by
// (recording duration / parsed score duration) to put them on the recording's timeline
// (exact for a same-tempo take; the average for a slower performance, with the follower
// / DTW absorbing local rubato).
inline double scoreDurationSec(const vpcore::Score& s) {
    double d = 0.0;
    for (const auto& n : s.notes())
        d = std::max(d, n.refTimeSec + std::max(0.0, n.durationSec));
    for (const auto& c : s.lightCues())
        d = std::max(d, c.refTimeSec + std::max(0.0, c.durationSec));
    return d;
}

// The midi_backup transcription starts with a spurious "fake" note at t=0 (it has one
// more note than Source MIDI). Drop it so index 0 is the real first note - otherwise
// the follower's initial lock is pulled to the phantom note and the whole alignment is
// off by one+ in a way the repetitive score makes hard to recover from.
inline vpcore::Score withoutFirstNote(const vpcore::Score& s) {
    if (s.notes().size() <= 1)
        return s;
    std::vector<vpcore::Note>     notes(s.notes().begin() + 1, s.notes().end());
    std::vector<vpcore::LightCue> cues(s.lightCues().begin(), s.lightCues().end());
    return vpcore::Score::fromLists(std::move(notes), std::move(cues), 0.015);
}

inline vpcore::Score scaledScore(const vpcore::Score& s, double factor) {
    std::vector<vpcore::Note>     notes;
    std::vector<vpcore::LightCue> cues;
    notes.reserve(s.notes().size());
    cues.reserve(s.lightCues().size());
    for (const auto& n : s.notes())
        notes.push_back(vpcore::Note{n.refTimeSec * factor, n.pitchMidi, n.durationSec * factor});
    for (const auto& c : s.lightCues())
        cues.push_back(vpcore::LightCue{c.refTimeSec * factor, c.lightId, c.velocity,
                                        c.durationSec * factor});
    return vpcore::Score::fromLists(std::move(notes), std::move(cues), 0.015);
}

// Follower tuning that leans on the absolute-time anchor: because the performance and
// reference share one timeline here, the onset time itself says where we are, so the
// follower centres its search on the time-correct index and cannot slip a whole cell
// in the highly repetitive score.
inline vpcore::FollowerConfig tunedFollower() {
    vpcore::FollowerConfig c;
    c.timingWeight          = 2.0;
    c.searchRangeK          = 3;
    c.timingTolSec          = 0.12;
    c.anchorWeight          = 4.0;  // strong absolute-time anchor (trivial aligned case)
    c.anchorTolSec          = 0.30;
    c.anchorOffsetSmoothing = 0.02; // keep the learned offset stable
    return c;
}

// Detector pitch range constrained to the score's note range (+ margin) so the pitch
// detector cannot lock onto an octave-down subharmonic. Uses a robust percentile range
// (not min/max) so a stray outlier note doesn't widen the band and re-admit octave
// errors - important for the real recordings.
inline vpcore::PitchOnsetConfig pitchConfigForScore(const vpcore::Score& score) {
    std::vector<int> p;
    p.reserve(score.notes().size());
    for (const auto& n : score.notes())
        p.push_back(n.pitchMidi);
    vpcore::PitchOnsetConfig pc;
    if (!p.empty()) {
        std::sort(p.begin(), p.end());
        const int lo = p[(std::size_t)(p.size() * 2 / 100)];  // ~2nd percentile
        const int hi = p[(std::size_t)(p.size() * 98 / 100)]; // ~98th percentile
        pc.lowestHz  = vpcore::midiToHz(std::max(0, lo - 2));
        pc.highestHz = vpcore::midiToHz(std::max(lo, hi) + 4);
    }
    return pc;
}

} // namespace vplight
