// DtwFollower: the "DTW align (offline)" following system. Instead of a real-time
// pitch/onset follower, it aligns the WHOLE recording to a reference synthesised from
// the score (vpcore::OfflineAligner, DTW on chroma + onset envelope), giving a
// monotone time warp. During playback the current note index is simply the last note
// whose warped performance time has passed — so it advances through EVERY index in
// order and can never skip a note, and it tracks an arbitrary (even varying) tempo.
//
// `prepare()` does the alignment once (a few seconds for a multi-minute file); it is
// meant to run off the audio thread. `advance(T)` is then trivial.
#pragma once

#include "vpcore/IPitchOnsetDetector.h"
#include "vpcore/OfflineAligner.h"
#include "vpcore/Score.h"
#include "vpcore/SymbolicAligner.h"
#include "vpcore/Types.h"
#include "vpcore/WarpPath.h"
#include "vpcore/synth/SyntheticGenerator.h"

#include <algorithm>
#include <functional>
#include <vector>

namespace vplight {

class DtwFollower {
public:
    // Which alignment backend to use. Symbolic (detected pitch-sequence DTW) tracks real
    // violin far better than Chroma (spectral chroma vs a synthetic reference).
    enum class AlignKind { Symbolic, Chroma };

    // Aligns `recording` (mono, at `rate`) to the score. `pitchCfg` configures the Q
    // detector used by the symbolic backend. `onProgress` (0..1) may cancel (return
    // false) -> not ready. Returns false if no alignment could be produced.
    bool prepare(const vpcore::Score& score, const std::vector<float>& recording, double rate,
                 const vpcore::PitchOnsetConfig& pitchCfg, AlignKind kind = AlignKind::Symbolic,
                 std::function<bool(double)> onProgress = {}) {
        score_     = &score;
        ready_     = false;
        lastIndex_ = -1;
        if (recording.empty() || rate <= 0.0 || score.notes().empty())
            return false;

        if (kind == AlignKind::Symbolic) {
            vpcore::AudioBuffer perf;
            perf.samples    = recording;
            perf.sampleRate = rate;
            warp_           = vpcore::SymbolicAligner::align(score, perf, pitchCfg, onProgress);
        } else {
            // Chroma path: align against a clean harmonic render of the score's notes.
            std::vector<vpcore::NoteSpec> specs;
            specs.reserve(score.notes().size());
            for (const auto& n : score.notes())
                specs.push_back(vpcore::NoteSpec{n.refTimeSec, n.pitchMidi,
                                                 std::max(0.05, n.durationSec), 100});
            vpcore::ToneOptions topt;
            topt.sampleRate                     = rate;
            const vpcore::AudioBuffer reference = vpcore::renderTones(specs, topt);

            vpcore::AudioBuffer perf;
            perf.samples    = recording;
            perf.sampleRate = rate;

            // Coarse, duration-adaptive hop so the DTW cost matrix stays bounded
            // (~4000 frames per axis); generous band absorbs lead-in / rubato.
            const double        durSec = std::max(reference.durationSec(), perf.durationSec());
            vpcore::AlignConfig acfg;
            acfg.sampleRate    = rate;
            acfg.hopSize       = std::max(512, (int)std::lround(durSec * rate / 4000.0));
            acfg.bandRadiusSec = 20.0;

            warp_ = vpcore::OfflineAligner::align(reference, perf, acfg, onProgress);
        }
        ready_ = !warp_.empty();
        return ready_;
    }

    bool   ready() const { return ready_; }
    int    anchorCount() const { return (int)warp_.anchors().size(); }
    int    currentIndex() const { return lastIndex_; }
    double refTimeAt(double perfTimeSec) const { return warp_.perfToRef(perfTimeSec); }
    // Performance time the warp puts a given score/reference time at (inverse of above).
    double perfTimeAt(double refTimeSec) const { return warp_.refToPerf(refTimeSec); }
    // Note index the warp puts at performance time T (const; does not move the cursor).
    int indexAt(double perfTimeSec) const {
        return ready_ ? indexAtOrBefore(warp_.perfToRef(perfTimeSec)) : -1;
    }

    // Move the cursor to `perfTimeSec` WITHOUT emitting (used on seek/stop so cues do
    // not all re-fire from the start).
    void seekTo(double perfTimeSec) {
        lastIndex_ = ready_ ? indexAtOrBefore(warp_.perfToRef(perfTimeSec)) : -1;
    }
    void reset() { lastIndex_ = -1; }

    // Advance to performance time T: emit a NoteEvent for every note index newly
    // crossed (monotone, gap-free).
    std::vector<vpcore::NoteEvent> advance(double perfTimeSec) {
        std::vector<vpcore::NoteEvent> events;
        if (!ready_ || score_ == nullptr)
            return events;
        const int target = indexAtOrBefore(warp_.perfToRef(perfTimeSec));
        for (int i = lastIndex_ + 1; i <= target; ++i)
            events.push_back(vpcore::NoteEvent{i, perfTimeSec, 1.0f});
        if (target > lastIndex_)
            lastIndex_ = target;
        return events;
    }

private:
    // Last note index whose reference time is <= refTimeSec (-1 before the first note).
    int indexAtOrBefore(double refTimeSec) const {
        const auto& n = score_->notes();
        int lo = 0, hi = (int)n.size(); // first index with refTime > refTimeSec
        while (lo < hi) {
            const int mid = (lo + hi) / 2;
            if (n[(size_t)mid].refTimeSec <= refTimeSec)
                lo = mid + 1;
            else
                hi = mid;
        }
        return lo - 1;
    }

    const vpcore::Score* score_     = nullptr;
    vpcore::WarpPath     warp_;
    bool                 ready_     = false;
    int                  lastIndex_ = -1;
};

} // namespace vplight
