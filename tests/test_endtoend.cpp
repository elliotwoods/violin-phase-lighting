#include <doctest/doctest.h>

#include "vpcore/AdsrEngine.h"
#include "vpcore/Clock.h"
#include "vpcore/CueRouter.h"
#include "vpcore/LiveFollower.h"
#include "vpcore/OutputSink.h"
#include "vpcore/OfflineAligner.h"
#include "vpcore/Score.h"
#include "vpcore/synth/Scenario.h"
#include "vpcore/synth/SyntheticGenerator.h"
#include "vpcore/synth/WarpModel.h"

#include <cmath>
#include <vector>

using namespace vpcore;
using doctest::Approx;

namespace {
const int kPattern[] = {69, 72, 71, 74, 67, 76, 70, 73};

std::vector<Note> patternNotes(int repeats) {
    std::vector<Note> notes;
    double t = 0.3;
    for (int r = 0; r < repeats; ++r)
        for (int p : kPattern) {
            notes.push_back(Note{t, p, 0.2});
            t += 0.25;
        }
    return notes;
}

Score buildScore(const std::vector<Note>& notes) {
    std::vector<LightCue> cues;
    for (const auto& n : notes)
        cues.push_back(LightCue{n.refTimeSec, n.pitchMidi, 100, n.durationSec});
    return Score::fromLists(notes, cues, 0.015);
}
} // namespace

TEST_CASE("End-to-end LIVE: follower + CueRouter drive lights on-note under a manual clock") {
    const std::vector<Note> notes = patternNotes(4);
    const Score score = buildScore(notes);
    WarpModel model(WarpParams{1.08, 0.03, 6.0, {}}, notes.back().refTimeSec + 1.0);
    const std::vector<DetectedOnset> stream = buildOnsetStream(notes, model.groundTruth());

    AdsrEngine    adsr;            // default ADSR (attack 50ms)
    RecordingSink sink;
    ManualClock   clock(0.0);
    CueRouter     router(score, adsr, sink, clock, 240.0);
    LiveFollower  follower(score);

    const double dt  = 1.0 / 240.0;
    const double end = stream.back().tSec + 0.5;
    std::size_t  next = 0;
    for (double t = 0.0; t <= end; t += dt) {
        clock.set(t);
        while (next < stream.size() && stream[next].tSec <= t + 1e-9) {
            const auto& o = stream[next];
            if (auto ev = follower.onOnset(o.tSec, o.f0Hz, o.f0Conf))
                router.onNoteEvent(*ev);
            ++next;
        }
        router.tick();
    }

    // Each note's light (lightId == pitch) should be bright shortly after its
    // performance-time onset, and dark well before the piece starts.
    int litOnTime = 0;
    for (const auto& o : stream) {
        const int   light = static_cast<int>(std::lround(12.0 * std::log2(o.f0Hz / 440.0) + 69.0));
        const float v = sink.valueAt(light, o.tSec + 0.07); // after the 50ms attack
        if (v > 0.5f)
            ++litOnTime;
    }
    CHECK(litOnTime >= static_cast<int>(stream.size()) - 2);

    // Nothing lit before the first onset.
    for (int p : kPattern)
        CHECK(sink.valueAt(p, 0.1) == Approx(0.0));
}

TEST_CASE("End-to-end BAKED: pre-recorded cues fire on the warped transport timeline") {
    const std::vector<Note> notes = patternNotes(3);
    const Score score = buildScore(notes);

    // Warp the reference cues onto a new performance timeline and bake them.
    WarpModel model(WarpParams{0.92, 0.0, 30.0, {}}, notes.back().refTimeSec + 1.0);
    const std::vector<LightCue> baked = bakeCues(score.lightCues(), model.groundTruth());

    AdsrEngine    adsr;
    RecordingSink sink;
    ManualClock   clock(0.0);
    CueRouter     router(score, adsr, sink, clock, 240.0);
    router.scheduleBaked(baked);

    const double dt  = 1.0 / 240.0;
    const double end = baked.back().refTimeSec + 0.5;
    for (double t = 0.0; t <= end; t += dt) {
        clock.set(t);
        router.tick();
    }

    int litOnTime = 0;
    for (const auto& c : baked) {
        if (sink.valueAt(c.lightId, c.refTimeSec + 0.07) > 0.5f)
            ++litOnTime;
    }
    CHECK(litOnTime >= static_cast<int>(baked.size()) - 2);
}
