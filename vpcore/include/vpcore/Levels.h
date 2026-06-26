// Levels: the per-track "level" math, factored out as pure helpers so it can be
// unit-tested without JUCE. A track's level in [0,1] scales both the continuous OSC
// light value and the discrete MIDI note-on velocity for that track.
#pragma once

#include <algorithm>
#include <cmath>

namespace vpcore {

// Scale a normalised light value [0,1] by a track level [0,1], clamped to [0,1].
inline float applyLevel(float value, float level) {
    return std::clamp(value * level, 0.0f, 1.0f);
}

// Scale a cue brightness (MIDI velocity 0..127) by a track level [0,1] to a MIDI
// note-on velocity 0..127. level 0 -> 0 (the MIDI sink may then floor it to 1 to
// keep on/off pairs balanced; the dark state is carried faithfully by the OSC level).
inline int velocityFromBrightness(int brightness127, float level) {
    const float scaled = static_cast<float>(brightness127) * std::clamp(level, 0.0f, 1.0f);
    return std::clamp(static_cast<int>(std::lround(scaled)), 0, 127);
}

} // namespace vpcore
