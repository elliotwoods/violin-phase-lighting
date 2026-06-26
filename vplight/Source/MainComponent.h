// The shell's main window, refactored around Violin 2 (the live instrument).
// Layout: preview on the LEFT (ScoreView over four stacked light-lane strips, the
// live violin's strip largest), options sidebar on the RIGHT, status strip along the
// bottom.
//
// All four violins run SIMULTANEOUSLY when playing:
//   - Violin 2 (the SoloLive violin) is followed live from an audio input (Live mode)
//     or by a simulated source through the same detector/follower (Simulate mode).
//   - Violins 1/3/4 play freely from their MIDI on a local BPM clock.
// Every violin's light cues go out over BOTH MIDI (discrete note on/off on its own
// channel) and OSC (continuous ADSR levels at /vp/violin/<n>/light/<id>), scaled by a
// per-track level; the OSC levels are what the lane strips preview.
//
// Control comes in over OSC too: /vp/start, /vp/stop, /vp/bpm, /vp/violin/<n>/level.
#pragma once

#include "AppSettings.h"
#include "AudioPipeline.h"
#include "AudioSimRunner.h"
#include "LaneVisualiser.h"
#include "MidiOutputSink.h"
#include "OscInput.h"
#include "OscOutputSink.h"
#include "ScoreView.h"
#include "SimPlayer.h"
#include "TransportButton.h"
#include "ViolinOutputSink.h"

#include "vpcore/AdsrEngine.h"
#include "vpcore/Clock.h"
#include "vpcore/CueRouter.h"
#include "vpcore/LiveFollower.h"
#include "vpcore/Score.h"
#include "vpcore/synth/Scenario.h"
#include "vpcore/synth/WarpModel.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace vplight {

class MainComponent : public juce::Component,
                      private juce::Timer,
                      private juce::ChangeListener {
public:
    MainComponent();
    ~MainComponent() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    enum class Mode { Live, Simulate };
    enum class SimSource { Event, AudioReal, AudioSynth };
    enum class Transport { Stopped, Playing, Paused };

    // A plain container whose resized() just calls a layout lambda; used for the pinned
    // header and each tab page so the layout code can live in MainComponent.
    class Panel : public juce::Component {
    public:
        std::function<void()> onResized;
        void resized() override {
            if (onResized)
                onResized();
        }
    };

    // One loaded violin.
    struct Violin {
        std::unique_ptr<vpcore::Score> score;
        juce::String                   label;
        bool                           live = false;
        int                            violinId = 0; // manifest id (also the MIDI channel)
        std::string                    audioPath;     // resolved real recording
        std::string                    synthPath;     // data/synth/...wav (may not exist)
        int                            lightLo = 48, lightHi = 71;
    };

    // Per-violin output chain. osc/sink persist (they hold the OSC socket + the
    // preview snapshot); adsr/router are rebuilt on demand (start/stop/settings).
    struct ViolinEngine {
        std::unique_ptr<OscOutputSink>      osc;
        std::unique_ptr<ViolinOutputSink>   sink;
        std::unique_ptr<vpcore::AdsrEngine> adsr;
        std::unique_ptr<vpcore::CueRouter>  router;
    };

    // setup
    void loadViolins();
    void initEngines();    // build persistent osc/sink chains + lane strips (once)
    void rebuildEngines(); // (re)build adsr/router; (re)schedule the loop violins
    void buildUI();
    void buildHeader();
    void buildSimTab();
    void buildLightTab();
    void buildMixTab();
    void buildAudioTab();
    void buildDisplayTab();
    void applyLaneLayout();
    void refreshScoreTracks();
    void applyScenarioPreset(int scenarioId);
    void onSimParamChanged();
    void layoutSimContent(int width);

    // control handlers
    void setMode(Mode m);
    void armSimulation();   // build warp/buffer/stream for Violin 2 (does not start)
    void resetFollowers();  // reset the Violin-2 follower/detector
    void openAudioSettings();
    void refreshInputChannels();
    void refreshMidiOutputs();
    void openMidiOut();
    void connectOscOut();
    void connectOscIn();
    void applyAdsrFromSliders();
    void applyDisplayToggles();
    void doResync();
    void setBpm(double bpm);
    void setViolinLevel(int violinIndex, float level);  // by load index
    void setViolinLevelById(int violinId, float level); // by manifest id (OSC path)
    void applyLevelsToFaders();

    // transport (global start/stop, shared by the buttons and OSC)
    void startPlayback();
    void stopPlayback();
    void pausePlayback();
    void togglePlay();
    void seekTo(double sec);
    void setSpeed(double x);
    void rewindToStart();      // jump playhead to 0:00, keep play/pause state
    void skipBy(double delta); // nudge playhead by delta seconds (clamped)
    void updateStateLabel();   // refresh the STOPPED/PLAYING/PAUSED indicator

    // persistence
    AppSettings collectSettings() const;
    void        applySettings(const AppSettings& s);
    void        savePresetDialog();
    void        loadPresetDialog();

    // per-frame
    void timerCallback() override;
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    int  gtIndexAtPerfTime(double perfTimeSec) const;
    juce::String modeSourceSummary() const;

    const vpcore::Score& liveScore() const { return *violins_[(size_t)liveViolin_].score; }
    int    channelForViolin(int index) const;
    double loopLengthSec(const vpcore::Score& s) const;

    // ---- engine ----
    std::vector<Violin>                   violins_;
    int                                   liveViolin_ = 0;
    vpcore::AdsrParams                    currentAdsr_;
    std::unique_ptr<std::atomic<float>[]> level_;       // per violin [0,1], default 1
    MidiOutputSink                        midiOut_;     // shared device, channel per violin
    OscInput                              oscIn_;

    // Two performance clocks driven from one timeline: Violin-2 cues run on perf time;
    // the loops run on a clock that advances at bpm/120 (so live BPM is phase-continuous).
    vpcore::ManualClock perfClock_;
    vpcore::ManualClock loopClock_;

    // Declared AFTER violins_/level_/midiOut_/the clocks it references, so the engines
    // (and the CueRouters/sinks holding those refs) are destroyed first.
    std::vector<ViolinEngine>             engines_;     // parallel to violins_

    double bpm_            = 140.0;
    double perfTime_       = 0.0; // performance seconds since Start (advances while Playing)
    double loopPhase_      = 0.0; // native (120-BPM) seconds accumulated for the loops
    double liveStreamPrev_ = 0.0; // last pipeline stream time (for dt accumulation)
    // Loops are pre-tiled this many NATIVE (120-BPM) seconds; the loop clock runs at
    // bpm/120, so this covers 30 real minutes even at the 240-BPM cap. Re-trigger Start
    // to continue a longer run.
    static constexpr double kLoopHorizonSec = 3600.0;

    // live
    juce::AudioDeviceManager           deviceManager_;
    std::unique_ptr<AudioPipeline>     pipeline_;

    // simulate (Violin 2 only)
    Mode       mode_      = Mode::Simulate;
    SimSource  simSource_ = SimSource::Event;
    Transport  transport_ = Transport::Stopped;
    std::unique_ptr<vpcore::WarpModel>    warp_;
    std::vector<double>                   gtOnsetTimes_;
    std::unique_ptr<vpcore::LiveFollower> simFollower_;
    std::vector<vpcore::DetectedOnset>    simStream_;
    std::size_t                           simPos_ = 0;
    std::unique_ptr<AudioSimRunner>       audioSim_;
    std::unique_ptr<SimPlayer>            simPlayer_;
    std::vector<float>                    simAudio_;
    double                                simAudioRate_ = 0.0;
    bool                                  simArmed_   = false;
    double                                lastTickSec_ = 0.0;
    bool                                  scrubbing_  = false;
    juce::String                          eventLine_;

    // ---- UI ----
    ScoreView                                    scoreView_;
    std::vector<std::unique_ptr<LaneVisualiser>> laneStrips_;  // parallel to violins_
    std::vector<std::unique_ptr<juce::Label>>    stripLabels_; // parallel to violins_

    Panel                 header_;
    juce::TabbedComponent tabs_{juce::TabbedButtonBar::TabsAtTop};
    Panel                 simTab_, lightTab_, mixTab_, audioTab_, dispTab_;

    juce::Label    modeHdr_, bpmHdr_, simHdr_, adsrHdr_, mixHdr_, audioHdr_, midiHdr_, oscHdr_,
        oscInHdr_, dispHdr_;
    juce::ComboBox modeBox_;

    // transport
    TransportButton rewindBtn_{TransportButton::Kind::Rewind};
    TransportButton skipBackBtn_{TransportButton::Kind::SkipBack};
    TransportButton playBtn_{TransportButton::Kind::PlayPause};
    TransportButton skipFwdBtn_{TransportButton::Kind::SkipFwd};
    TransportButton stopBtn_{TransportButton::Kind::Stop};
    juce::Label      stateLabel_; // STOPPED / PLAYING / PAUSED
    juce::Slider     posSlider_;
    juce::Label      timeLabel_;
    juce::Slider     speedSlider_;
    juce::Label      speedLabel_;
    juce::Slider     bpmSlider_;

    // Simulation tab scrolls (many parameter sliders).
    juce::Viewport   simScrollVp_;
    Panel            simContent_;
    juce::ComboBox   simSourceBox_;
    juce::ComboBox   simScenarioBox_;
    juce::TextButton resyncBtn_{"Resync (manual backup)"};
    juce::Label      simDesc_;
    juce::TextButton savePresetBtn_{"Save preset..."};
    juce::TextButton loadPresetBtn_{"Load preset..."};
    std::unique_ptr<juce::FileChooser> chooser_;

    static constexpr int kNumWarp = 4, kNumAdv = 5, kNumTone = 6;
    juce::Label  warpHdr_, advHdr_, toneHdr_;
    juce::Slider warpS_[kNumWarp];
    juce::Label  warpL_[kNumWarp];
    juce::Slider advS_[kNumAdv];
    juce::Label  advL_[kNumAdv];
    juce::Slider toneS_[kNumTone];
    juce::Label  toneL_[kNumTone];

    static constexpr int kNumAdsr = 6;
    juce::Slider     adsrSliders_[kNumAdsr];
    juce::Label      adsrLabels_[kNumAdsr];

    // Mix tab: per-violin level faders (parallel to violins_).
    std::vector<std::unique_ptr<juce::Slider>> levelSliders_;
    std::vector<std::unique_ptr<juce::Label>>  levelLabels_;

    // Audio & OSC tab.
    juce::ComboBox   inputChannelBox_;
    juce::TextButton audioBtn_{"Audio device settings"};
    juce::ComboBox   midiOutBox_;
    juce::TextEditor hostEditor_;
    juce::TextEditor portEditor_;
    juce::TextButton oscBtn_{"Connect OSC out"};
    juce::TextEditor oscInPortEditor_;
    juce::TextButton oscInBtn_{"Listen OSC in"};

    juce::ToggleButton gridToggle_{"Gridlines"};
    juce::ToggleButton numbersToggle_{"Lane numbers"};
    juce::ToggleButton namesToggle_{"Note names"};
    juce::ToggleButton followToggle_{"Follow playhead (score view)"};

    juce::Label statusLabel_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};

} // namespace vplight
