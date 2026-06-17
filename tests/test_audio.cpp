#include <doctest/doctest.h>

#include "vpcore/AudioFile.h"

#include <string>

using namespace vpcore;
using doctest::Approx;

namespace {
std::string corpus(const std::string& rel) { return std::string(VP_CORPUS_DIR) + "/" + rel; }
}

TEST_CASE("Decodes a corpus MP3 to mono at 48 kHz") {
    const AudioBuffer a = loadAudioMono(corpus("Source audio/Violin 1 track loop .mp3"));
    CHECK(a.sampleRate == Approx(48000.0));
    CHECK(a.samples.size() > 48000); // well over a second of audio
    CHECK(a.durationSec() > 1.0);
}

TEST_CASE("Linear resample changes length by the rate ratio") {
    AudioBuffer a;
    a.sampleRate = 48000.0;
    a.samples.assign(48000, 0.25f); // 1 second
    const AudioBuffer b = resampleLinear(a, 24000.0);
    CHECK(b.sampleRate == Approx(24000.0));
    CHECK(b.samples.size() == 24000);
    CHECK(b.samples[100] == Approx(0.25f));
}
