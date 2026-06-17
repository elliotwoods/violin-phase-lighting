// Core value types for vpcore. All times are in seconds (double) unless noted.
// This header is JUCE-free and dependency-free so it can be shared everywhere.
#pragma once

#include <string>
#include <vector>

namespace vpcore {

// A single note from a reference note-MIDI track. This is the fixed sequence the
// LiveFollower indexes into.
struct Note {
    double refTimeSec = 0.0;
    int    pitchMidi  = 0;
    double durationSec = 0.0;
};

// A lighting cue from a lighting-MIDI track. The MIDI note number encodes the
// light id; velocity carries intensity.
struct LightCue {
    double refTimeSec  = 0.0;
    int    lightId     = 0;
    int    velocity    = 0;
    double durationSec = 0.0;
};

// One analysis frame produced by the FeatureExtractor.
struct Frame {
    double tSec         = 0.0;
    float  onsetStrength = 0.0f;
    float  f0Hz         = 0.0f;
    float  f0Conf       = 0.0f;
};

// A discrete detected onset event.
struct Onset {
    double tSec    = 0.0;
    float  strength = 0.0f;
};

// Emitted by the LiveFollower whenever it commits to a score index.
struct NoteEvent {
    int    index      = 0;
    double tSec       = 0.0;
    float  confidence = 0.0f;
};

// ADSR parameters. Defaults mirror reference/midi-notes-preview/src/params.js so
// the AdsrEngine reproduces the existing visualiser exactly.
//  - attack/decay/release are seconds.
//  - sustain is a 0..1 fraction of the velocity-scaled peak.
//  - peak = brightMin + (brightMax - brightMin) * (velocity / 127).
struct AdsrParams {
    double attack    = 0.05;
    double decay     = 0.5;
    double sustain   = 0.5;
    double release   = 0.2;
    double brightMin = 0.8;
    double brightMax = 1.0;
};

enum class ViolinRole {
    SoloLive, // the live-followed violin (the Solo Violin track)
    Loop      // a pre-recorded loop, aligned offline and replayed clocked
};

} // namespace vpcore
