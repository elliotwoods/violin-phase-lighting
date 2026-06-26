#include <doctest/doctest.h>

#include "TestKit.h"
#include "vpcore/LiveFollower.h"
#include "vpcore/Score.h"
#include "vpcore/synth/Scenario.h"
#include "vpcore/synth/SyntheticGenerator.h"
#include "vpcore/synth/WarpModel.h"

#include <vector>

using namespace vpcore;

namespace {

// The repeating Violin-Phase-like pattern. Varied enough that a window of a few
// pitches is locally unique.
const int kPattern[] = {69, 72, 71, 74, 67, 76, 70, 73};

std::vector<Note> buildPatternNotes(int repeats, double spacing = 0.25, double t0 = 0.3) {
    std::vector<Note> notes;
    double t = t0;
    for (int r = 0; r < repeats; ++r)
        for (int p : kPattern) {
            notes.push_back(Note{t, p, spacing * 0.8});
            t += spacing;
        }
    return notes;
}

Score buildScore(const std::vector<Note>& notes) {
    // One light cue per note (lightId = pitch) for downstream routing tests.
    std::vector<LightCue> cues;
    for (const auto& n : notes)
        cues.push_back(LightCue{n.refTimeSec, n.pitchMidi, 100, n.durationSec});
    return Score::fromLists(notes, cues, 0.015);
}

// Feeds a detected onset stream into a follower; returns (emittedIndex, expected)
// pairs for every REAL onset that produced an event.
struct FollowResult {
    std::vector<int> emitted;
    std::vector<int> expected;
    int spuriousEmitted = 0; // events emitted for inserted onsets
    int ignored = 0;         // onsets the follower judged spurious
};

FollowResult follow(const Score& score, const std::vector<DetectedOnset>& stream,
                    FollowerConfig cfg = {}) {
    LiveFollower fol(score, cfg);
    FollowResult r;
    for (const auto& o : stream) {
        const auto ev = fol.onOnset(o.tSec, o.f0Hz, o.f0Conf);
        if (!ev) {
            ++r.ignored;
            continue;
        }
        if (o.trueIndex >= 0) {
            r.emitted.push_back(ev->index);
            r.expected.push_back(o.trueIndex);
        } else {
            ++r.spuriousEmitted;
        }
    }
    return r;
}

} // namespace

TEST_CASE("100% index correctness on non-adversarial warps") {
    const std::vector<Note> notes = buildScore(buildPatternNotes(6)).notes();
    const Score score = buildScore(notes);
    const double dur = notes.back().refTimeSec + 1.0;

    auto check = [&](const WarpParams& wp, double jitter, const char* name) {
        WarpModel model(wp, dur);
        std::vector<DetectedOnset> stream = buildOnsetStream(notes, model.groundTruth());
        if (jitter > 0.0) {
            AdversaryParams ap;
            ap.jitterSec = jitter;
            ap.seed      = 7;
            stream = perturb(stream, ap);
        }
        const FollowResult r = follow(score, stream);
        CAPTURE(name);
        CHECK(vptest::indexCorrectness(
                  [&] {
                      std::vector<NoteEvent> evs;
                      for (int idx : r.emitted)
                          evs.push_back(NoteEvent{idx, 0.0, 1.0f});
                      return evs;
                  }(),
                  r.expected) == doctest::Approx(1.0));
    };

    check(WarpParams{1.0, 0.0, 30.0, {}}, 0.0, "identity");
    check(WarpParams{1.15, 0.0, 30.0, {}}, 0.0, "global tempo +15%");
    check(WarpParams{1.0, 0.06, 6.0, {}}, 0.0, "smooth drift");
    check(WarpParams{1.0, 0.0, 30.0, {}}, 0.008, "timing jitter 8ms");
    // Phasing ramp: accelerate for a stretch, then hold the gained lead.
    check(WarpParams{1.0, 0.0, 30.0, {{2.0, 4.0, 0.20}}}, 0.004, "phasing ramp");
}

TEST_CASE("Recovers within <= 2 cells after a single dropped onset") {
    const std::vector<Note> notes = buildPatternNotes(6);
    const Score score = buildScore(notes);
    WarpModel model(WarpParams{1.05, 0.0, 30.0, {}}, notes.back().refTimeSec + 1.0);
    std::vector<DetectedOnset> stream = buildOnsetStream(notes, model.groundTruth());

    // Drop one onset in the middle.
    const std::size_t dropAt = 20;
    stream.erase(stream.begin() + static_cast<std::ptrdiff_t>(dropAt));

    const FollowResult r = follow(score, stream);
    std::vector<NoteEvent> evs;
    for (int idx : r.emitted)
        evs.push_back(NoteEvent{idx, 0.0, 1.0f});

    const int rec = vptest::recoveryLength(evs, r.expected, dropAt - 1);
    CAPTURE(rec);
    REQUIRE(rec >= 0);
    CHECK(rec <= 2);
}

TEST_CASE("Recovers within <= 2 cells after a single inserted onset") {
    const std::vector<Note> notes = buildPatternNotes(6);
    const Score score = buildScore(notes);
    WarpModel model(WarpParams{0.95, 0.0, 30.0, {}}, notes.back().refTimeSec + 1.0);
    std::vector<DetectedOnset> stream = buildOnsetStream(notes, model.groundTruth());

    // Insert a spurious onset shortly after onset 20.
    DetectedOnset spur;
    spur.tSec      = stream[20].tSec + 0.04;
    spur.f0Hz      = static_cast<float>(midiToHz(65));
    spur.f0Conf    = 0.6f;
    spur.trueIndex = -1;
    stream.insert(stream.begin() + 21, spur);

    const FollowResult r = follow(score, stream);
    std::vector<NoteEvent> evs;
    for (int idx : r.emitted)
        evs.push_back(NoteEvent{idx, 0.0, 1.0f});

    const int rec = vptest::recoveryLength(evs, r.expected, 19);
    CAPTURE(rec);
    CAPTURE(r.spuriousEmitted);
    CAPTURE(r.ignored);
    REQUIRE(rec >= 0);
    CHECK(rec <= 2);
}

TEST_CASE("No permanent desync over a long run with sparse perturbations") {
    const std::vector<Note> notes = buildPatternNotes(20); // 160 notes
    const Score score = buildScore(notes);
    WarpModel model(WarpParams{1.0, 0.04, 10.0, {{5.0, 8.0, 0.15}}}, notes.back().refTimeSec + 1.0);
    std::vector<DetectedOnset> stream = buildOnsetStream(notes, model.groundTruth());

    AdversaryParams ap;
    ap.dropProb   = 0.03;
    ap.insertProb = 0.03;
    ap.jitterSec  = 0.005;
    ap.seed       = 99;
    stream = perturb(stream, ap);

    const FollowResult r = follow(score, stream);
    REQUIRE(r.emitted.size() > 100);

    // The tail must be perfectly tracked (no permanent desync).
    int tailCorrect = 0;
    const int tail = 20;
    for (int i = 0; i < tail; ++i) {
        const std::size_t idx = r.emitted.size() - 1 - static_cast<std::size_t>(i);
        if (r.emitted[idx] == r.expected[idx])
            ++tailCorrect;
    }
    CHECK(tailCorrect == tail);

    // Overall index correctness stays high even under dense (6%) perturbation.
    // The hard guarantees are asserted separately: 100% on clean warps, <=2-cell
    // recovery after a slip, and the fully-correct tail above (no permanent
    // desync). Each perturbation costs a short transient, so per-note correctness
    // under this much noise realistically lands around 0.85.
    std::vector<NoteEvent> evs;
    for (int idx : r.emitted)
        evs.push_back(NoteEvent{idx, 0.0, 1.0f});
    CHECK(vptest::indexCorrectness(evs, r.expected) > 0.8);
}

TEST_CASE("onTick advances through a repeated-pitch run when onsets are missed") {
    // A run of the same note (the ~8m40s case): 12 re-bows all at pitch 69.
    std::vector<Note> notes;
    for (int i = 0; i < 12; ++i)
        notes.push_back(Note{0.3 + i * 0.25, 69, 0.2});
    const Score score = buildScore(notes);

    LiveFollower fol(score);
    // Establish position + tempo with two real onsets, then drop the rest.
    fol.onOnset(0.30, static_cast<float>(midiToHz(69)), 1.0f); // index 0
    fol.onOnset(0.55, static_cast<float>(midiToHz(69)), 1.0f); // index 1
    REQUIRE(fol.state().index == 1);

    int ticks = 0;
    for (double now = 0.56; now <= 4.0; now += 0.01)
        if (fol.onTick(now))
            ++ticks;

    // The index kept climbing on the tempo grid instead of stalling at 1.
    CAPTURE(ticks);
    CHECK(fol.state().index >= 8);
}

TEST_CASE("onTick does not advance outside a repeated-pitch run") {
    // Varied pitches: the next note differs, so the time-driven net stays disabled
    // and normal passages remain purely onset-driven.
    const std::vector<Note> notes = buildPatternNotes(4);
    const Score score = buildScore(notes);

    LiveFollower fol(score);
    fol.onOnset(notes[0].refTimeSec, static_cast<float>(midiToHz(notes[0].pitchMidi)), 1.0f);
    fol.onOnset(notes[1].refTimeSec, static_cast<float>(midiToHz(notes[1].pitchMidi)), 1.0f);
    const int idxBefore = fol.state().index;

    for (double now = notes[1].refTimeSec; now <= notes.back().refTimeSec + 2.0; now += 0.01)
        CHECK(!fol.onTick(now));
    CHECK(fol.state().index == idxBefore);
}

TEST_CASE("forceResync sets the index for the manual backup control") {
    const std::vector<Note> notes = buildPatternNotes(4);
    const Score score = buildScore(notes);
    LiveFollower fol(score);
    fol.onOnset(0.3, static_cast<float>(midiToHz(69)), 1.0f);
    fol.forceResync(10);
    CHECK(fol.state().index == 10);
}
