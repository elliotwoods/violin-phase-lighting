#include <doctest/doctest.h>

#include "TestKit.h"
#include "vpcore/LiveFollower.h"
#include "vpcore/Manifest.h"
#include "vpcore/Score.h"
#include "vpcore/synth/Scenario.h"
#include "vpcore/synth/WarpModel.h"

#include <string>
#include <vector>

using namespace vpcore;

namespace {
Score loadLiveScoreSubset(int maxNotes) {
    const std::string manifestPath = std::string(VP_CORPUS_DIR) + "/data/manifest.json";
    Manifest m = Manifest::loadFromJson(manifestPath);
    const ViolinEntry* live = nullptr;
    for (const auto& e : m.violins)
        if (e.role == ViolinRole::SoloLive)
            live = &e;
    REQUIRE(live != nullptr);
    Score full = Score::build(*live, m);

    // Take a leading subset to keep the test fast while still exercising the real,
    // highly repetitive phasing sequence.
    std::vector<Note> notes(full.notes().begin(),
                            full.notes().begin() +
                                std::min<std::size_t>(full.notes().size(),
                                                      static_cast<std::size_t>(maxNotes)));
    std::vector<LightCue> cues;
    for (const auto& n : notes)
        cues.push_back(LightCue{n.refTimeSec, n.pitchMidi, 100, n.durationSec});
    return Score::fromLists(notes, cues, 0.015);
}
} // namespace

TEST_CASE("Full-piece integration: follower tracks the REAL repetitive sequence") {
    const Score score = loadLiveScoreSubset(800);
    REQUIRE(score.notes().size() > 100);

    const double dur = score.notes().back().refTimeSec + 1.0;

    // Clean warp (tempo + drift + a phasing ramp): must be 100% correct on the real
    // note sequence despite its extreme repetition.
    WarpModel model(WarpParams{1.04, 0.03, 20.0, {{dur * 0.3, dur * 0.5, 0.15}}}, dur);
    const std::vector<DetectedOnset> clean = buildOnsetStream(score.notes(), model.groundTruth());

    LiveFollower fol(score);
    std::vector<NoteEvent> evs;
    std::vector<int>       expected;
    for (const auto& o : clean)
        if (auto ev = fol.onOnset(o.tSec, o.f0Hz, o.f0Conf)) {
            evs.push_back(*ev);
            expected.push_back(o.trueIndex);
        }
    CHECK(vptest::indexCorrectness(evs, expected) == doctest::Approx(1.0));
}

TEST_CASE("Full-piece integration: recovers from a slip on the real sequence") {
    const Score score = loadLiveScoreSubset(800);
    WarpModel model(WarpParams{0.97, 0.02, 15.0, {}}, score.notes().back().refTimeSec + 1.0);
    std::vector<DetectedOnset> stream = buildOnsetStream(score.notes(), model.groundTruth());

    const std::size_t dropAt = 300;
    stream.erase(stream.begin() + static_cast<std::ptrdiff_t>(dropAt));

    LiveFollower fol(score);
    std::vector<NoteEvent> evs;
    std::vector<int>       expected;
    for (const auto& o : stream)
        if (auto ev = fol.onOnset(o.tSec, o.f0Hz, o.f0Conf)) {
            evs.push_back(*ev);
            expected.push_back(o.trueIndex);
        }

    const int rec = vptest::recoveryLength(evs, expected, dropAt - 1);
    CAPTURE(rec);
    REQUIRE(rec >= 0);
    CHECK(rec <= 2);

    // Tail fully correct: no permanent desync over the full subset.
    const std::size_t n = evs.size();
    for (std::size_t i = n - 10; i < n; ++i)
        CHECK(evs[i].index == expected[i]);
}
