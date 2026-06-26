#include <doctest/doctest.h>

#include "vpcore/Levels.h"

using namespace vpcore;
using doctest::Approx;

TEST_CASE("applyLevel scales the light value and clamps to [0,1]") {
    CHECK(applyLevel(1.0f, 1.0f) == Approx(1.0f));
    CHECK(applyLevel(1.0f, 0.5f) == Approx(0.5f));
    CHECK(applyLevel(0.8f, 0.25f) == Approx(0.2f));
    CHECK(applyLevel(0.8f, 0.0f) == Approx(0.0f));  // level 0 -> dark
    CHECK(applyLevel(2.0f, 1.0f) == Approx(1.0f));  // clamp high
    CHECK(applyLevel(-1.0f, 1.0f) == Approx(0.0f)); // clamp low
}

TEST_CASE("velocityFromBrightness scales velocity by level and clamps to 0..127") {
    CHECK(velocityFromBrightness(127, 1.0f) == 127);
    CHECK(velocityFromBrightness(100, 0.5f) == 50);
    CHECK(velocityFromBrightness(127, 0.0f) == 0); // level 0 -> 0 (sink floors to 1)
    CHECK(velocityFromBrightness(0, 1.0f) == 0);
    CHECK(velocityFromBrightness(127, 2.0f) == 127); // level clamped to 1
}
