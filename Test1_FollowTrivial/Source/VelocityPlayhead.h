// VelocityPlayhead: a more accurate motion filter for the continuous group-2 playhead.
//
// PlayheadSmoother infers a single local tempo by least-squares over the last N commits
// and chases it with a one-pole. That is a *trailing* estimator: the regression centroid
// and the one-pole both lag, worst exactly at tempo changes, and between commits it
// dead-reckons at a stale slope. This instead carries an explicit {position, velocity}
// state and PREDICTS forward every frame, then CORRECTS at each follower commit against
// the EXACT reference time of the committed note (a constant-velocity alpha-beta tracker).
// Because the reference MIDI matches the waveform, the inter-note reference spacing is
// exact, so the velocity update is accurate and the only noise is detection jitter in the
// commit *time*, which the gain filters. Predicting forward (rather than trailing a
// regression) cuts lag, and filtering velocity (not position) keeps motion smooth.
//
// Strategy B (continuous reference observation): onObservation() accepts a soft, frame-
// rate estimate of the current reference time (e.g. from matching the detected pitch to
// the exact reference pitch track near the predicted position). It corrects continuously
// between sparse commits, removing dead-reckoning drift in held / repeated-note regions.
//
// Drop-in interface-compatible with PlayheadSmoother (reset/onCommit/update) so the same
// self-test harness can score it head-to-head. JUCE-free; pure and deterministic.
#pragma once

#include <algorithm>
#include <cmath>

namespace vplight {

struct VelocityPlayheadConfig {
    // Commit (exact) correction. commitPosGain pulls the position onto the committed
    // reference time; commitVelBlend folds the EXACT inter-commit tempo into velocity.
    double commitPosGain  = 0.5;
    double commitVelBlend = 0.35;

    // Continuous observation (Strategy B) correction, scaled by the observation weight.
    // Smaller than the commit gains: observations are frequent and noisier than commits.
    double obsPosGain = 0.15;
    double obsVelGain = 0.02;

    // Velocity clamp (reference seconds per performance second), as in PlayheadSmoother.
    double slopeMin = 0.25;
    double slopeMax = 4.0;

    // Anti-jump guard: cap how far a single commit may snap the position (score
    // seconds). The velocity term keeps the motion flowing; this only bounds the
    // discontinuity when a commit lands far from the prediction (a follower timing
    // glitch or a long detection gap), so one stray commit can't show as a visible
    // jump. Normal residuals are well under this, so steady tracking is unaffected;
    // a genuine large correction is simply spread over the next few commits/frames
    // (the monotone output never runs backward meanwhile).
    double maxCommitStepSec = 0.10;

    // A playhead never visibly runs backward; internal corrections may still move the
    // state back (the output simply holds until prediction catches up).
    bool monotone = true;
};

class VelocityPlayhead {
public:
    explicit VelocityPlayhead(VelocityPlayheadConfig cfg = {}) : cfg_(cfg) {}
    void setConfig(const VelocityPlayheadConfig& c) { cfg_ = c; }

    // Start fresh, displaying scoreT0 (e.g. the sought position).
    void reset(double scoreT0 = 0.0) {
        pos_     = scoreT0;
        vel_     = 1.0;
        out_     = scoreT0;
        tPrev_   = 0.0;
        init_    = false;
        haveCommit_ = false;
    }

    // Jump to a known position: score/reference time scoreT0 is being shown at performance
    // time perfTime. Unlike reset(), this anchors the predictor immediately (init_=true),
    // so update() moves forward on the very next frame and onObservation() takes effect at
    // once, instead of freezing at scoreT0 until the first follower commit arrives. That
    // commit-wait is invisible during normal playback but, after a transport seek into a
    // sparse/repeated-note region, left the Group-2 playhead and the score-time cue
    // highlights stuck at the jump point. Anchoring lastCommitT_ at perfTime (<= any future
    // onset time) also keeps the next real commit from being rejected by onCommit's
    // perfTime <= lastCommitT_ guard.
    void seekTo(double scoreT0, double perfTime) {
        pos_         = scoreT0;
        out_         = scoreT0;
        vel_         = 1.0; // refined by the first commit/observation
        tPrev_       = perfTime;
        lastCommitT_ = perfTime;
        lastCommitR_ = scoreT0;
        lastObsT_    = -1.0;
        init_        = true;
        haveCommit_  = true;
    }

    // Record a follower commit: note with EXACT reference time `refTime` recognised at
    // performance time `perfTime`. Ignores non-advancing perf times.
    void onCommit(double perfTime, double refTime) {
        if (!init_) {
            seed(perfTime, refTime);
            return;
        }
        if (perfTime <= lastCommitT_)
            return; // out-of-order / duplicate commit
        predictTo(perfTime);
        const double dt = perfTime - lastCommitT_;
        if (dt > 1e-4) {
            // Velocity from the EXACT reference spacing (this is the accurate part).
            double vInst = (refTime - lastCommitR_) / dt;
            vInst        = std::clamp(vInst, cfg_.slopeMin, cfg_.slopeMax);
            vel_         = (1.0 - cfg_.commitVelBlend) * vel_ + cfg_.commitVelBlend * vInst;
        }
        // Snap toward the exact ref time, but bound a single commit's correction so a
        // stray commit can't jump the playhead visibly (see maxCommitStepSec).
        double corr = cfg_.commitPosGain * (refTime - pos_);
        if (cfg_.maxCommitStepSec > 0.0)
            corr = std::clamp(corr, -cfg_.maxCommitStepSec, cfg_.maxCommitStepSec);
        pos_ += corr;
        lastCommitT_ = perfTime;
        lastCommitR_ = refTime;
    }

    // Strategy B: a soft, continuous estimate `refTime` of the current reference position
    // at performance time `perfTime`, with confidence `weight` in [0,1]. Safe to call
    // every frame; a non-positive weight is a no-op.
    void onObservation(double perfTime, double refTime, double weight) {
        if (!init_ || !(weight > 0.0))
            return;
        predictTo(perfTime);
        const double w     = std::clamp(weight, 0.0, 1.0);
        const double resid = refTime - pos_;
        pos_ += cfg_.obsPosGain * w * resid;
        if (lastObsT_ >= 0.0 && perfTime - lastObsT_ > 1e-4)
            vel_ = std::clamp(vel_ + cfg_.obsVelGain * w * resid / (perfTime - lastObsT_),
                              cfg_.slopeMin, cfg_.slopeMax);
        lastObsT_ = perfTime;
    }

    // Smoothed, (optionally) non-decreasing score time for the current performance time.
    // Call once per frame.
    double update(double perfTime) {
        if (!init_)
            return out_;
        predictTo(perfTime);
        double o = pos_;
        if (cfg_.monotone && o < out_)
            o = out_; // hold rather than run backward
        out_ = o;
        return out_;
    }

    double position() const { return pos_; }
    double velocity() const { return vel_; }

private:
    void seed(double perfTime, double refTime) {
        pos_         = refTime;
        vel_         = 1.0;
        out_         = refTime;
        tPrev_       = perfTime;
        lastCommitT_ = perfTime;
        lastCommitR_ = refTime;
        lastObsT_    = -1.0;
        init_        = true;
        haveCommit_  = true;
    }

    // Predict the position forward to performance time t at the current velocity.
    void predictTo(double t) {
        if (t > tPrev_) {
            pos_ += vel_ * (t - tPrev_);
            tPrev_ = t;
        }
    }

    VelocityPlayheadConfig cfg_;
    double pos_   = 0.0; // position (reference/score time)
    double vel_   = 1.0; // velocity (reference seconds per performance second)
    double out_   = 0.0; // last emitted (monotone) value
    double tPrev_ = 0.0; // perf time the state was last advanced to
    double lastCommitT_ = 0.0;
    double lastCommitR_ = 0.0;
    double lastObsT_    = -1.0;
    bool   init_       = false;
    bool   haveCommit_ = false;
};

} // namespace vplight
