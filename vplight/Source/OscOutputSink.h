// OSC implementation of vpcore::OutputSink, targeting MadMapper.
// Default schema (spec §4.3): continuous intensity at "/vp/light/<id>" as a float
// in [0,1]; optional discrete "/vp/light/<id>/on" and ".../off". The address
// prefix is configurable to match the MadMapper control surface.
//
// OSC is sent from whatever thread calls sendLight (the shell drives this from a
// non-realtime timer, never the audio thread).
#pragma once

#include "vpcore/OutputSink.h"

#include <juce_osc/juce_osc.h>

#include <string>

namespace vplight {

class OscOutputSink : public vpcore::OutputSink {
public:
    bool connect(const juce::String& host, int port) {
        connected_ = sender_.connect(host, port);
        return connected_;
    }

    void disconnect() {
        sender_.disconnect();
        connected_ = false;
    }

    bool isConnected() const { return connected_; }

    void setAddressPrefix(const std::string& prefix) { prefix_ = prefix; }

    void sendLight(int lightId, float value) override {
        if (!connected_)
            return;
        sender_.send(juce::OSCAddressPattern(address(lightId)), value);
    }

    void sendLightOn(int lightId, int velocity) override {
        if (!connected_)
            return;
        sender_.send(juce::OSCAddressPattern(address(lightId) + "/on"), velocity / 127.0f);
    }

    void sendLightOff(int lightId) override {
        if (!connected_)
            return;
        sender_.send(juce::OSCAddressPattern(address(lightId) + "/off"), 0.0f);
    }

private:
    juce::String address(int lightId) const {
        return juce::String(prefix_) + juce::String(lightId);
    }

    juce::OSCSender sender_;
    bool            connected_ = false;
    std::string     prefix_    = "/vp/light/";
};

} // namespace vplight
