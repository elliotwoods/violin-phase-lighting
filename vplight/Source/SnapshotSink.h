// An OutputSink that forwards to a downstream sink (OSC) and also keeps the latest
// value per light so the GUI can render the current state. All access is on the
// message thread (the CueRouter tick and the GUI paint share it), so no locking.
#pragma once

#include "vpcore/OutputSink.h"

#include <unordered_map>
#include <utility>
#include <vector>

namespace vplight {

class SnapshotSink : public vpcore::OutputSink {
public:
    void setDownstream(vpcore::OutputSink* d) { downstream_ = d; }

    void beginBatch(double tSec) override {
        if (downstream_)
            downstream_->beginBatch(tSec);
    }

    void sendLight(int lightId, float value) override {
        latest_[lightId] = value;
        if (downstream_)
            downstream_->sendLight(lightId, value);
    }

    void sendLightOn(int lightId, int velocity) override {
        if (downstream_)
            downstream_->sendLightOn(lightId, velocity);
    }
    void sendLightOff(int lightId) override {
        if (downstream_)
            downstream_->sendLightOff(lightId);
    }

    std::vector<std::pair<int, float>> snapshot() const {
        return {latest_.begin(), latest_.end()};
    }

private:
    vpcore::OutputSink*            downstream_ = nullptr;
    std::unordered_map<int, float> latest_;
};

} // namespace vplight
