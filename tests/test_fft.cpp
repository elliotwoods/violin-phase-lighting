#include <doctest/doctest.h>

#include "vpcore/Fft.h"

#include <cmath>
#include <complex>
#include <vector>

using namespace vpcore;
using doctest::Approx;

namespace {
constexpr double kPi = 3.14159265358979323846;
}

TEST_CASE("FFT localises a pure sinusoid in the correct bin") {
    const int N = 64;
    auto fft = makeRealFft(N);
    const int k0 = 5;
    std::vector<float> x(N);
    for (int n = 0; n < N; ++n)
        x[n] = static_cast<float>(std::cos(2.0 * kPi * k0 * n / N));

    std::vector<float> mag;
    fft->magnitude(x.data(), mag);
    REQUIRE(mag.size() == static_cast<std::size_t>(N / 2 + 1));

    int peak = 0;
    for (int i = 1; i < static_cast<int>(mag.size()); ++i)
        if (mag[i] > mag[peak])
            peak = i;
    CHECK(peak == k0);
}

TEST_CASE("FFT of a DC signal concentrates energy at bin 0") {
    const int N = 32;
    auto fft = makeRealFft(N);
    std::vector<float> x(N, 1.0f);
    std::vector<float> mag;
    fft->magnitude(x.data(), mag);
    CHECK(mag[0] == Approx(static_cast<float>(N)));
    for (int i = 1; i < static_cast<int>(mag.size()); ++i)
        CHECK(mag[i] == Approx(0.0f).epsilon(0.001));
}

TEST_CASE("Non-power-of-two size is supported (pocketfft handles any size)") {
    const int N = 48; // not a power of two
    auto fft = makeRealFft(N);
    const int k0 = 6;
    std::vector<float> x(N);
    for (int n = 0; n < N; ++n)
        x[n] = static_cast<float>(std::cos(2.0 * kPi * k0 * n / N));

    std::vector<float> mag;
    fft->magnitude(x.data(), mag);
    REQUIRE(mag.size() == static_cast<std::size_t>(N / 2 + 1));

    int peak = 0;
    for (int i = 1; i < static_cast<int>(mag.size()); ++i)
        if (mag[i] > mag[peak])
            peak = i;
    CHECK(peak == k0);
}

TEST_CASE("Non-positive FFT size throws") {
    CHECK_THROWS(makeRealFft(0));
}
