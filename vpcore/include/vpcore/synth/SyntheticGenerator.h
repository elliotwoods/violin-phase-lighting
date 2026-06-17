// Synthetic test-data generation (spec §8.1).
//  - Tier 1: render simple violin-like harmonic tones at controlled onset times,
//            giving exact ground-truth onsets/pitches.
//  - Tier 2: time-warp a real reference recording by a known WarpPath (overlap-add,
//            pitch-preserving), giving realistic timbre with known ground truth.
#pragma once

#include "vpcore/AudioFile.h"
#include "vpcore/Types.h"
#include "vpcore/WarpPath.h"

#include <vector>

namespace vpcore {

struct NoteSpec {
    double tSec        = 0.0;
    int    pitchMidi   = 69;
    double durationSec = 0.25;
    int    velocity    = 100;
};

struct ToneOptions {
    double   sampleRate   = 48000.0;
    int      harmonics    = 4;       // number of harmonics in the additive tone
    double   vibratoHz    = 5.0;
    double   vibratoCents = 0.0;     // 0 disables vibrato
    double   noiseLevel   = 0.0;     // additive white noise amplitude (0..1)
    double   attackSec    = 0.005;
    double   releaseSec   = 0.04;
    unsigned seed         = 1;
    double   tailSec      = 0.2;     // silence appended after the last note
};

// Renders a mono buffer of additive harmonic tones. Deterministic given options.
AudioBuffer renderTones(const std::vector<NoteSpec>& notes, const ToneOptions& opt = {});

struct WarpAudioOptions {
    int windowSize = 1024; // grain size; Hann-windowed, 50% synthesis overlap
};

// Time-warps reference audio onto the performance timeline implied by `warp`
// (ref->perf), preserving pitch via overlap-add of grains sampled at the mapped
// reference positions.
AudioBuffer warpAudio(const AudioBuffer& reference, const WarpPath& warp,
                      const WarpAudioOptions& opt = {});

// Maps a reference note/cue timeline onto the performance timeline of a warp.
std::vector<NoteSpec> warpNotes(const std::vector<Note>& refNotes, const WarpPath& warp);

// Frequency of a MIDI pitch (A4 = 69 = 440 Hz).
double midiToHz(double midi);

} // namespace vpcore
