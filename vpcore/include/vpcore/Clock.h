// Time source abstraction. The shell uses a real wall clock; tests use a manual
// clock advanced deterministically so the "live" path can be driven from synthetic
// data without real time.
#pragma once

namespace vpcore {

class Clock {
public:
    virtual ~Clock() = default;
    virtual double nowSec() const = 0;
};

// Test clock: time only moves when advanced.
class ManualClock : public Clock {
public:
    explicit ManualClock(double t = 0.0) : t_(t) {}
    double nowSec() const override { return t_; }
    void   set(double t) { t_ = t; }
    void   advance(double dt) { t_ += dt; }

private:
    double t_;
};

} // namespace vpcore
