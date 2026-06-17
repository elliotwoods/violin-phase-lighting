#include <doctest/doctest.h>

#include "vpcore/OfflineAligner.h"
#include "vpcore/synth/SyntheticGenerator.h"
#include "vpcore/synth/WarpModel.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace vpcore;
using doctest::Approx;

namespace {

// A non-trivial reference note sequence (varied pitches so DTW has features).
std::vector<Note> patternNotes() {
    const int pitches[] = {69, 72, 71, 74, 67, 76, 70, 73};
    std::vector<Note> notes;
    double t = 0.3;
    for (int rep = 0; rep < 4; ++rep)
        for (int p : pitches) {
            notes.push_back(Note{t, p, 0.22});
            t += 0.3;
        }
    return notes;
}

double percentile(std::vector<double> v, double pct) {
    if (v.empty())
        return 0.0;
    std::sort(v.begin(), v.end());
    const std::size_t idx =
        std::min(v.size() - 1, static_cast<std::size_t>(pct * (v.size() - 1)));
    return v[idx];
}

} // namespace

TEST_CASE("WarpPath maps and inverts linearly") {
    WarpPath w;
    w.addAnchor(0.0, 0.0);
    w.addAnchor(1.0, 2.0); // performance runs at half speed (2x duration)
    w.finalize();
    CHECK(w.refToPerf(0.5) == Approx(1.0));
    CHECK(w.perfToRef(1.0) == Approx(0.5));
    // Extrapolation beyond the last anchor uses the last slope.
    CHECK(w.refToPerf(2.0) == Approx(4.0));
}

TEST_CASE("bakeCues maps cue times through the warp") {
    WarpPath w;
    w.addAnchor(0.0, 0.0);
    w.addAnchor(10.0, 12.0);
    w.finalize();
    std::vector<LightCue> cues = {{1.0, 50, 100, 0.5}, {5.0, 51, 100, 0.5}};
    const std::vector<LightCue> baked = bakeCues(cues, w);
    REQUIRE(baked.size() == 2);
    CHECK(baked[0].refTimeSec == Approx(1.2));
    CHECK(baked[1].refTimeSec == Approx(6.0));
    CHECK(baked[0].lightId == 50); // other fields preserved
}

TEST_CASE("OfflineAligner recovers an injected warp from synthetic audio") {
    const std::vector<Note> refNotes = patternNotes();
    const double refDur = refNotes.back().refTimeSec + 0.5;

    ToneOptions topt;
    const AudioBuffer refAudio = renderTones(
        [&] {
            std::vector<NoteSpec> ns;
            for (const auto& n : refNotes)
                ns.push_back(NoteSpec{n.refTimeSec, n.pitchMidi, n.durationSec, 100});
            return ns;
        }(),
        topt);

    // Inject a known warp: +6% global tempo plus a gentle drift.
    WarpParams wp;
    wp.globalTempo    = 1.06;
    wp.driftAmount    = 0.03;
    wp.driftPeriodSec = 8.0;
    WarpModel model(wp, refDur);

    const std::vector<NoteSpec> perfNotes = warpNotes(refNotes, model.groundTruth());
    const AudioBuffer perfAudio = renderTones(perfNotes, topt);

    AlignConfig acfg;
    acfg.hopSize = 256; // finer time resolution for the test
    const WarpPath recovered = OfflineAligner::align(refAudio, perfAudio, acfg);
    REQUIRE_FALSE(recovered.empty());

    // Compare recovered ref->perf against ground truth across the note span.
    std::vector<double> errs;
    for (double ref = 0.5; ref < refDur - 0.5; ref += 0.05) {
        const double gt  = model.refToPerf(ref);
        const double est = recovered.refToPerf(ref);
        errs.push_back(std::abs(gt - est));
    }
    const double med = percentile(errs, 0.5);
    const double p95 = percentile(errs, 0.95);
    CAPTURE(med);
    CAPTURE(p95);
    CHECK(med < 0.020); // median < 20 ms
    CHECK(p95 < 0.040); // p95   < 40 ms
}
