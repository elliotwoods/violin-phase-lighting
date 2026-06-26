// Test1_FollowTrivial: a minimal app to prove the note-following chain works in the
// trivial case where the audio and the score share one timeline. Group 1 (the audio
// waveform) is the master transport; its playback is streamed through the real
// detector -> LiveFollower (AudioSimRunner), whose committed note index drives
// group 2 (the MIDI notes + lighting-cue timelines and the lane visualiser). When
// the two timelines are aligned, the follower playhead should track the audio
// playhead with no drift. A top-right dropdown switches the detection backend.
#pragma once

#include "CueLaneView.h"
#include "DtwFollower.h"
#include "VelocityPlayhead.h"
#include "TimeAxis.h"
#include "TimeRuler.h"
#include "WaveformView.h"

#include "AudioSimRunner.h"
#include "LaneVisualiser.h"
#include "ScoreView.h"
#include "SimPlayer.h"
#include "TransportButton.h"
#include "ViolinOutputSink.h"

#include "vpcore/AdsrEngine.h"
#include "vpcore/Clock.h"
#include "vpcore/CueRouter.h"
#include "vpcore/Score.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

namespace vplight {

// Translucent veil shown over the whole window while the offline DTW alignment runs; it
// intercepts input so the audio/mode can't change mid-alignment. Progress widgets sit on
// top of it.
class InputVeil : public juce::Component {
public:
    InputVeil() { setInterceptsMouseClicks(true, true); }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colours::black.withAlpha(0.55f)); }
};

class MainComponent : public juce::Component,
                      public juce::Timer,
                      public juce::FileDragAndDropTarget {
public:
    MainComponent();
    ~MainComponent() override;

    void resized() override;
    void paint(juce::Graphics& g) override;
    bool keyPressed(const juce::KeyPress& key) override;
    void parentHierarchyChanged() override;

    // Drag-drop a replacement audio file onto the window.
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    void timerCallback() override;

private:
    // ---- setup ----
    void loadScore();
    void buildUI();
    void loadAudio(const juce::String& path);

    // ---- audio source selection ----
    void scanAudioFiles();     // discover recordings under the known folders
    void populateAudioBox();   // rebuild the dropdown items from audioFiles_
    void selectAudio(int comboId);
    void browseForAudio();     // file chooser for an arbitrary audio file
    void syncAudioSelection(); // reflect the currently loaded file in the dropdown
    void applyScoreScaleForAudio(); // rescale rawScore_ -> score_ to the loaded audio duration
    void refreshScoreData();        // re-point the views at score_ + recompute ranges

    // ---- follow / routing ----
    void rebuildFollow();          // fresh detector+follower over the current buffer
    void rebuildRouter();          // fresh ADSR + cue router, lights cleared
    int  nearestNoteIndex(double tSec) const;

    // ---- DTW offline alignment (background, with progress) ----
    void startAlignment();         // (re)align the whole recording on a worker thread
    void cancelAlignment();        // ask the worker to stop
    void stepAlign();              // poll progress / completion (from timerCallback)
    void reconstructDtwLights(double sec); // render the lit state at a score position
    void updateDtwMarkers();       // push the warped note grid onto the waveform

    // ---- transport ----
    void g1Play();
    void g1Pause();
    void g1Stop();
    void g1TogglePlay();       // Space / play-pause button
    void g1SkipBy(double dt);  // arrow keys / skip buttons: nudge audio pos by dt seconds
    void g1SkipFirst();
    void seekAudio(double sec);
    void updateTransportUi();  // refresh play/pause glyph, state label, time readout
    void seekFeed(double upToSec);  // advance the follower + replay cues up to a time
    void seekFinalize(double sec);  // render lights at the target + reset the playhead
    void stepSeek();                // process one chunk of a large seek (from timerCallback)
    void g2ResyncToAudio();
    void g2ResyncFirst();
    void setFollowMode(int comboId);
    void openAudioSettings();

    int  followIndex() const; // current committed note index for the active mode
    void updateReadouts();

    // ---- audio / engine ----
    juce::AudioDeviceManager   deviceManager_;
    std::unique_ptr<SimPlayer> simPlayer_;

    std::unique_ptr<vpcore::Score> score_;    // active score, scaled to the loaded audio
    std::unique_ptr<vpcore::Score> rawScore_; // unscaled (120-BPM-parsed) reference
    std::vector<float>             audioBuffer_; // master copy (mono)
    double                         audioRate_ = 0.0;
    juce::String                   audioName_;

    // Following system: DTW offline alignment (robust for recordings) or a real-time
    // pitch/onset detector. Combo ids: 1=DTW, 2=Q, 3=STFT.
    enum class FollowMode { Dtw, Q, Stft };

    AudioSimRunner                       audioSim_;
    DtwFollower                          dtw_;
    bool                                 dtwReady_ = false;
    DtwFollower::AlignKind               alignKind_ = DtwFollower::AlignKind::Symbolic;

    // Background DTW alignment: the worker thread runs dtw_.prepare(); the message thread
    // polls these atomics (stepAlign) for progress + completion.
    std::thread        alignThread_;
    std::atomic<bool>  aligning_{false};
    std::atomic<bool>  alignDone_{false};
    std::atomic<bool>  alignCancel_{false};
    std::atomic<bool>  alignOk_{false};
    std::atomic<float> alignProgress_{0.0f};

    vpcore::AdsrEngine                   adsr_;
    ViolinOutputSink                     sink_;
    vpcore::ManualClock                  perfClock_;
    std::unique_ptr<vpcore::CueRouter>   router_;
    FollowMode                           followMode_ = FollowMode::Q;
    DetectorKind                         detector_   = DetectorKind::Q;

    // Live-tunable follow config (initialised from FollowTuning.h defaults).
    vpcore::FollowerConfig   followerCfg_;
    vpcore::PitchOnsetConfig pitchCfg_;

    int    lightLo_       = 48;
    int    lightHi_       = 71;
    double firstNoteSec_  = 0.0;
    double perfTimeSec_   = 0.0;
    int    onsetShown_    = 0;

    // Chunked seek: a large skip is processed a few seconds of audio per timer tick so
    // the progress bar animates instead of the UI freezing (see seekAudio/stepSeek).
    bool   seeking_       = false;
    double seekTargetSec_ = 0.0;
    double seekStartSec_  = 0.0;  // processedSec at seek start, for the progress fraction
    double seekProgress_  = 0.0;  // 0..1, displayed by seekBar_

    // Continuous group-2 playhead: a constant-velocity predict/correct tracker driven by
    // the follower's commits (exact reference times) plus continuous pitch observations
    // (see VelocityPlayhead.h). Lower lag than the old regression+one-pole smoother and
    // it coasts cleanly through commit-free held/repeated stretches.
    VelocityPlayhead playhead_;
    void             feedPlayheadObservation(); // Strategy B: continuous reference nudge

    // ---- time axes / rulers (group 1 = audio time; group 2 = score time, shared) ----
    TimeAxis  g1Axis_, g2Axis_;
    TimeRuler ruler1_, ruler2_;
    double    secondsPerBeat_ = 0.5;
    void      pushAxes(double scoreT); // apply follow + push the axes to all views/rulers
    void      g1Gesture(int kind, double a, double b); // 0=zoom(anchor,factor),1=pan(dt),2=seek(t)
    void      g2Gesture(int kind, double a, double b);

    // ---- UI ----
    WaveformView   waveform_;
    LaneVisualiser lanes_;
    ScoreView      notes_;
    CueLaneView    cues_;

    juce::Label      title_;
    juce::ComboBox   detectorBox_;
    juce::ComboBox   audioBox_; // source-file picker (scanned recordings + "Browse…")
    std::vector<juce::File>          audioFiles_;  // parallel to audioBox_ item ids 1..N
    std::unique_ptr<juce::FileChooser> fileChooser_; // kept alive across the async browse

    // Progress overlay (shown while a large seek processes, or the DTW alignment runs).
    juce::ProgressBar seekBar_{seekProgress_};
    juce::Label       seekLabel_;
    InputVeil         overlayVeil_;     // input-blocking veil (alignment only)
    juce::TextButton  alignCancelBtn_{"Cancel"};

    // group-1 transport: icon cluster [rewind | skip-back | play/pause | skip-fwd | stop]
    TransportButton  g1RewindBtn_{TransportButton::Kind::Rewind};
    TransportButton  g1SkipBackBtn_{TransportButton::Kind::SkipBack};
    TransportButton  g1PlayBtn_{TransportButton::Kind::PlayPause};
    TransportButton  g1SkipFwdBtn_{TransportButton::Kind::SkipFwd};
    TransportButton  g1StopBtn_{TransportButton::Kind::Stop};
    juce::Label      g1StateLabel_; // STOPPED / PLAYING / PAUSED
    juce::Label      g1TimeLabel_;  // M:SS / M:SS
    juce::TextButton g1FirstBtn_{"|< First note"}, audioBtn_{"Audio settings"};
    juce::TextButton g1FitBtn_{"Fit"};
    juce::ToggleButton g1FollowBtn_{"Follow"};
    juce::Label      speedLabel_;
    juce::Slider     speedSlider_;

    // group-2 transport
    juce::TextButton g2SyncBtn_{"Resync -> audio pos"}, g2FirstBtn_{"|< First note"};
    juce::TextButton g2FitBtn_{"Fit"};
    juce::TextButton g2AlignBtn_{"Re-align"}; // DTW only: re-run the offline alignment
    juce::ToggleButton g2FollowBtn_{"Follow"};
    juce::Label      followReadout_;

    // properties
    juce::Label        propsTitle_, fileProp_, rateProp_, detProp_, idxProp_, confProp_, tempoProp_,
        onsetProp_, driftProp_;
    juce::ToggleButton gridToggle_{"Grid"}, numToggle_{"Numbers"}, nameToggle_{"Note names"};

    // follow tuning
    juce::Label  tuneTitle_;
    juce::Label  anchorLabel_, timingLabel_, pcSemLabel_, pcHoldLabel_;
    juce::Slider anchorSlider_, timingSlider_, pcSemSlider_, pcHoldSlider_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};

} // namespace vplight
