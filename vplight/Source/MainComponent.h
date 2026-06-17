// The shell's main window: hosts the lane visualiser and drives the vpcore engine
// in one of two modes (spec §7):
//   - Live:     follow the live violin from the audio input, fire its cues, OSC out.
//   - Simulate: play a synthetic scenario (warp + optional perturbations) through
//               the exact same follower -> CueRouter -> AdsrEngine path, so the
//               algorithm is watchable without audio hardware (user requirement).
#pragma once

#include "AudioPipeline.h"
#include "LaneVisualiser.h"
#include "OscOutputSink.h"
#include "SnapshotSink.h"

#include "vpcore/AdsrEngine.h"
#include "vpcore/Clock.h"
#include "vpcore/CueRouter.h"
#include "vpcore/LiveFollower.h"
#include "vpcore/Score.h"
#include "vpcore/synth/Scenario.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <vector>

namespace vplight {

class MainComponent : public juce::Component, private juce::Timer {
public:
    MainComponent();
    ~MainComponent() override;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    enum class Mode { Live, Simulate };

    void timerCallback() override;
    void setMode(Mode m);
    void rebuildRouter();
    void startSimulation(bool withPerturbations);
    void openAudioSettings();
    void connectOsc();
    int  cursorLaneForIndex(int index) const;

    // Engine
    std::unique_ptr<vpcore::Score>       score_;
    vpcore::AdsrEngine                   adsr_;
    OscOutputSink                        osc_;
    SnapshotSink                         sink_;
    vpcore::ManualClock                  clock_;
    std::unique_ptr<vpcore::CueRouter>   router_;

    // Live
    juce::AudioDeviceManager             deviceManager_;
    std::unique_ptr<AudioPipeline>       pipeline_;

    // Simulate
    std::unique_ptr<vpcore::LiveFollower>     simFollower_;
    std::vector<vpcore::DetectedOnset>        simStream_;
    std::size_t                               simPos_  = 0;
    double                                    simTime_ = 0.0;
    bool                                      simRunning_ = false;
    double                                    lastTickSec_ = 0.0;

    Mode mode_ = Mode::Simulate;
    int  baseNote_ = 48;
    int  numLanes_ = 24;

    // UI
    LaneVisualiser    viz_;
    juce::TextButton  liveBtn_{"Live"};
    juce::TextButton  simBtn_{"Simulate (clean)"};
    juce::TextButton  simSlipBtn_{"Simulate (phasing+slips)"};
    juce::TextButton  resyncBtn_{"Resync"};
    juce::TextButton  audioBtn_{"Audio settings"};
    juce::TextButton  oscBtn_{"Connect OSC"};
    juce::TextEditor  hostEditor_;
    juce::TextEditor  portEditor_;
    juce::Label       statusLabel_;
    juce::Label       tempoLabel_;
    juce::Label       confLabel_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};

} // namespace vplight
