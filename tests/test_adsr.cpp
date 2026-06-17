#include <doctest/doctest.h>

#include "vpcore/AdsrEngine.h"

using namespace vpcore;
using doctest::Approx;

// Defaults mirror reference/midi-notes-preview: attack 0.05, decay 0.5,
// sustain 0.5, release 0.2, brightMin 0.8, brightMax 1.0.
// Velocity 127 -> peak = 0.8 + 0.2*1 = 1.0; sustain level = 0.5.

TEST_CASE("ADSR follows analytic linear ramps") {
    AdsrEngine eng; // default params
    const int ch = 60;
    eng.trigger(ch, 127, 0.0);

    CHECK(eng.render(ch, 0.000) == Approx(0.0));   // start of attack
    CHECK(eng.render(ch, 0.025) == Approx(0.5));   // halfway up attack
    CHECK(eng.render(ch, 0.050) == Approx(1.0));   // peak; enters decay
    CHECK(eng.render(ch, 0.300) == Approx(0.75));  // halfway down decay
    CHECK(eng.render(ch, 0.550) == Approx(0.5));   // sustain level reached
    CHECK(eng.render(ch, 1.000) == Approx(0.5));   // holds at sustain

    eng.release(ch, 1.000);
    CHECK(eng.render(ch, 1.000) == Approx(0.5));   // release starts from current
    CHECK(eng.render(ch, 1.100) == Approx(0.25));  // halfway down release
    CHECK(eng.render(ch, 1.200) == Approx(0.0));   // idle
    CHECK(eng.render(ch, 2.000) == Approx(0.0));
}

TEST_CASE("Retrigger ramps from the current value, not zero") {
    AdsrEngine eng;
    const int ch = 1;
    eng.trigger(ch, 127, 0.0);
    CHECK(eng.render(ch, 0.025) == Approx(0.5)); // mid-attack

    // Retrigger mid-fade: new attack should start from 0.5, not 0.
    eng.trigger(ch, 127, 0.025);
    CHECK(eng.render(ch, 0.050) == Approx(0.75)); // 0.5 + (1.0-0.5)*0.5
}

TEST_CASE("Release ramps from the current value down to zero") {
    AdsrEngine eng;
    const int ch = 2;
    eng.trigger(ch, 127, 0.0);
    CHECK(eng.render(ch, 0.025) == Approx(0.5)); // mid-attack, value now 0.5

    eng.release(ch, 0.025);
    CHECK(eng.render(ch, 0.125) == Approx(0.25)); // halfway: 0.5*(1-0.5)
    CHECK(eng.render(ch, 0.225) == Approx(0.0));
}

TEST_CASE("Velocity scales the peak via brightMin/brightMax") {
    AdsrEngine eng;
    const int ch = 3;
    eng.trigger(ch, 0, 0.0); // velocity 0 -> peak = brightMin = 0.8
    CHECK(eng.render(ch, 0.050) == Approx(0.8));
    CHECK(eng.render(ch, 0.550) == Approx(0.4)); // sustain = 0.8 * 0.5
}

TEST_CASE("Zero-duration stages snap (one transition per sample, as in JS)") {
    AdsrParams p;
    p.attack = 0.0;
    p.decay  = 0.0;
    AdsrEngine eng(p);
    const int ch = 4;
    eng.trigger(ch, 127, 0.0);
    // Each sample() advances at most one stage: attack=0 snaps to peak (enters
    // decay); the next sample with decay=0 snaps to the sustain level.
    CHECK(eng.render(ch, 0.0)   == Approx(1.0)); // attack snapped to peak
    CHECK(eng.render(ch, 0.001) == Approx(0.5)); // decay snapped to sustain
    CHECK(eng.render(ch, 0.002) == Approx(0.5)); // holds
}

TEST_CASE("Untouched channels render zero") {
    AdsrEngine eng;
    CHECK(eng.render(999, 1.0) == Approx(0.0));
    CHECK(eng.render(-1, 1.0) == Approx(0.0));
}
