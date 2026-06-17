// Abstract output for per-light intensity. Implemented as OSC (to MadMapper) in
// the shell; a recording sink in tests captures the full timestamped stream so the
// output can be asserted against ground truth.
#pragma once

#include <vector>

namespace vpcore {

class OutputSink {
public:
    virtual ~OutputSink() = default;

    // Called once per output batch with the current time, before the sendLight
    // calls for that batch. Default no-op; recording/timestamping sinks override.
    virtual void beginBatch(double /*tSec*/) {}

    // Continuous intensity in [0,1] for a light id.
    virtual void sendLight(int lightId, float value) = 0;

    // Optional discrete on/off (default no-ops; OSC/MIDI sinks may override).
    virtual void sendLightOn(int /*lightId*/, int /*velocity*/) {}
    virtual void sendLightOff(int /*lightId*/) {}
};

// Captures every sendLight call with the time it was sent (the time is stamped by
// the caller via setTime before each batch).
class RecordingSink : public OutputSink {
public:
    struct Sample {
        double tSec;
        int    lightId;
        float  value;
    };

    void beginBatch(double tSec) override { now_ = tSec; }
    void sendLight(int lightId, float value) override { log_.push_back({now_, lightId, value}); }

    const std::vector<Sample>& log() const { return log_; }

    // Value last sent for a light at or before tSec (0 if never).
    float valueAt(int lightId, double tSec) const {
        float v = 0.0f;
        for (const auto& s : log_)
            if (s.lightId == lightId && s.tSec <= tSec + 1e-9)
                v = s.value;
        return v;
    }

private:
    double              now_ = 0.0;
    std::vector<Sample> log_;
};

} // namespace vpcore
