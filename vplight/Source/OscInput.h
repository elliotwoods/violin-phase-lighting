// OscInput: receives performance control over OSC and dispatches to callbacks on the
// MESSAGE thread (MessageLoopCallback), so handlers can touch the UI/engine state
// without locking against the GUI timer.
//
// Address scheme:
//   /vp/start                     -> onStart()
//   /vp/stop                      -> onStop()
//   /vp/bpm   <float>             -> onBpm(value)      (alias /vp/clock)
//   /vp/violin/<n>/level <float>  -> onLevel(n, value) in [0,1]
#pragma once

#include <juce_osc/juce_osc.h>

#include <functional>

namespace vplight {

class OscInput : private juce::OSCReceiver::Listener<juce::OSCReceiver::MessageLoopCallback> {
public:
    std::function<void()>          onStart;
    std::function<void()>          onStop;
    std::function<void(double)>    onBpm;
    std::function<void(int, float)> onLevel;

    OscInput() { receiver_.addListener(this); }
    ~OscInput() override {
        receiver_.removeListener(this);
        receiver_.disconnect();
    }

    bool connect(int port) {
        receiver_.disconnect();
        connected_ = receiver_.connect(port);
        port_      = port;
        return connected_;
    }
    void disconnect() {
        receiver_.disconnect();
        connected_ = false;
    }
    bool isConnected() const { return connected_; }
    int  port() const { return port_; }

private:
    static float arg0(const juce::OSCMessage& m) {
        if (m.size() > 0) {
            const auto& a = m[0];
            if (a.isFloat32())
                return a.getFloat32();
            if (a.isInt32())
                return (float)a.getInt32();
        }
        return 0.0f;
    }

    void oscMessageReceived(const juce::OSCMessage& m) override {
        const juce::String a = m.getAddressPattern().toString();
        if (a == "/vp/start") {
            if (onStart)
                onStart();
        } else if (a == "/vp/stop") {
            if (onStop)
                onStop();
        } else if (a == "/vp/bpm" || a == "/vp/clock") {
            if (onBpm)
                onBpm((double)arg0(m));
        } else if (a.startsWith("/vp/violin/") && a.endsWith("/level")) {
            const juce::String rest = a.substring(11); // strip "/vp/violin/"
            const int          n    = rest.upToFirstOccurrenceOf("/", false, false).getIntValue();
            if (onLevel)
                onLevel(n, juce::jlimit(0.0f, 1.0f, arg0(m)));
        }
    }

    void oscBundleReceived(const juce::OSCBundle& b) override {
        for (const auto& e : b)
            if (e.isMessage())
                oscMessageReceived(e.getMessage());
    }

    juce::OSCReceiver receiver_;
    bool              connected_ = false;
    int               port_      = 0;
};

} // namespace vplight
