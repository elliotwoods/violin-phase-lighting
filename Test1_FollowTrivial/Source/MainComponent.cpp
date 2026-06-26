#include "MainComponent.h"

#include "FollowTuning.h"

#include "vpcore/AudioFile.h"
#include "vpcore/Manifest.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <algorithm>
#include <cmath>

namespace vplight {
namespace {

juce::File findManifest() {
    const char* candidates[] = {"data/manifest.json", "../data/manifest.json",
                                "../../data/manifest.json", "../../../data/manifest.json",
                                "../../../../data/manifest.json"};
    for (const char* p : candidates) {
        juce::File f = juce::File::getCurrentWorkingDirectory().getChildFile(p);
        if (f.existsAsFile())
            return f;
    }
    return {};
}

std::pair<int, int> lightRange(const vpcore::Score& s) {
    if (s.lightCues().empty())
        return {48, 71};
    int lo = s.lightCues().front().lightId, hi = lo;
    for (const auto& c : s.lightCues()) {
        lo = std::min(lo, c.lightId);
        hi = std::max(hi, c.lightId);
    }
    return {lo, hi};
}

constexpr double kViewSpanSec = 8.5;
constexpr double kSkipSec     = 5.0; // arrow-key / skip-button nudge amount

constexpr int         kBrowseAudioId = 9999; // sentinel id for the "Browse…" combo item
constexpr const char* kAudioWildcard = "*.wav;*.mp3;*.aif;*.aiff;*.flac";

} // namespace

MainComponent::MainComponent() {
    simPlayer_ = std::make_unique<SimPlayer>();

    loadScore();
    followerCfg_ = tunedFollower();
    pitchCfg_    = pitchConfigForScore(*score_);

    // Visual-only sink: no level fader, no OSC, no MIDI — just the lane snapshot.
    sink_.configure(/*violinId*/ 2, /*channel*/ 2, /*level*/ nullptr, /*osc*/ nullptr,
                    /*midi*/ nullptr);

    buildUI();

    deviceManager_.initialiseWithDefaultDevices(0, 2);
    deviceManager_.addAudioCallback(simPlayer_.get());

    // Default audio: the Solo violin recording from the manifest.
    if (!audioName_.isEmpty())
        loadAudio(audioName_);
    else
        rebuildFollow();

    // The window content holds keyboard focus so the transport shortcuts (Space / Home /
    // arrows) reach keyPressed; the icon buttons are non-focusable so they never grab it.
    setWantsKeyboardFocus(true);
    grabKeyboardFocus();
    updateTransportUi();

    setSize(1320, 820);
    startTimerHz(60);
}

void MainComponent::parentHierarchyChanged() {
    // Re-assert keyboard focus once the component is actually on screen (grabbing in the
    // constructor is a no-op before the peer exists).
    if (isShowing())
        grabKeyboardFocus();
}

MainComponent::~MainComponent() {
    stopTimer();
    if (alignThread_.joinable()) { // stop the alignment worker (cancel makes it bail fast)
        alignCancel_.store(true);
        alignThread_.join();
    }
    if (simPlayer_)
        deviceManager_.removeAudioCallback(simPlayer_.get());
}

// ---------------------------------------------------------------------------
// Setup
// ---------------------------------------------------------------------------

void MainComponent::loadScore() {
    juce::File mf = findManifest();
    if (mf.existsAsFile()) {
        try {
            vpcore::Manifest m = vpcore::Manifest::loadFromJson(mf.getFullPathName().toStdString());
            for (const auto& e : m.violins) {
                const bool isSolo = e.role == vpcore::ViolinRole::SoloLive || e.violinId == 2;
                if (!isSolo)
                    continue;
                // Build the Score from the midi_backup transcription when present (the
                // recordings in data/solo recordings are aligned to it), else the
                // manifest's note MIDI. Score::build resolves an absolute noteMidiFile
                // as-is, so we just point it at the backup.
                vpcore::ViolinEntry e2  = e;
                juce::File          back = mf.getParentDirectory()
                                      .getChildFile("midi_backup")
                                      .getChildFile("MIDI Solo Violin track .mid");
                bool fromBackup = back.existsAsFile();
                if (fromBackup)
                    e2.noteMidiFile = back.getFullPathName().toStdString();
                // Keep the raw (120-BPM-parsed) score; loadAudio rescales it to the
                // loaded recording's duration (the MIDI is 140 BPM with no tempo event,
                // and each recording plays at its own tempo). midi_backup also starts
                // with a fake t=0 note - drop it so index 0 is the real first note.
                vpcore::Score built = vpcore::Score::build(e2, m);
                rawScore_           = std::make_unique<vpcore::Score>(
                    fromBackup ? withoutFirstNote(built) : built);
                score_ = std::make_unique<vpcore::Score>(*rawScore_);

                // Default audio: the studio solo recording in data/solo recordings.
                juce::File rec = mf.getParentDirectory()
                                     .getChildFile("solo recordings")
                                     .getChildFile("Solo Violin track .mp3");
                audioName_ = rec.existsAsFile() ? rec.getFullPathName()
                                                : juce::String(m.resolve(e.audioFile));
                break;
            }
        } catch (const std::exception&) {
            score_.reset();
            rawScore_.reset();
        }
    }

    if (!score_) {
        // Synthetic fallback so the app always runs (notes == light cues, aligned).
        const int pattern[] = {69, 72, 71, 74, 67, 76, 70, 73};
        std::vector<vpcore::Note>     notes;
        std::vector<vpcore::LightCue> cues;
        double                        t = 0.3;
        for (int r = 0; r < 12; ++r)
            for (int p : pattern) {
                notes.push_back({t, p, 0.2});
                cues.push_back({t, p, 100, 0.2});
                t += 0.25;
            }
        rawScore_ = std::make_unique<vpcore::Score>(vpcore::Score::fromLists(notes, cues, 0.015));
        score_    = std::make_unique<vpcore::Score>(*rawScore_);
    }

    const auto lr = lightRange(*score_);
    lightLo_      = lr.first;
    lightHi_      = lr.second;
    firstNoteSec_ = score_->notes().empty() ? 0.0 : score_->notes().front().refTimeSec;
}

void MainComponent::buildUI() {
    addAndMakeVisible(title_);
    title_.setText("Test1 — Follow Trivial", juce::dontSendNotification);
    title_.setColour(juce::Label::textColourId, juce::Colours::white);
    title_.setFont(juce::Font(16.0f, juce::Font::bold));

    addAndMakeVisible(detectorBox_);
    detectorBox_.addItem("Follow: DTW align (offline)", 1);
    detectorBox_.addItem("Follow: Cycfi Q (real-time)", 2);
    detectorBox_.addItem("Follow: STFT (real-time)", 3);
    detectorBox_.setSelectedId(2, juce::dontSendNotification); // Q real-time is the reliable path
    detectorBox_.onChange = [this] { setFollowMode(detectorBox_.getSelectedId()); };

    // Audio source picker: the scanned recordings plus a "Browse…" entry.
    addAndMakeVisible(audioBox_);
    audioBox_.setTextWhenNothingSelected("Audio source…");
    audioBox_.onChange = [this] { selectAudio(audioBox_.getSelectedId()); };
    scanAudioFiles();

    // Seek progress overlay - added last so it sits on top; hidden until a large seek.
    seekLabel_.setText("Processing audio to seek position…", juce::dontSendNotification);
    seekLabel_.setJustificationType(juce::Justification::centred);
    seekLabel_.setColour(juce::Label::textColourId, juce::Colours::white);
    addChildComponent(overlayVeil_);
    addChildComponent(seekLabel_);
    addChildComponent(seekBar_);
    alignCancelBtn_.setColour(juce::TextButton::buttonColourId, juce::Colour::fromRGB(70, 40, 40));
    alignCancelBtn_.onClick = [this] { cancelAlignment(); };
    addChildComponent(alignCancelBtn_);

    // Initial axis spans + follow (per group).
    g1Axis_.viewSpanSec = g2Axis_.viewSpanSec = kViewSpanSec;
    g1Axis_.follow = g2Axis_.follow = true;

    // Group-1 timeline: ruler + waveform (audio/performance time).
    addAndMakeVisible(ruler1_);
    ruler1_.onZoom = [this](double a, double f) { g1Gesture(0, a, f); };
    ruler1_.onPan  = [this](double dt) { g1Gesture(1, dt, 0); };
    ruler1_.onSeek = [this](double t) { g1Gesture(2, t, 0); };
    addAndMakeVisible(waveform_);
    waveform_.onZoom = [this](double a, double f) { g1Gesture(0, a, f); };
    waveform_.onPan  = [this](double dt) { g1Gesture(1, dt, 0); };
    waveform_.onSeek = [this](double t) { g1Gesture(2, t, 0); };

    addAndMakeVisible(lanes_);
    lanes_.setLayout(lightLo_, lightHi_ - lightLo_ + 1);

    // Group-2 timeline: ONE shared ruler + notes + cues (score time).
    addAndMakeVisible(ruler2_);
    ruler2_.onZoom = [this](double a, double f) { g2Gesture(0, a, f); };
    ruler2_.onPan  = [this](double dt) { g2Gesture(1, dt, 0); };
    ruler2_.onSeek = [this](double t) { g2Gesture(2, t, 0); };

    addAndMakeVisible(notes_);
    {
        ScoreView::Track tk;
        tk.label = "Solo violin (Violin 2)";
        tk.live  = true;
        tk.notes = &score_->notes();
        notes_.setTracks({tk});
        notes_.setView(g2Axis_.viewStartSec, g2Axis_.viewSpanSec); // engage external-axis mode
    }
    notes_.onSeek        = [this](double t) { g2Gesture(2, t, 0); };
    notes_.onZoomGesture = [this](double a, double f) { g2Gesture(0, a, f); };
    notes_.onPanGesture  = [this](double dt) { g2Gesture(1, dt, 0); };
    notes_.onFitGesture  = [this] {
        g2Axis_.fitAll();
        g2FollowBtn_.setToggleState(false, juce::dontSendNotification);
    };

    addAndMakeVisible(cues_);
    cues_.setCues(&score_->lightCues());
    cues_.setLayout(lightLo_, lightHi_);
    cues_.onZoom = [this](double a, double f) { g2Gesture(0, a, f); };
    cues_.onPan  = [this](double dt) { g2Gesture(1, dt, 0); };
    cues_.onSeek = [this](double t) { g2Gesture(2, t, 0); };

    // Group-1 transport.
    auto addBtn = [this](juce::TextButton& b, std::function<void()> fn) {
        b.setColour(juce::TextButton::buttonColourId, juce::Colour::fromRGB(40, 40, 48));
        b.onClick = std::move(fn);
        addAndMakeVisible(b);
    };
    auto addIcon = [this](TransportButton& b, std::function<void()> fn) {
        b.onClick = std::move(fn);
        addAndMakeVisible(b);
    };
    addIcon(g1RewindBtn_, [this] { seekAudio(0.0); });
    addIcon(g1SkipBackBtn_, [this] { g1SkipBy(-kSkipSec); });
    addIcon(g1PlayBtn_, [this] { g1TogglePlay(); });
    addIcon(g1SkipFwdBtn_, [this] { g1SkipBy(+kSkipSec); });
    addIcon(g1StopBtn_, [this] { g1Stop(); });
    addBtn(g1FirstBtn_, [this] { g1SkipFirst(); });
    addBtn(audioBtn_, [this] { openAudioSettings(); });

    addAndMakeVisible(g1StateLabel_);
    g1StateLabel_.setFont(juce::Font(12.0f, juce::Font::bold));
    g1StateLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(g1TimeLabel_);
    g1TimeLabel_.setColour(juce::Label::textColourId, juce::Colours::white);
    g1TimeLabel_.setFont(juce::Font(14.0f, juce::Font::bold));
    g1TimeLabel_.setJustificationType(juce::Justification::centredRight);
    g1TimeLabel_.setText("0:00 / 0:00", juce::dontSendNotification);

    auto addFollow = [this](juce::ToggleButton& t) {
        t.setColour(juce::ToggleButton::textColourId, juce::Colours::lightgrey);
        t.setToggleState(true, juce::dontSendNotification);
        addAndMakeVisible(t);
    };
    addBtn(g1FitBtn_, [this] {
        g1Axis_.fitAll();
        g1FollowBtn_.setToggleState(false, juce::dontSendNotification);
    });
    addFollow(g1FollowBtn_);
    g1FollowBtn_.onClick = [this] { g1Axis_.follow = g1FollowBtn_.getToggleState(); };

    addAndMakeVisible(speedLabel_);
    speedLabel_.setText("Speed", juce::dontSendNotification);
    speedLabel_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    addAndMakeVisible(speedSlider_);
    speedSlider_.setRange(0.25, 2.0, 0.01);
    speedSlider_.setValue(1.0, juce::dontSendNotification);
    speedSlider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 50, 20);
    speedSlider_.onValueChange = [this] { simPlayer_->setSpeed(speedSlider_.getValue()); };

    // Group-2 transport.
    addBtn(g2SyncBtn_, [this] { g2ResyncToAudio(); });
    addBtn(g2FirstBtn_, [this] { g2ResyncFirst(); });
    addBtn(g2FitBtn_, [this] {
        g2Axis_.fitAll();
        g2FollowBtn_.setToggleState(false, juce::dontSendNotification);
    });
    addBtn(g2AlignBtn_, [this] { startAlignment(); }); // DTW: re-run offline alignment
    g2AlignBtn_.setVisible(followMode_ == FollowMode::Dtw);
    addFollow(g2FollowBtn_);
    g2FollowBtn_.onClick = [this] { g2Axis_.follow = g2FollowBtn_.getToggleState(); };
    addAndMakeVisible(followReadout_);
    followReadout_.setColour(juce::Label::textColourId, juce::Colours::orange);
    followReadout_.setFont(juce::Font(13.0f));

    // Properties panel.
    auto addProp = [this](juce::Label& l) {
        l.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
        l.setFont(juce::Font(13.0f));
        addAndMakeVisible(l);
    };
    addAndMakeVisible(propsTitle_);
    propsTitle_.setText("Properties", juce::dontSendNotification);
    propsTitle_.setColour(juce::Label::textColourId, juce::Colours::white);
    propsTitle_.setFont(juce::Font(15.0f, juce::Font::bold));
    addProp(fileProp_);
    addProp(rateProp_);
    addProp(detProp_);
    addProp(idxProp_);
    addProp(confProp_);
    addProp(tempoProp_);
    addProp(onsetProp_);
    addProp(driftProp_);

    auto addToggle = [this](juce::ToggleButton& t, std::function<void()> fn) {
        t.setColour(juce::ToggleButton::textColourId, juce::Colours::lightgrey);
        t.onClick = std::move(fn);
        addAndMakeVisible(t);
    };
    addToggle(gridToggle_, [this] { lanes_.setShowGrid(gridToggle_.getToggleState()); });
    addToggle(numToggle_, [this] { lanes_.setShowNumbers(numToggle_.getToggleState()); });
    addToggle(nameToggle_, [this] { lanes_.setShowNoteNames(nameToggle_.getToggleState()); });

    // Follow tuning sliders (rebuild the follow chain on change).
    addAndMakeVisible(tuneTitle_);
    tuneTitle_.setText("Follow tuning", juce::dontSendNotification);
    tuneTitle_.setColour(juce::Label::textColourId, juce::Colours::white);
    tuneTitle_.setFont(juce::Font(15.0f, juce::Font::bold));

    auto addTune = [this](juce::Label& lbl, const juce::String& name, juce::Slider& s, double lo,
                          double hi, double step, double val, std::function<void()> apply) {
        lbl.setText(name, juce::dontSendNotification);
        lbl.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
        lbl.setFont(juce::Font(12.0f));
        addAndMakeVisible(lbl);
        s.setRange(lo, hi, step);
        s.setValue(val, juce::dontSendNotification);
        s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 48, 18);
        s.onValueChange = [this, apply] {
            apply();
            rebuildFollow();
        };
        addAndMakeVisible(s);
    };
    addTune(anchorLabel_, "Anchor wt", anchorSlider_, 0.0, 8.0, 0.5, followerCfg_.anchorWeight,
            [this] { followerCfg_.anchorWeight = anchorSlider_.getValue(); });
    addTune(timingLabel_, "Timing wt", timingSlider_, 0.0, 6.0, 0.5, followerCfg_.timingWeight,
            [this] { followerCfg_.timingWeight = timingSlider_.getValue(); });
    addTune(pcSemLabel_, "Pitch-chg st", pcSemSlider_, 0.5, 3.0, 0.1,
            pitchCfg_.pitchChangeSemitones,
            [this] { pitchCfg_.pitchChangeSemitones = pcSemSlider_.getValue(); });
    addTune(pcHoldLabel_, "Hold frames", pcHoldSlider_, 1.0, 8.0, 1.0,
            (double)pitchCfg_.pitchHoldFrames,
            [this] { pitchCfg_.pitchHoldFrames = (int)pcHoldSlider_.getValue(); });
}

void MainComponent::loadAudio(const juce::String& path) {
    if (aligning_.load())
        return; // ignore a load request while an alignment is in progress
    try {
        vpcore::AudioBuffer buf = vpcore::loadAudioMono(path.toStdString());
        audioBuffer_ = std::move(buf.samples);
        audioRate_   = buf.sampleRate;
        audioName_   = path;
    } catch (const std::exception&) {
        audioBuffer_.clear();
        audioRate_ = 0.0;
        syncAudioSelection(); // load failed: keep the dropdown on the still-current file
        return;
    }

    simPlayer_->setBuffer(audioBuffer_, audioRate_); // copy; master stays in audioBuffer_
    waveform_.setBuffer(audioBuffer_, audioRate_);
    dtwReady_ = false;         // a new recording invalidates any prior warp
    waveform_.setMarkers({});  // and its warped grid
    applyScoreScaleForAudio(); // put the score on this recording's timeline
    rebuildFollow();           // (re)aligns on the worker thread if in DTW mode
    updateReadouts();
    syncAudioSelection(); // reflect the loaded file in the source dropdown
}

// ---------------------------------------------------------------------------
// Audio source selection
// ---------------------------------------------------------------------------

void MainComponent::scanAudioFiles() {
    audioFiles_.clear();

    // Look in the known recording folders, relative to the resolved manifest: the
    // data/ "solo recordings" dir and the project-root "Source audio" dir.
    std::vector<juce::File> dirs;
    if (juce::File mf = findManifest(); mf.existsAsFile()) {
        const juce::File dataDir = mf.getParentDirectory();
        dirs.push_back(dataDir.getChildFile("solo recordings"));
        dirs.push_back(dataDir.getParentDirectory().getChildFile("Source audio"));
    }

    for (const juce::File& dir : dirs) {
        if (!dir.isDirectory())
            continue;
        for (const juce::File& f :
             dir.findChildFiles(juce::File::findFiles, false, kAudioWildcard))
            if (std::find(audioFiles_.begin(), audioFiles_.end(), f) == audioFiles_.end())
                audioFiles_.push_back(f);
    }

    populateAudioBox();
}

void MainComponent::populateAudioBox() {
    audioBox_.clear(juce::dontSendNotification);
    for (size_t i = 0; i < audioFiles_.size(); ++i) {
        const juce::File& f = audioFiles_[i];
        // Prefix with the folder name to disambiguate identically-named recordings.
        audioBox_.addItem(f.getParentDirectory().getFileName() + " / " + f.getFileName(),
                          static_cast<int>(i) + 1);
    }
    audioBox_.addSeparator();
    audioBox_.addItem("Browse for file…", kBrowseAudioId);
}

void MainComponent::selectAudio(int comboId) {
    if (comboId == kBrowseAudioId) {
        browseForAudio();
        return;
    }
    if (comboId >= 1 && comboId <= static_cast<int>(audioFiles_.size()))
        loadAudio(audioFiles_[static_cast<size_t>(comboId) - 1].getFullPathName());
}

void MainComponent::browseForAudio() {
    const juce::File initial = audioName_.isNotEmpty()
                                   ? juce::File(audioName_).getParentDirectory()
                                   : juce::File::getCurrentWorkingDirectory();
    fileChooser_ = std::make_unique<juce::FileChooser>("Select an audio file", initial,
                                                       kAudioWildcard);
    const auto flags =
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
    fileChooser_->launchAsync(flags, [this](const juce::FileChooser& fc) {
        const juce::File f = fc.getResult();
        if (f.existsAsFile())
            loadAudio(f.getFullPathName());
        else
            syncAudioSelection(); // cancelled: restore the dropdown to the current file
    });
}

void MainComponent::syncAudioSelection() {
    const juce::File cur(audioName_);
    for (size_t i = 0; i < audioFiles_.size(); ++i)
        if (audioFiles_[i] == cur) {
            audioBox_.setSelectedId(static_cast<int>(i) + 1, juce::dontSendNotification);
            return;
        }
    // A browsed/dropped file outside the scanned folders: add it to the list and select it.
    if (cur.existsAsFile()) {
        audioFiles_.push_back(cur);
        populateAudioBox();
        audioBox_.setSelectedId(static_cast<int>(audioFiles_.size()), juce::dontSendNotification);
    }
}

void MainComponent::applyScoreScaleForAudio() {
    if (!rawScore_)
        return;
    const double rawDur = scoreDurationSec(*rawScore_);
    const double aDur   = simPlayer_ ? simPlayer_->durationSec() : 0.0;
    const double factor = (rawDur > 0.0 && aDur > 0.0) ? aDur / rawDur : 1.0;
    score_ = std::make_unique<vpcore::Score>(scaledScore(*rawScore_, factor));
    refreshScoreData();

    // Time axes: group 1 spans the audio, group 2 the (scaled) score. The MIDI parses at
    // 120 BPM but is 140 BPM, so a beat on the displayed timeline = 0.5 s * factor.
    g1Axis_.totalDurSec = aDur;
    g2Axis_.totalDurSec = scoreDurationSec(*score_);
    secondsPerBeat_     = 0.5 * factor;
    ruler1_.setMusic(secondsPerBeat_, 4);
    ruler2_.setMusic(secondsPerBeat_, 4);
}

void MainComponent::refreshScoreData() {
    const auto lr = lightRange(*score_);
    lightLo_      = lr.first;
    lightHi_      = lr.second;
    firstNoteSec_ = score_->notes().empty() ? 0.0 : score_->notes().front().refTimeSec;

    lanes_.setLayout(lightLo_, lightHi_ - lightLo_ + 1);
    ScoreView::Track tk;
    tk.label = "Solo violin (Violin 2)";
    tk.live  = true;
    tk.notes = &score_->notes();
    notes_.setTracks({tk});
    cues_.setCues(&score_->lightCues());
    cues_.setLayout(lightLo_, lightHi_);
}

// ---------------------------------------------------------------------------
// Follow / routing
// ---------------------------------------------------------------------------

void MainComponent::rebuildFollow() {
    if (!score_ || audioBuffer_.empty() || audioRate_ <= 0.0)
        return;
    if (followMode_ == FollowMode::Dtw) {
        // Offline alignment runs on a worker thread (startAlignment) with a progress bar.
        // Reuse an existing valid warp (e.g. just toggling modes back to DTW); (re)align
        // only when we don't have one and aren't already aligning.
        if (!dtwReady_ && !aligning_.load())
            startAlignment();
        else
            dtw_.seekTo(simPlayer_ ? simPlayer_->positionSec() : 0.0);
    } else {
        audioSim_.prepare(*score_, audioBuffer_, audioRate_, followerCfg_,
                          followMode_ == FollowMode::Stft ? DetectorKind::Stft : DetectorKind::Q,
                          pitchCfg_);
    }
    rebuildRouter();
    // Seed the playhead near the current position (scaled score time ~ recording time),
    // anchored to the perf clock so it predicts forward immediately (see seekTo).
    {
        const double pos = simPlayer_ ? simPlayer_->positionSec() : 0.0;
        playhead_.seekTo(pos, pos);
    }
    onsetShown_ = 0;
}

int MainComponent::followIndex() const {
    return followMode_ == FollowMode::Dtw ? dtw_.currentIndex() : audioSim_.followerState().index;
}

// ---------------------------------------------------------------------------
// DTW offline alignment (background worker + progress overlay)
// ---------------------------------------------------------------------------

void MainComponent::startAlignment() {
    if (!score_ || audioBuffer_.empty() || audioRate_ <= 0.0)
        return;
    if (alignThread_.joinable()) { // finish/cancel any previous run first
        alignCancel_.store(true);
        alignThread_.join();
    }
    dtwReady_ = false;
    waveform_.setMarkers({}); // drop the old warped grid

    aligning_.store(true);
    alignDone_.store(false);
    alignCancel_.store(false);
    alignOk_.store(false);
    alignProgress_.store(0.0f);
    seekProgress_ = 0.0;

    seekLabel_.setText("Aligning recording to score (offline)…", juce::dontSendNotification);
    overlayVeil_.setVisible(true);
    seekLabel_.setVisible(true);
    seekBar_.setVisible(true);
    alignCancelBtn_.setVisible(true);
    overlayVeil_.toFront(false);
    seekLabel_.toFront(false);
    seekBar_.toFront(false);
    alignCancelBtn_.toFront(false);
    resized();

    const auto kind = alignKind_;
    alignThread_    = std::thread([this, kind] {
        const bool ok = dtw_.prepare(*score_, audioBuffer_, audioRate_, pitchCfg_, kind,
                                     [this](double f) {
                                         alignProgress_.store(static_cast<float>(f));
                                         return !alignCancel_.load();
                                     });
        alignOk_.store(ok);
        alignDone_.store(true, std::memory_order_release);
    });
}

void MainComponent::cancelAlignment() { alignCancel_.store(true); }

void MainComponent::stepAlign() {
    seekProgress_ = alignProgress_.load();
    if (!alignDone_.load(std::memory_order_acquire))
        return; // still working

    if (alignThread_.joinable())
        alignThread_.join();
    aligning_.store(false);
    dtwReady_ = alignOk_.load() && !alignCancel_.load();

    overlayVeil_.setVisible(false);
    seekLabel_.setVisible(false);
    seekBar_.setVisible(false);
    alignCancelBtn_.setVisible(false);

    if (dtwReady_) {
        dtw_.seekTo(perfTimeSec_);
        reconstructDtwLights(perfTimeSec_);
        updateDtwMarkers();
    }
    updateReadouts();
    repaint();
}

// Render the lit state at performance time `sec` for the DTW path: fire every note's
// cues at its warped performance time, then tick once at `sec` (released cues read 0).
void MainComponent::reconstructDtwLights(double sec) {
    rebuildRouter(); // fresh ADSR / blackout
    if (!dtwReady_)
        return;
    const auto& notes  = score_->notes();
    const int   target = dtw_.indexAt(sec);
    for (int i = 0; i <= target && i < static_cast<int>(notes.size()); ++i) {
        const double perfT = dtw_.perfTimeAt(notes[static_cast<std::size_t>(i)].refTimeSec);
        perfClock_.set(perfT);
        router_->onNoteEvent(vpcore::NoteEvent{i, perfT, 1.0f});
    }
    perfClock_.set(sec);
    router_->tick();
}

// Lay the warped score-note grid onto the waveform (perf-time ticks) when DTW is aligned.
void MainComponent::updateDtwMarkers() {
    if (followMode_ == FollowMode::Dtw && dtwReady_) {
        std::vector<double> m;
        m.reserve(score_->notes().size());
        for (const auto& n : score_->notes())
            m.push_back(dtw_.perfTimeAt(n.refTimeSec));
        waveform_.setMarkers(m);
    } else {
        waveform_.setMarkers({});
    }
}

// Strategy B: a continuous reference observation for the playhead, between onset commits.
// The detected pitch tells us which score note is sounding; matched to the nearest
// same-pitch-class note around the predicted position, that note's EXACT reference time
// (the reference MIDI matches the waveform) is a trustworthy position anchor. A deadband
// keeps it inert within a note and the tracker's monotone output prevents visible
// backward motion, so this only ever arrests drift through commit-free stretches.
void MainComponent::feedPlayheadObservation() {
    const auto vp = audioSim_.latestVoiced();
    if (vp.midi < 0 || vp.conf < 0.6f || score_->notes().empty())
        return;
    const auto&  notes    = score_->notes();
    const double p        = playhead_.position();
    const double window   = 1.5; // ref-time search half-window (s)
    int          best     = -1;
    double       bestDist = window;
    for (int i = 0; i < static_cast<int>(notes.size()); ++i) {
        const double d = std::abs(notes[static_cast<std::size_t>(i)].refTimeSec - p);
        if (d > bestDist)
            continue;
        const int pc =
            ((std::abs(notes[static_cast<std::size_t>(i)].pitchMidi - vp.midi) % 12) + 12) % 12;
        if (pc <= 1 || pc >= 11) { // same pitch class (octave-invariant)
            best     = i;
            bestDist = d;
        }
    }
    if (best < 0)
        return;
    const double obsRef = notes[static_cast<std::size_t>(best)].refTimeSec;
    if (std::abs(obsRef - p) < 0.08) // deadband: ignore sub-note jitter
        return;
    playhead_.onObservation(perfTimeSec_, obsRef, juce::jlimit(0.0f, 1.0f, vp.conf));
}

void MainComponent::g1Gesture(int kind, double a, double b) {
    if (kind == 0)
        g1Axis_.zoomBy(b, a);
    else if (kind == 1)
        g1Axis_.panSeconds(a);
    else {
        seekAudio(a);
        return;
    }
    g1FollowBtn_.setToggleState(false, juce::dontSendNotification);
}

void MainComponent::g2Gesture(int kind, double a, double b) {
    if (kind == 0)
        g2Axis_.zoomBy(b, a);
    else if (kind == 1)
        g2Axis_.panSeconds(a);
    else {
        seekAudio(a);
        return;
    }
    g2FollowBtn_.setToggleState(false, juce::dontSendNotification);
}

void MainComponent::pushAxes(double scoreT) {
    g1Axis_.follow = g1FollowBtn_.getToggleState();
    g2Axis_.follow = g2FollowBtn_.getToggleState();
    g1Axis_.applyFollow(perfTimeSec_);
    g2Axis_.applyFollow(scoreT);

    waveform_.setView(g1Axis_.viewStartSec, g1Axis_.viewSpanSec);
    waveform_.setPlayhead(perfTimeSec_);
    ruler1_.setAxis(g1Axis_, perfTimeSec_);

    notes_.setView(g2Axis_.viewStartSec, g2Axis_.viewSpanSec);
    cues_.setView(g2Axis_.viewStartSec, g2Axis_.viewSpanSec);
    cues_.setPlayhead(scoreT);
    ruler2_.setAxis(g2Axis_, scoreT);
}

void MainComponent::rebuildRouter() {
    perfClock_.set(simPlayer_ ? simPlayer_->positionSec() : 0.0);
    adsr_ = vpcore::AdsrEngine{}; // reset envelopes (router holds a reference to this member)
    sink_.blackout();
    router_ = std::make_unique<vpcore::CueRouter>(*score_, adsr_, sink_, perfClock_);
}

int MainComponent::nearestNoteIndex(double tSec) const {
    if (!score_ || score_->notes().empty())
        return -1;
    int    best     = 0;
    double bestDist = std::abs(score_->notes()[0].refTimeSec - tSec);
    for (int i = 1; i < static_cast<int>(score_->notes().size()); ++i) {
        const double d = std::abs(score_->notes()[static_cast<std::size_t>(i)].refTimeSec - tSec);
        if (d < bestDist) {
            bestDist = d;
            best     = i;
        }
    }
    return best;
}

// ---------------------------------------------------------------------------
// Transport
// ---------------------------------------------------------------------------

void MainComponent::g1Play() {
    if (simPlayer_->atEnd())
        seekAudio(0.0);
    simPlayer_->play();
}

void MainComponent::g1Pause() { simPlayer_->pause(); }

void MainComponent::g1Stop() {
    simPlayer_->stop(); // resets position to 0
    rebuildFollow();
    updateReadouts();
    updateTransportUi();
    repaint();
}

void MainComponent::g1TogglePlay() {
    if (simPlayer_->isPlaying())
        g1Pause();
    else
        g1Play();
    updateTransportUi();
}

void MainComponent::g1SkipBy(double dt) { seekAudio(simPlayer_->positionSec() + dt); }

void MainComponent::g1SkipFirst() { seekAudio(firstNoteSec_); }

void MainComponent::updateTransportUi() {
    const bool   playing = simPlayer_->isPlaying();
    const double pos     = simPlayer_->positionSec();
    g1PlayBtn_.setPlaying(playing);

    if (playing) {
        g1StateLabel_.setText("PLAYING", juce::dontSendNotification);
        g1StateLabel_.setColour(juce::Label::textColourId, juce::Colours::limegreen);
    } else if (pos <= 1.0e-4) {
        g1StateLabel_.setText("STOPPED", juce::dontSendNotification);
        g1StateLabel_.setColour(juce::Label::textColourId, juce::Colours::grey);
    } else {
        g1StateLabel_.setText("PAUSED", juce::dontSendNotification);
        g1StateLabel_.setColour(juce::Label::textColourId, juce::Colours::orange);
    }

    auto fmt = [](double s) {
        const int total = static_cast<int>(std::floor(juce::jmax(0.0, s) + 1.0e-4));
        return juce::String(total / 60) + ":" + juce::String(total % 60).paddedLeft('0', 2);
    };
    g1TimeLabel_.setText(fmt(pos) + " / " + fmt(simPlayer_->durationSec()),
                         juce::dontSendNotification);
}

bool MainComponent::keyPressed(const juce::KeyPress& key) {
    // Don't hijack keys while the user is typing into a slider's text box.
    if (dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()))
        return false;
    const int kc = key.getKeyCode();
    if (kc == juce::KeyPress::spaceKey) { g1TogglePlay(); return true; }
    if (kc == juce::KeyPress::homeKey)  { seekAudio(0.0); return true; }
    if (kc == juce::KeyPress::leftKey)  { g1SkipBy(-kSkipSec); return true; }
    if (kc == juce::KeyPress::rightKey) { g1SkipBy(+kSkipSec); return true; }
    return false;
}

void MainComponent::seekAudio(double sec) {
    if (audioBuffer_.empty() || audioRate_ <= 0.0 || seeking_)
        return; // ignore re-entrant seeks while one is already processing
    sec = juce::jlimit(0.0, simPlayer_->durationSec(), sec);
    simPlayer_->setPosition(sec);
    perfTimeSec_ = sec;

    if (followMode_ == FollowMode::Dtw) {
        // The warp covers the whole file: scrubbing is instant (no re-processing). Move the
        // cursor and reconstruct the lit state at the target from the warped note grid.
        if (aligning_.load())
            return; // a seek during alignment is meaningless; ignore
        dtw_.seekTo(sec);
        reconstructDtwLights(sec);
        updateReadouts();
        repaint();
        return;
    }

    // Process the audio up to `sec` so the follower is in the state it WOULD be in had we
    // played through. A forward skip continues feeding from the current position; a
    // backward skip resets and reprocesses from 0 (you can't un-process).
    const bool reset = sec < audioSim_.processedSec() - 0.01;
    if (reset) {
        audioSim_.prepare(*score_, audioBuffer_, audioRate_, followerCfg_,
                          followMode_ == FollowMode::Stft ? DetectorKind::Stft : DetectorKind::Q,
                          pitchCfg_);
        rebuildRouter(); // fresh ADSR for the from-scratch replay
    }
    const double start    = audioSim_.processedSec();
    const double workSpan = sec - start; // seconds of audio still to feed

    if (workSpan <= 30.0) {
        // Small work: process inline (imperceptible).
        setMouseCursor(juce::MouseCursor::WaitCursor);
        seekFeed(sec);
        seekFinalize(sec);
        setMouseCursor(juce::MouseCursor::NormalCursor);
        updateReadouts();
        repaint();
    } else {
        // Large work: feed a few seconds per timer tick (stepSeek) so the progress bar
        // animates instead of freezing the UI.
        seeking_       = true;
        seekTargetSec_ = sec;
        seekStartSec_  = start;
        seekProgress_  = 0.0;
        seekLabel_.setText("Processing audio to seek position…", juce::dontSendNotification);
        seekLabel_.setVisible(true);
        seekBar_.setVisible(true);
        seekLabel_.toFront(false); // ensure the overlay sits above the timeline views
        seekBar_.toFront(false);
        resized();
        repaint();
    }
}

// Feed audio up to `upToSec`, replaying each committed cue with its true time so the lit
// state is reconstructed faithfully (the final tick in seekFinalize renders the snapshot).
void MainComponent::seekFeed(double upToSec) {
    for (const auto& ev : audioSim_.advance(upToSec)) {
        perfClock_.set(ev.tSec);
        router_->onNoteEvent(ev);
    }
}

void MainComponent::seekFinalize(double sec) {
    perfClock_.set(sec);
    router_->tick(); // render the lit state at `sec` (released cues read 0)
    onsetShown_ = static_cast<int>(audioSim_.detectedOnsetTimes().size());
    const int sidx = audioSim_.followerState().index;
    // Anchor the playhead at the sought position AND the seek's perf time, so it resumes
    // moving on the next frame instead of freezing until the next follower commit.
    playhead_.seekTo(sidx >= 0 && sidx < static_cast<int>(score_->notes().size())
                         ? score_->notes()[static_cast<std::size_t>(sidx)].refTimeSec
                         : sec,
                     sec);
}

void MainComponent::stepSeek() {
    const double total = std::max(1e-6, seekTargetSec_ - seekStartSec_);
    const double chunk = std::max(2.0, total / 150.0); // ~150 progress updates
    const double next  = std::min(audioSim_.processedSec() + chunk, seekTargetSec_);
    seekFeed(next);
    seekProgress_ = juce::jlimit(0.0, 1.0, (next - seekStartSec_) / total);
    if (next >= seekTargetSec_ - 1e-6) {
        seekFinalize(seekTargetSec_);
        seeking_ = false;
        seekBar_.setVisible(false);
        seekLabel_.setVisible(false);
        updateReadouts();
    }
}

void MainComponent::g2ResyncToAudio() {
    if (followMode_ == FollowMode::Dtw)
        return; // DTW is already locked to audio time by the warp
    const int idx = nearestNoteIndex(simPlayer_->positionSec());
    if (idx >= 0)
        audioSim_.forceResync(idx);
}

void MainComponent::g2ResyncFirst() {
    if (followMode_ != FollowMode::Dtw)
        audioSim_.forceResync(0);
}

void MainComponent::setFollowMode(int comboId) {
    const FollowMode next = comboId == 3   ? FollowMode::Stft
                            : comboId == 2 ? FollowMode::Q
                                           : FollowMode::Dtw;
    // Leaving DTW while it's aligning: cancel the worker (stepAlign tears down the overlay).
    if (next != FollowMode::Dtw && aligning_.load())
        cancelAlignment();
    followMode_ = next;
    g2AlignBtn_.setVisible(followMode_ == FollowMode::Dtw);
    rebuildFollow();
    if (followMode_ == FollowMode::Dtw)
        dtw_.seekTo(simPlayer_ ? simPlayer_->positionSec() : 0.0);
    updateDtwMarkers(); // show warp grid in DTW (if ready), clear it otherwise
    updateReadouts();
    repaint();
}

void MainComponent::openAudioSettings() {
    auto selector = std::make_unique<juce::AudioDeviceSelectorComponent>(
        deviceManager_, 0, 0, 1, 2, false, false, true, false);
    selector->setSize(500, 320);

    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(selector.release());
    opts.dialogTitle                  = "Audio output settings";
    opts.dialogBackgroundColour       = juce::Colour::fromRGB(24, 24, 30);
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar            = true;
    opts.resizable                    = false;
    opts.launchAsync();
}

// ---------------------------------------------------------------------------
// Timer / readouts
// ---------------------------------------------------------------------------

void MainComponent::timerCallback() {
    if (!score_)
        return;

    // While the offline DTW alignment runs on its worker thread, poll its progress and
    // skip the normal follow update until it finishes.
    if (aligning_.load()) {
        stepAlign();
        return;
    }

    // While a large seek is processing, spend the tick on a chunk of it (the progress bar
    // animates) and skip the normal follow update until it completes.
    if (seeking_) {
        stepSeek();
        return;
    }

    perfTimeSec_ = simPlayer_->positionSec();

    if (router_) {
        if (followMode_ == FollowMode::Dtw) {
            for (const auto& ev : dtw_.advance(perfTimeSec_))
                router_->onNoteEvent(ev);
        } else {
            const auto& notes = score_->notes();
            for (const auto& ev : audioSim_.advance(perfTimeSec_)) {
                router_->onNoteEvent(ev);
                if (ev.index >= 0 && ev.index < static_cast<int>(notes.size()))
                    playhead_.onCommit(ev.tSec, notes[static_cast<std::size_t>(ev.index)].refTimeSec);
            }
            feedPlayheadObservation(); // Strategy B: continuous correction between commits
        }
        perfClock_.set(perfTimeSec_);
        router_->tick();
    }

    const int   idx   = followIndex();
    const auto& notes = score_->notes();
    // Continuous score-time playhead: the DTW warp is already continuous; for the
    // real-time follower, smooth the discrete commits (PlayheadSmoother).
    const double scoreT =
        followMode_ == FollowMode::Dtw
            ? (dtwReady_ ? dtw_.refTimeAt(perfTimeSec_) : perfTimeSec_)
            : playhead_.update(perfTimeSec_);

    // Notes timeline.
    ScoreView::State s;
    s.scoreTimeSec   = scoreT;
    s.followerIndex  = idx;
    s.perfTimeSec    = perfTimeSec_;
    s.tempoRatio     = followMode_ == FollowMode::Dtw ? 1.0 : audioSim_.followerState().tempoRatio;
    s.simMode        = false;
    s.infoLine       = followMode_ == FollowMode::Dtw ? "DTW align — recording warped to score"
                                                      : "Real-time follower";
    notes_.setState(s);

    // Apply follow + push the shared time windows to every timeline view + ruler
    // (waveform/ruler1 = perf time; notes/cues/ruler2 = score time).
    pushAxes(scoreT);

    // Lane visualiser.
    lanes_.setValues(sink_.snapshot());
    int cursorLane = -1;
    if (idx >= 0 && idx < static_cast<int>(notes.size())) {
        const auto& cl = score_->cuesForNote(idx);
        if (!cl.empty())
            cursorLane = score_->lightCues()[static_cast<std::size_t>(cl.front())].lightId - lightLo_;
    }
    lanes_.setCursorLane(cursorLane);
    lanes_.repaint();

    updateReadouts();
    updateTransportUi(); // keep the play/pause glyph + state + time live (catches auto-stop)
}

void MainComponent::updateReadouts() {
    const bool                  dtw = followMode_ == FollowMode::Dtw;
    const vpcore::FollowerState st  = audioSim_.followerState();
    const int                   idx = followIndex();

    fileProp_.setText("File: " + juce::File(audioName_).getFileName(), juce::dontSendNotification);
    rateProp_.setText("Rate: " + juce::String(audioRate_, 0) + " Hz   Dur: " +
                          juce::String(simPlayer_->durationSec(), 2) + " s",
                      juce::dontSendNotification);
    const juce::String dtwState =
        aligning_.load()
            ? ("DTW aligning " +
               juce::String((int)std::lround(alignProgress_.load() * 100.0f)) + "%")
            : (dtwReady_ ? "DTW aligned" : "DTW not aligned");
    detProp_.setText(juce::String("Mode: ") +
                         (dtw ? dtwState
                              : (followMode_ == FollowMode::Stft ? "STFT (real-time)"
                                                                 : "Cycfi Q (real-time)")),
                     juce::dontSendNotification);
    idxProp_.setText("Follow idx: " + juce::String(idx) + " / " +
                         juce::String((int)score_->notes().size()),
                     juce::dontSendNotification);
    confProp_.setText(dtw ? "Confidence: n/a (warp)"
                          : "Confidence: " + juce::String(st.confidence, 2),
                      juce::dontSendNotification);
    tempoProp_.setText(dtw ? juce::String("Ref t: ") +
                                 juce::String(dtwReady_ ? dtw_.refTimeAt(perfTimeSec_) : 0.0, 2) + " s"
                           : "Tempo ratio: " + juce::String(st.tempoRatio, 3),
                       juce::dontSendNotification);
    const juce::String backend =
        alignKind_ == DtwFollower::AlignKind::Symbolic ? "symbolic" : "chroma";
    onsetProp_.setText(
        dtw ? (juce::String("Align (") + backend + "): " +
               (dtwReady_ ? juce::String(dtw_.anchorCount()) + " anchors"
                          : (aligning_.load() ? juce::String("in progress…") : juce::String("none"))))
            : "Detected onsets: " + juce::String((int)audioSim_.detectedOnsetTimes().size()),
        juce::dontSendNotification);

    // DTW is monotone (no skips by construction); for the real-time modes show drift.
    if (dtw) {
        driftProp_.setText("Progress: monotonic (no skips)", juce::dontSendNotification);
        driftProp_.setColour(juce::Label::textColourId, juce::Colours::limegreen);
    } else {
        const int nearest = nearestNoteIndex(perfTimeSec_);
        const int drift   = (idx >= 0 && nearest >= 0) ? idx - nearest : 0;
        driftProp_.setText("Drift vs audio pos: " + juce::String(drift) +
                               (drift == 0 ? "  (locked)" : ""),
                           juce::dontSendNotification);
        driftProp_.setColour(juce::Label::textColourId,
                             drift == 0 ? juce::Colours::limegreen : juce::Colours::yellow);
    }

    followReadout_.setText("idx " + juce::String(idx) + (dtw ? "   [DTW]" : "   [real-time]"),
                           juce::dontSendNotification);
}

// ---------------------------------------------------------------------------
// Drag-drop
// ---------------------------------------------------------------------------

bool MainComponent::isInterestedInFileDrag(const juce::StringArray& files) {
    for (const auto& f : files) {
        const juce::String ext = juce::File(f).getFileExtension().toLowerCase();
        if (ext == ".wav" || ext == ".mp3" || ext == ".aif" || ext == ".aiff" || ext == ".flac")
            return true;
    }
    return false;
}

void MainComponent::filesDropped(const juce::StringArray& files, int, int) {
    for (const auto& f : files) {
        const juce::String ext = juce::File(f).getFileExtension().toLowerCase();
        if (ext == ".wav" || ext == ".mp3" || ext == ".aif" || ext == ".aiff" || ext == ".flac") {
            loadAudio(f);
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

void MainComponent::paint(juce::Graphics& g) {
    g.fillAll(juce::Colour::fromRGB(24, 24, 30));
}

void MainComponent::resized() {
    auto area = getLocalBounds();

    // Progress overlay, centred (visible only while a seek processes or DTW aligns).
    overlayVeil_.setBounds(getLocalBounds());
    {
        auto ov = getLocalBounds().withSizeKeepingCentre(420, 96);
        seekLabel_.setBounds(ov.removeFromTop(28));
        seekBar_.setBounds(ov.removeFromTop(26).reduced(10, 4));
        ov.removeFromTop(6);
        alignCancelBtn_.setBounds(ov.withSizeKeepingCentre(90, 26));
    }

    // Top bar: title (left) + audio-source picker + detector dropdown (right).
    auto top = area.removeFromTop(34);
    detectorBox_.setBounds(top.removeFromRight(300).reduced(4, 5));
    audioBox_.setBounds(top.removeFromRight(320).reduced(4, 5));
    title_.setBounds(top.reduced(8, 4));

    // Right properties panel.
    auto props = area.removeFromRight(360).reduced(8);
    propsTitle_.setBounds(props.removeFromTop(26));
    for (juce::Label* l : {&fileProp_, &rateProp_, &detProp_, &idxProp_, &confProp_, &tempoProp_,
                           &onsetProp_, &driftProp_})
        l->setBounds(props.removeFromTop(22));
    props.removeFromTop(8);
    gridToggle_.setBounds(props.removeFromTop(22));
    numToggle_.setBounds(props.removeFromTop(22));
    nameToggle_.setBounds(props.removeFromTop(22));

    props.removeFromTop(10);
    tuneTitle_.setBounds(props.removeFromTop(24));
    auto tuneRow = [&props](juce::Label& lbl, juce::Slider& s) {
        auto row = props.removeFromTop(26);
        lbl.setBounds(row.removeFromLeft(90));
        s.setBounds(row);
    };
    tuneRow(anchorLabel_, anchorSlider_);
    tuneRow(timingLabel_, timingSlider_);
    tuneRow(pcSemLabel_, pcSemSlider_);
    tuneRow(pcHoldLabel_, pcHoldSlider_);

    // Left content, stacked.
    auto left = area.reduced(8, 4);

    const int barH   = 30;
    const int rulerH = 22;
    const int gap    = 6;

    // Group-1 transport bar.
    {
        auto bar     = left.removeFromTop(barH);
        auto iconBtn = [&bar](TransportButton& b) { b.setBounds(bar.removeFromLeft(30).reduced(2)); };
        iconBtn(g1RewindBtn_);
        iconBtn(g1SkipBackBtn_);
        iconBtn(g1PlayBtn_);
        iconBtn(g1SkipFwdBtn_);
        iconBtn(g1StopBtn_);
        bar.removeFromLeft(8);
        g1FirstBtn_.setBounds(bar.removeFromLeft(98).reduced(2));
        audioBtn_.setBounds(bar.removeFromLeft(98).reduced(2));
        g1FitBtn_.setBounds(bar.removeFromLeft(40).reduced(2));
        g1FollowBtn_.setBounds(bar.removeFromLeft(70).reduced(2));
        // Right-aligned: time readout, then speed, then the state label fills the gap.
        g1TimeLabel_.setBounds(bar.removeFromRight(110).reduced(2));
        speedSlider_.setBounds(bar.removeFromRight(150).reduced(2));
        speedLabel_.setBounds(bar.removeFromRight(44).reduced(2));
        g1StateLabel_.setBounds(bar.reduced(6, 2));
    }

    // Remaining vertical space shared among the stacked views (cues take the remainder).
    auto      content = left;
    const int fixed   = rulerH * 2 + barH + 3 * gap; // 2 rulers + group-2 bar + gaps
    const int totalH  = juce::jmax(40, content.getHeight() - fixed);
    const int waveH   = juce::roundToInt(totalH * 0.30);
    const int laneH   = juce::roundToInt(totalH * 0.20);
    const int notesH  = juce::roundToInt(totalH * 0.28);

    ruler1_.setBounds(content.removeFromTop(rulerH));
    waveform_.setBounds(content.removeFromTop(waveH));
    content.removeFromTop(gap);
    lanes_.setBounds(content.removeFromTop(laneH));
    content.removeFromTop(gap);

    // Group-2 transport bar + shared ruler, then notes + cues.
    {
        auto bar = content.removeFromTop(barH);
        g2SyncBtn_.setBounds(bar.removeFromLeft(150).reduced(2));
        g2FirstBtn_.setBounds(bar.removeFromLeft(100).reduced(2));
        g2FitBtn_.setBounds(bar.removeFromLeft(40).reduced(2));
        g2AlignBtn_.setBounds(bar.removeFromLeft(80).reduced(2));
        g2FollowBtn_.setBounds(bar.removeFromLeft(70).reduced(2));
        followReadout_.setBounds(bar.reduced(6, 2));
    }
    ruler2_.setBounds(content.removeFromTop(rulerH));
    notes_.setBounds(content.removeFromTop(notesH));
    content.removeFromTop(gap);
    cues_.setBounds(content);
}

} // namespace vplight
