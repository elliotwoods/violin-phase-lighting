// BpmSchedule: turn a violin's baked light cues into a clocked playback schedule.
//
// The corpus MIDI carries no tempo meta, so all refTimeSec are seconds-at-120-BPM
// (the SMF default). scaleCuesToBpm() rescales those native times to a target BPM;
// tileCuesToHorizon() repeats a single loop iteration across a performance horizon
// so a "loop" violin keeps playing. Both are pure and JUCE-free (unit-tested).
//
// Note: the realtime GUI path prefers to keep cues in NATIVE time and run their
// CueRouter from a clock that advances at bpm/120 (so live BPM changes are smooth
// and phase-continuous). scaleCuesToBpm() remains the canonical utility for any
// offline/export use and documents the 120-BPM anchor.
#pragma once

#include "vpcore/Types.h"

#include <vector>

namespace vpcore {

// Rescale baked cue times from nativeBpm to targetBpm. scale = nativeBpm/targetBpm
// (a faster target compresses time). lightId/velocity are preserved. A non-positive
// targetBpm is treated as identity (guard against bad input).
std::vector<LightCue> scaleCuesToBpm(const std::vector<LightCue>& cues, double targetBpm,
                                     double nativeBpm = 120.0);

// Repeat one loop iteration (cues with refTimeSec in [0, loopLenSec)) across
// [0, horizonSec): iteration k offsets every cue by k*loopLenSec, keeping only cues
// strictly before horizonSec. Degenerate inputs (empty cues, loopLenSec<=0,
// horizonSec<=0) return the input unchanged.
std::vector<LightCue> tileCuesToHorizon(const std::vector<LightCue>& cues, double loopLenSec,
                                        double horizonSec);

} // namespace vpcore
