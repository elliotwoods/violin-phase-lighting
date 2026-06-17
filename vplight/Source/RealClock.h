// Wall-clock implementation of vpcore::Clock for the shell. Pure std::chrono — no
// JUCE — so it can also be used by simple command-line harnesses.
#pragma once

#include "vpcore/Clock.h"

#include <chrono>

namespace vplight {

class RealClock : public vpcore::Clock {
public:
    RealClock() : start_(std::chrono::steady_clock::now()) {}

    double nowSec() const override {
        const auto now = std::chrono::steady_clock::now();
        return std::chrono::duration<double>(now - start_).count();
    }

    void reset() { start_ = std::chrono::steady_clock::now(); }

private:
    std::chrono::steady_clock::time_point start_;
};

} // namespace vplight
