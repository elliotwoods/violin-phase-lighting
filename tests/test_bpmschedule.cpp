#include <doctest/doctest.h>

#include "vpcore/BpmSchedule.h"

using namespace vpcore;
using doctest::Approx;

static std::vector<LightCue> sampleCues() {
    return {{0.0, 48, 100, 0.5}, {1.0, 49, 110, 0.25}, {2.0, 50, 90, 1.0}};
}

TEST_CASE("scaleCuesToBpm: 120 BPM is identity (the native anchor)") {
    const auto in  = sampleCues();
    const auto out = scaleCuesToBpm(in, 120.0);
    REQUIRE(out.size() == in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        CHECK(out[i].refTimeSec == Approx(in[i].refTimeSec));
        CHECK(out[i].durationSec == Approx(in[i].durationSec));
        CHECK(out[i].lightId == in[i].lightId);   // preserved
        CHECK(out[i].velocity == in[i].velocity); // preserved
    }
}

TEST_CASE("scaleCuesToBpm: faster compresses, slower stretches") {
    const auto in = sampleCues();

    const auto fast = scaleCuesToBpm(in, 240.0); // 120/240 = 0.5
    CHECK(fast[2].refTimeSec == Approx(1.0));
    CHECK(fast[2].durationSec == Approx(0.5));

    const auto slow = scaleCuesToBpm(in, 60.0); // 120/60 = 2.0
    CHECK(slow[2].refTimeSec == Approx(4.0));
    CHECK(slow[2].durationSec == Approx(2.0));

    const auto t140 = scaleCuesToBpm(in, 140.0); // the default playback tempo
    CHECK(t140[1].refTimeSec == Approx(1.0 * 120.0 / 140.0));
}

TEST_CASE("scaleCuesToBpm: empty -> empty; non-positive bpm -> identity") {
    CHECK(scaleCuesToBpm({}, 140.0).empty());
    const auto out = scaleCuesToBpm(sampleCues(), 0.0);
    CHECK(out[2].refTimeSec == Approx(2.0)); // guarded identity
}

TEST_CASE("tileCuesToHorizon repeats at the loop period") {
    const std::vector<LightCue> loop = {{0.0, 48, 100, 0.2}, {1.0, 49, 100, 0.2}};
    const auto tiled = tileCuesToHorizon(loop, 2.0, 5.0); // iterations at offset 0,2,4
    REQUIRE(tiled.size() == 5);                            // t = 0,1,2,3,4 (t=5 excluded)
    CHECK(tiled[0].refTimeSec == Approx(0.0));
    CHECK(tiled[1].refTimeSec == Approx(1.0));
    CHECK(tiled[2].refTimeSec == Approx(2.0));
    CHECK(tiled[4].refTimeSec == Approx(4.0));
    CHECK(tiled[4].lightId == 48); // wrapped back to the loop's first cue
}

TEST_CASE("tileCuesToHorizon: degenerate inputs return the input unchanged") {
    const std::vector<LightCue> loop = {{0.0, 48, 100, 0.2}};
    CHECK(tileCuesToHorizon(loop, 0.0, 5.0).size() == loop.size()); // bad period
    CHECK(tileCuesToHorizon(loop, 2.0, 0.0).size() == loop.size()); // bad horizon
    CHECK(tileCuesToHorizon({}, 2.0, 5.0).empty());
}
