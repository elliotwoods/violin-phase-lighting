// Scenario building for deterministic follower tests and the GUI "simulate" mode:
// turn a reference note sequence + a warp into the onset/pitch event stream a
// follower would see, then optionally apply adversarial perturbations (timing
// jitter, dropped/inserted onsets, pitch errors) with a seeded RNG. Each event
// carries the ground-truth reference index it came from (-1 for spurious inserts)
// so tests can score index correctness exactly (spec §8.1/§8.2).
#pragma once

#include "vpcore/Types.h"
#include "vpcore/WarpPath.h"

#include <vector>

namespace vpcore {

// What a follower consumes per detected onset.
struct DetectedOnset {
    double tSec      = 0.0;
    float  f0Hz      = 0.0f;
    float  f0Conf    = 1.0f;
    int    trueIndex = -1; // reference note index this came from; -1 if spurious
};

struct AdversaryParams {
    double   jitterSec      = 0.0; // Gaussian stddev added to onset times
    double   dropProb       = 0.0; // probability a real onset is missed
    double   insertProb     = 0.0; // probability of a spurious onset after each real one
    double   pitchErrorProb = 0.0; // probability a real onset's pitch is wrong
    unsigned seed           = 1;
};

// Clean ground-truth onset stream: each reference note mapped through the warp,
// pitched at its true MIDI note. f0Conf = 1, trueIndex = note index.
std::vector<DetectedOnset> buildOnsetStream(const std::vector<Note>& refNotes,
                                            const WarpPath& warp);

// Applies adversarial perturbations. Output stays sorted by time. Dropped onsets
// vanish; inserted onsets get trueIndex = -1; pitch errors keep trueIndex but get
// a wrong f0Hz (and reduced confidence).
std::vector<DetectedOnset> perturb(const std::vector<DetectedOnset>& clean,
                                   const AdversaryParams& params);

} // namespace vpcore
