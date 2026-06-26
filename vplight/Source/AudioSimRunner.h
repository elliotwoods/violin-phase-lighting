// AudioSimRunner: the "Simulate from audio" path. Given a violin's source audio
// (AI-synthesised by MIDI-DDSP, or the real isolated recording) time-warped onto a
// performance timeline, it streams that audio through the SAME real detector
// (IPitchOnsetDetector) -> LiveFollower used in Live mode, advanced by the GUI's
// simulation clock. This shows the full detection+following chain on realistic
// audio (user ask #1), versus the exact-ground-truth Event sim.
//
// Runs on the message thread (offline, one violin), stepped by advance().
#pragma once

#include "vpcore/IPitchOnsetDetector.h"
#include "vpcore/LiveFollower.h"
#include "vpcore/Score.h"
#include "vpcore/Types.h"

#include <cmath>
#include <map>
#include <memory>
#include <vector>

namespace vplight {

// Which pitch/onset detection backend feeds the follower. Selectable so a host can
// compare detectors on the same audio (Test1_FollowTrivial's top-right dropdown).
enum class DetectorKind { Q, Stft };

// Robustly pair an onset with the pitch the detector actually settled on.
//
// The single most-confident frame at the onset instant is fragile: the attack
// transient frequently reads a wrong semitone (a harmonic, a neighbouring string's
// resonance, or a half-settled glide) for a frame or two, which then makes the
// follower commit to the wrong index. Instead we look at every voiced frame in a
// short window straddling the onset (slightly later-weighted, since the settled
// pitch is what we want to match against the score) and take the semitone with the
// greatest summed periodicity — a confidence-weighted mode. This rejects the odd
// transient frame while still responding within one note.
//
// Returns the representative f0 (Hz) for the winning semitone and the peak
// confidence seen for it (so the follower's spurious-onset logic still sees a strong
// match for a genuine note). f0Out == 0 / confOut == 0 when nothing voiced.
inline void pairOnsetPitch(const std::vector<vpcore::Frame>& frames, double onsetTime,
                           float& f0Out, float& confOut, float clarityFloor = 0.5f,
                           double preSec = 0.005, double postSec = 0.060) {
    f0Out   = 0.0f;
    confOut = 0.0f;
    std::map<int, float> weight; // summed periodicity per rounded semitone
    std::map<int, float> peak;   // peak periodicity per semitone (for confOut)
    std::map<int, float> hz;     // a representative f0 (Hz) per semitone
    for (const auto& fr : frames) {
        if (fr.tSec < onsetTime - preSec || fr.tSec > onsetTime + postSec)
            continue;
        if (fr.f0Conf < clarityFloor || !(fr.f0Hz > 0.0f))
            continue;
        const int m = static_cast<int>(std::lround(69.0 + 12.0 * std::log2(fr.f0Hz / 440.0)));
        weight[m] += fr.f0Conf;
        if (fr.f0Conf > peak[m]) {
            peak[m] = fr.f0Conf;
            hz[m]   = fr.f0Hz; // the f0 from this semitone's most confident frame
        }
    }
    if (weight.empty())
        return;
    int   bestM = weight.begin()->first;
    float bestW = -1.0f;
    for (const auto& [m, w] : weight)
        if (w > bestW) {
            bestW = w;
            bestM = m;
        }
    f0Out   = hz[bestM];
    confOut = peak[bestM];
}

class AudioSimRunner {
public:
    // Sets up a run over `warpedAudio` (mono, at sampleRate) for `score`. The audio
    // is the performance-timeline signal; detector onset times are performance time.
    // `detector` picks the detection backend (default Q, matching the live path).
    // `pitchCfg` tunes the detector (e.g. constraining lowest/highestHz to the corpus
    // pitch range to suppress octave errors); its sampleRate is overridden internally.
    void prepare(const vpcore::Score& score, std::vector<float> warpedAudio, double sampleRate,
                 vpcore::FollowerConfig followerCfg = {}, DetectorKind detector = DetectorKind::Q,
                 vpcore::PitchOnsetConfig pitchCfg = {});

    // Advance the simulation to performance time `perfTimeSec`: feed the newly-due
    // audio to the detector, run the follower on any onsets, return committed events.
    std::vector<vpcore::NoteEvent> advance(double perfTimeSec);

    vpcore::FollowerState followerState() const;
    void                  forceResync(int index);

    double durationSec() const { return sampleRate_ > 0 ? audio_.size() / sampleRate_ : 0.0; }
    bool   finished(double perfTimeSec) const { return perfTimeSec >= durationSec(); }

    // How much audio (seconds) has been fed to the detector so far. Lets a seek tell a
    // forward skip (continue feeding from here) from a backward one (re-prepare first).
    double processedSec() const { return sampleRate_ > 0 ? fedSamples_ / sampleRate_ : 0.0; }

    // Detected onset times so far (performance timeline), for the overlay.
    const std::vector<double>& detectedOnsetTimes() const { return detectedOnsets_; }

    // Most recent voiced frame (periodicity >= clarityMin), as a MIDI pitch. Used by the
    // playhead's continuous reference observation; midi = -1 when nothing voiced yet.
    struct VoicedPitch {
        double tSec = -1.0;
        int    midi = -1;
        float  conf = 0.0f;
    };
    VoicedPitch latestVoiced(float clarityMin = 0.5f) const;

private:
    const vpcore::Score*                      score_ = nullptr;
    std::vector<float>                        audio_;
    double                                    sampleRate_ = 0.0;
    std::size_t                               fedSamples_ = 0;
    std::unique_ptr<vpcore::IPitchOnsetDetector> detector_;
    std::unique_ptr<vpcore::LiveFollower>        follower_;
    std::vector<vpcore::Frame>                recentFrames_;
    std::vector<double>                       detectedOnsets_;
};

} // namespace vplight
