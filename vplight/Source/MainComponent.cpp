#include "MainComponent.h"

#include "vpcore/AudioFile.h"
#include "vpcore/BpmSchedule.h"
#include "vpcore/Manifest.h"
#include "vpcore/synth/SyntheticGenerator.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <algorithm>
#include <cmath>

namespace vplight {
namespace {

constexpr double kSkipSec = 5.0; // arrow-key / skip-button nudge amount

juce::File findManifest() {
    const char* candidates[] = {"data/manifest.json", "../data/manifest.json",
                                "../../data/manifest.json", "../../../data/manifest.json"};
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

} // namespace

MainComponent::MainComponent() {
    loadViolins();

    addAndMakeVisible(scoreView_);
    addAndMakeVisible(statusLabel_);
    statusLabel_.setColour(juce::Label::textColourId, juce::Colours::white);

    simPlayer_ = std::make_unique<SimPlayer>();

    initEngines();
    rebuildEngines();
    refreshScoreTracks();
    buildUI();
    applyLaneLayout();

    // Score view interaction -> transport / toggle sync.
    scoreView_.onSeek          = [this](double sec) { seekTo(sec); };
    scoreView_.onFollowChanged = [this](bool f) {
        followToggle_.setToggleState(f, juce::dontSendNotification);
    };

    // OSC control input (dispatched on the message thread).
    oscIn_.onStart = [this] { startPlayback(); };
    oscIn_.onStop  = [this] { stopPlayback(); };
    oscIn_.onBpm   = [this](double b) { setBpm(b); };
    oscIn_.onLevel = [this](int id, float v) { setViolinLevelById(id, v); };

    deviceManager_.initialiseWithDefaultDevices(2, 2);
    deviceManager_.addChangeListener(this);
    refreshInputChannels();
    refreshMidiOutputs();

    // Restore the last session (falls back to defaults if absent).
    applySettings(AppSettings::load(AppSettings::defaultFile()));

    setSize(1280, 760);

    // The root component holds keyboard focus so transport shortcuts (Space/Home/arrows)
    // reach keyPressed; the transport buttons are non-focusable so they never steal it.
    setWantsKeyboardFocus(true);
    grabKeyboardFocus();
    updateStateLabel();

    lastTickSec_ = juce::Time::getMillisecondCounterHiRes() * 0.001;
    startTimerHz(60);
}

MainComponent::~MainComponent() {
    stopTimer();
    deviceManager_.removeChangeListener(this);
    if (pipeline_)
        deviceManager_.removeAudioCallback(pipeline_.get());
    if (simPlayer_)
        deviceManager_.removeAudioCallback(simPlayer_.get());
    midiOut_.allNotesOff();
    // Auto-save the session.
    collectSettings().save(AppSettings::defaultFile());
}

// ---------------------------------------------------------------------------
// Setup
// ---------------------------------------------------------------------------

void MainComponent::loadViolins() {
    juce::File mf = findManifest();
    if (mf.existsAsFile()) {
        try {
            vpcore::Manifest m = vpcore::Manifest::loadFromJson(mf.getFullPathName().toStdString());
            juce::File synthDir = mf.getParentDirectory().getChildFile("synth");
            for (const auto& e : m.violins) {
                Violin v;
                v.score = std::make_unique<vpcore::Score>(vpcore::Score::build(e, m));
                v.label = e.label.empty() ? ("Violin " + juce::String(e.violinId))
                                          : juce::String(e.label);
                v.live = (e.role == vpcore::ViolinRole::SoloLive);
                v.violinId = e.violinId;
                v.audioPath = m.resolve(e.audioFile);
                v.synthPath = synthDir.getChildFile("violin" + juce::String(e.violinId) + ".wav")
                                  .getFullPathName().toStdString();
                const auto lr = lightRange(*v.score);
                v.lightLo = lr.first;
                v.lightHi = lr.second;
                violins_.push_back(std::move(v));
            }
        } catch (const std::exception&) {
            violins_.clear();
        }
    }

    if (violins_.empty()) {
        // Synthetic fallback so the app always runs.
        const int pattern[] = {69, 72, 71, 74, 67, 76, 70, 73};
        std::vector<vpcore::Note> notes;
        std::vector<vpcore::LightCue> cues;
        double t = 0.3;
        for (int r = 0; r < 12; ++r)
            for (int p : pattern) {
                notes.push_back({t, p, 0.2});
                cues.push_back({t, p, 100, 0.2});
                t += 0.25;
            }
        Violin v;
        v.score = std::make_unique<vpcore::Score>(vpcore::Score::fromLists(notes, cues, 0.015));
        v.label = "Synthetic (no corpus)";
        v.live = true;
        v.violinId = 2;
        const auto lr = lightRange(*v.score);
        v.lightLo = lr.first;
        v.lightHi = lr.second;
        violins_.push_back(std::move(v));
    }

    liveViolin_ = 0;
    for (int i = 0; i < (int)violins_.size(); ++i)
        if (violins_[(size_t)i].live) {
            liveViolin_ = i;
            break;
        }
}

int MainComponent::channelForViolin(int index) const {
    const int id = violins_[(size_t)index].violinId;
    return juce::jlimit(1, 16, id > 0 ? id : index + 1);
}

double MainComponent::loopLengthSec(const vpcore::Score& s) const {
    double len = 0.0;
    for (const auto& n : s.notes())
        len = std::max(len, n.refTimeSec + std::max(0.0, n.durationSec));
    for (const auto& c : s.lightCues())
        len = std::max(len, c.refTimeSec + std::max(0.0, c.durationSec));
    return len;
}

void MainComponent::initEngines() {
    const int n = (int)violins_.size();
    level_ = std::make_unique<std::atomic<float>[]>((size_t)n);
    for (int i = 0; i < n; ++i)
        level_[(size_t)i].store(1.0f);

    engines_.clear();
    engines_.resize((size_t)n);
    for (int i = 0; i < n; ++i) {
        auto& e = engines_[(size_t)i];
        e.osc = std::make_unique<OscOutputSink>();
        e.osc->setAddressPrefix("/vp/violin/" + std::to_string(violins_[(size_t)i].violinId) +
                                "/light/");
        e.sink = std::make_unique<ViolinOutputSink>();
        e.sink->configure(violins_[(size_t)i].violinId, channelForViolin(i), &level_[(size_t)i],
                          e.osc.get(), &midiOut_);
    }

    // One lane strip + label per violin (live one shown first/tallest, see resized()).
    laneStrips_.clear();
    stripLabels_.clear();
    for (int i = 0; i < n; ++i) {
        auto strip = std::make_unique<LaneVisualiser>();
        addAndMakeVisible(*strip);
        laneStrips_.push_back(std::move(strip));

        auto lbl = std::make_unique<juce::Label>();
        lbl->setText(violins_[(size_t)i].label + (violins_[(size_t)i].live ? "  [LIVE]" : ""),
                     juce::dontSendNotification);
        lbl->setColour(juce::Label::textColourId, violins_[(size_t)i].live
                                                      ? juce::Colours::deepskyblue
                                                      : juce::Colours::lightgrey);
        lbl->setFont(juce::Font(violins_[(size_t)i].live ? 13.0f : 11.0f, juce::Font::bold));
        lbl->setJustificationType(juce::Justification::topLeft);
        addAndMakeVisible(*lbl);
        stripLabels_.push_back(std::move(lbl));
    }
}

void MainComponent::rebuildEngines() {
    for (int i = 0; i < (int)engines_.size(); ++i) {
        auto& e = engines_[(size_t)i];
        e.router.reset(); // drop the old router before the AdsrEngine it references
        e.adsr = std::make_unique<vpcore::AdsrEngine>();
        e.adsr->setParams(currentAdsr_);
        vpcore::ManualClock& clk = violins_[(size_t)i].live ? perfClock_ : loopClock_;
        e.router = std::make_unique<vpcore::CueRouter>(*violins_[(size_t)i].score, *e.adsr, *e.sink,
                                                       clk, 60.0);
        if (!violins_[(size_t)i].live) {
            // Loop violins: schedule their light cues in NATIVE (120-BPM) time, tiled to
            // the horizon. The loop clock advances at bpm/120, so they play at `bpm_`.
            const double loopLen = loopLengthSec(*violins_[(size_t)i].score);
            auto tiled = vpcore::tileCuesToHorizon(violins_[(size_t)i].score->lightCues(), loopLen,
                                                   kLoopHorizonSec);
            e.router->scheduleBaked(tiled);
        }
    }
}

void MainComponent::applyLaneLayout() {
    for (int i = 0; i < (int)laneStrips_.size(); ++i) {
        const Violin& v = violins_[(size_t)i];
        laneStrips_[(size_t)i]->setLayout(v.lightLo, v.lightHi - v.lightLo + 1);
    }
}

void MainComponent::refreshScoreTracks() {
    std::vector<ScoreView::Track> tracks;
    for (const auto& v : violins_)
        tracks.push_back(ScoreView::Track{v.label, v.live, &v.score->notes()});
    scoreView_.setTracks(std::move(tracks));
}

// ---------------------------------------------------------------------------
// UI construction: pinned header (Mode + BPM + Transport) over tabs
// ---------------------------------------------------------------------------

void MainComponent::buildUI() {
    addAndMakeVisible(header_);
    addAndMakeVisible(tabs_);
    tabs_.setOutline(0);
    const juce::Colour tabBg = juce::Colour::fromRGB(22, 22, 28);

    buildHeader();
    buildSimTab();
    buildLightTab();
    buildMixTab();
    buildAudioTab();
    buildDisplayTab();
    tabs_.addTab("Simulation", tabBg, &simTab_, false);
    tabs_.addTab("Light", tabBg, &lightTab_, false);
    tabs_.addTab("Mix", tabBg, &mixTab_, false);
    tabs_.addTab("Audio & OSC", tabBg, &audioTab_, false);
    tabs_.addTab("Display", tabBg, &dispTab_, false);

    simDesc_.setText(modeSourceSummary(), juce::dontSendNotification);
}

void MainComponent::buildHeader() {
    auto addHdr = [this](juce::Component& parent, juce::Label& l, const juce::String& t) {
        l.setText(t, juce::dontSendNotification);
        l.setFont(juce::Font(13.0f, juce::Font::bold));
        l.setColour(juce::Label::textColourId, juce::Colours::orange);
        parent.addAndMakeVisible(l);
    };

    addHdr(header_, modeHdr_, "MODE (Violin 2 source)");
    header_.addAndMakeVisible(modeBox_);
    modeBox_.addItem("Simulate", 1);
    modeBox_.addItem("Live (audio input)", 2);
    modeBox_.setSelectedId(1, juce::dontSendNotification);
    modeBox_.onChange = [this] {
        setMode(modeBox_.getSelectedId() == 2 ? Mode::Live : Mode::Simulate);
    };

    addHdr(header_, bpmHdr_, "BPM (loops 1/3/4)");
    header_.addAndMakeVisible(bpmSlider_);
    bpmSlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    bpmSlider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 56, 18);
    bpmSlider_.setRange(40.0, 240.0, 0.1);
    bpmSlider_.setValue(bpm_, juce::dontSendNotification);
    bpmSlider_.onValueChange = [this] { setBpm(bpmSlider_.getValue()); };

    // Transport (global start/stop + scrubbing). Icon buttons, all non-focusable so the
    // keyboard shortcuts in keyPressed() take precedence.
    header_.addAndMakeVisible(rewindBtn_);
    rewindBtn_.onClick = [this] { rewindToStart(); };
    header_.addAndMakeVisible(skipBackBtn_);
    skipBackBtn_.onClick = [this] { skipBy(-kSkipSec); };
    header_.addAndMakeVisible(playBtn_);
    playBtn_.onClick = [this] { togglePlay(); };
    header_.addAndMakeVisible(skipFwdBtn_);
    skipFwdBtn_.onClick = [this] { skipBy(+kSkipSec); };
    header_.addAndMakeVisible(stopBtn_);
    stopBtn_.onClick = [this] { stopPlayback(); };

    header_.addAndMakeVisible(stateLabel_);
    stateLabel_.setFont(juce::Font(11.0f, juce::Font::bold));
    stateLabel_.setJustificationType(juce::Justification::centredLeft);

    header_.addAndMakeVisible(timeLabel_);
    timeLabel_.setColour(juce::Label::textColourId, juce::Colours::white);
    timeLabel_.setFont(juce::Font(15.0f, juce::Font::bold));
    timeLabel_.setJustificationType(juce::Justification::centredRight);
    timeLabel_.setText("0:00 / 0:00", juce::dontSendNotification);

    header_.addAndMakeVisible(speedLabel_);
    speedLabel_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    speedLabel_.setFont(11.0f);
    speedLabel_.setText("Speed", juce::dontSendNotification);
    speedLabel_.setJustificationType(juce::Justification::centredLeft);
    header_.addAndMakeVisible(speedSlider_);
    speedSlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    speedSlider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 44, 18);
    speedSlider_.setRange(0.25, 2.0, 0.01);
    speedSlider_.setValue(1.0, juce::dontSendNotification);
    speedSlider_.onValueChange = [this] { setSpeed(speedSlider_.getValue()); };

    header_.addAndMakeVisible(posSlider_);
    posSlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    posSlider_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    posSlider_.setRange(0.0, 1.0, 0.001);
    posSlider_.onDragStart = [this] { scrubbing_ = true; };
    posSlider_.onDragEnd   = [this] {
        scrubbing_ = false;
        seekTo(posSlider_.getValue());
    };

    header_.onResized = [this] {
        auto r = header_.getLocalBounds().reduced(8, 6);
        modeHdr_.setBounds(r.removeFromTop(15));
        modeBox_.setBounds(r.removeFromTop(24));
        r.removeFromTop(4);
        bpmHdr_.setBounds(r.removeFromTop(15));
        bpmSlider_.setBounds(r.removeFromTop(24));
        r.removeFromTop(6);
        // Transport row: five square icon buttons on the left, state + time on the right.
        auto       tr     = r.removeFromTop(30);
        const int  btn    = 30;
        const int  gap    = 3;
        auto       placeBtn = [&](TransportButton& b) {
            b.setBounds(tr.removeFromLeft(btn));
            tr.removeFromLeft(gap);
        };
        placeBtn(rewindBtn_);
        placeBtn(skipBackBtn_);
        placeBtn(playBtn_);
        placeBtn(skipFwdBtn_);
        placeBtn(stopBtn_);
        tr.removeFromLeft(6);
        timeLabel_.setBounds(tr.removeFromRight(110));
        stateLabel_.setBounds(tr); // remaining middle
        r.removeFromTop(4);
        posSlider_.setBounds(r.removeFromTop(20));
        r.removeFromTop(4);
        // Speed gets its own row below the position slider.
        auto sr = r.removeFromTop(24);
        speedLabel_.setBounds(sr.removeFromLeft(44));
        sr.removeFromLeft(4);
        speedSlider_.setBounds(sr);
    };
}

void MainComponent::buildSimTab() {
    // The Simulation tab scrolls: a viewport over simContent_ holding all controls.
    simTab_.addAndMakeVisible(simScrollVp_);
    simScrollVp_.setViewedComponent(&simContent_, false);
    simScrollVp_.setScrollBarsShown(true, false);

    auto addHdr = [this](juce::Label& l, const juce::String& t) {
        l.setText(t, juce::dontSendNotification);
        l.setFont(juce::Font(13.0f, juce::Font::bold));
        l.setColour(juce::Label::textColourId, juce::Colours::orange);
        simContent_.addAndMakeVisible(l);
    };
    auto mkSlider = [this](juce::Slider& s, juce::Label& l, const char* name, double lo, double hi,
                           double step, double val) {
        l.setText(name, juce::dontSendNotification);
        l.setColour(juce::Label::textColourId, juce::Colours::white);
        l.setFont(11.0f);
        simContent_.addAndMakeVisible(l);
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 56, 18);
        s.setRange(lo, hi, step);
        s.setValue(val, juce::dontSendNotification);
        s.onValueChange = [this] { onSimParamChanged(); };
        simContent_.addAndMakeVisible(s);
    };

    addHdr(simHdr_, "SIMULATION (Violin 2)");
    simContent_.addAndMakeVisible(simSourceBox_);
    simSourceBox_.addItem("Event (exact ground truth, no audio)", 1);
    simSourceBox_.addItem("Audio: real recording", 2);
    simSourceBox_.addItem("Audio: SoundFont synth", 3);
    simSourceBox_.setSelectedId(1, juce::dontSendNotification);
    simSourceBox_.onChange = [this] {
        simSource_ = (SimSource)(simSourceBox_.getSelectedId() - 1);
        stopPlayback();
        simArmed_ = false; // source changed -> rebuild on next play
        simDesc_.setText(modeSourceSummary(), juce::dontSendNotification);
    };
    simContent_.addAndMakeVisible(simScenarioBox_);
    simScenarioBox_.addItem("clean", 1);
    simScenarioBox_.addItem("phasing ramp", 2);
    simScenarioBox_.addItem("phasing + slips", 3);
    simScenarioBox_.setSelectedId(2, juce::dontSendNotification);
    simScenarioBox_.onChange = [this] {
        applyScenarioPreset(simScenarioBox_.getSelectedId());
        stopPlayback();
        simArmed_ = false;
    };

    // Warp parameters.
    addHdr(warpHdr_, "WARP (performance time-map)");
    mkSlider(warpS_[0], warpL_[0], "Tempo x", 0.5, 1.5, 0.001, 1.04);
    mkSlider(warpS_[1], warpL_[1], "Drift amt", 0.0, 0.2, 0.001, 0.03);
    mkSlider(warpS_[2], warpL_[2], "Drift per (s)", 2.0, 60.0, 0.1, 12.0);
    mkSlider(warpS_[3], warpL_[3], "Phasing", 0.0, 0.5, 0.001, 0.18);

    // Adversary parameters (Event source only).
    addHdr(advHdr_, "ADVERSARY (Event source only)");
    mkSlider(advS_[0], advL_[0], "Drop prob", 0.0, 0.3, 0.001, 0.0);
    mkSlider(advS_[1], advL_[1], "Insert prob", 0.0, 0.3, 0.001, 0.0);
    mkSlider(advS_[2], advL_[2], "Pitch err", 0.0, 0.3, 0.001, 0.0);
    mkSlider(advS_[3], advL_[3], "Jitter (s)", 0.0, 0.05, 0.001, 0.0);
    mkSlider(advS_[4], advL_[4], "Seed", 0.0, 9999.0, 1.0, 1234.0);

    // Tone-synth fallback parameters (Event source, or audio-load failure).
    addHdr(toneHdr_, "TONE SYNTH (fallback audio)");
    mkSlider(toneS_[0], toneL_[0], "Harmonics", 1.0, 12.0, 1.0, 4.0);
    mkSlider(toneS_[1], toneL_[1], "Vibrato Hz", 0.0, 10.0, 0.1, 5.0);
    mkSlider(toneS_[2], toneL_[2], "Vib cents", 0.0, 50.0, 0.5, 0.0);
    mkSlider(toneS_[3], toneL_[3], "Noise", 0.0, 0.5, 0.001, 0.0);
    mkSlider(toneS_[4], toneL_[4], "Attack (s)", 0.0, 0.1, 0.001, 0.005);
    mkSlider(toneS_[5], toneL_[5], "Release (s)", 0.0, 0.5, 0.001, 0.04);

    simContent_.addAndMakeVisible(resyncBtn_);
    resyncBtn_.onClick = [this] { doResync(); };
    simContent_.addAndMakeVisible(simDesc_);
    simDesc_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    simDesc_.setFont(11.5f);
    simDesc_.setJustificationType(juce::Justification::topLeft);

    simContent_.addAndMakeVisible(savePresetBtn_);
    savePresetBtn_.onClick = [this] { savePresetDialog(); };
    simContent_.addAndMakeVisible(loadPresetBtn_);
    loadPresetBtn_.onClick = [this] { loadPresetDialog(); };

    applyScenarioPreset(simScenarioBox_.getSelectedId());

    simTab_.onResized = [this] {
        auto r = simTab_.getLocalBounds();
        simScrollVp_.setBounds(r);
        layoutSimContent(r.getWidth() - 10);
    };
}

void MainComponent::applyScenarioPreset(int scenarioId) {
    warpS_[0].setValue(1.04, juce::dontSendNotification);
    warpS_[1].setValue(0.03, juce::dontSendNotification);
    warpS_[2].setValue(12.0, juce::dontSendNotification);
    warpS_[3].setValue(scenarioId >= 2 ? 0.18 : 0.0, juce::dontSendNotification);

    const bool slips = (scenarioId == 3);
    advS_[0].setValue(slips ? 0.04 : 0.0, juce::dontSendNotification);
    advS_[1].setValue(slips ? 0.04 : 0.0, juce::dontSendNotification);
    advS_[2].setValue(slips ? 0.03 : 0.0, juce::dontSendNotification);
    advS_[3].setValue(slips ? 0.006 : 0.0, juce::dontSendNotification);
    advS_[4].setValue(1234.0, juce::dontSendNotification);
}

void MainComponent::onSimParamChanged() {
    stopPlayback();
    simArmed_ = false;
}

void MainComponent::layoutSimContent(int width) {
    const int x = 8, w = juce::jmax(80, width - 16);
    int       y = 8;
    auto row = [&](juce::Component& c, int h, int gap = 4) {
        c.setBounds(x, y, w, h);
        y += h + gap;
    };
    auto hdr = [&](juce::Component& c) {
        y += 4;
        c.setBounds(x, y, w, 16);
        y += 20;
    };
    auto slider = [&](juce::Label& l, juce::Slider& s) {
        l.setBounds(x, y, 78, 22);
        s.setBounds(x + 80, y, w - 80, 22);
        y += 25;
    };

    row(simHdr_, 16, 6);
    row(simSourceBox_, 24);
    row(simScenarioBox_, 24, 8);

    hdr(warpHdr_);
    for (int i = 0; i < kNumWarp; ++i)
        slider(warpL_[i], warpS_[i]);
    hdr(advHdr_);
    for (int i = 0; i < kNumAdv; ++i)
        slider(advL_[i], advS_[i]);
    hdr(toneHdr_);
    for (int i = 0; i < kNumTone; ++i)
        slider(toneL_[i], toneS_[i]);

    y += 4;
    row(resyncBtn_, 24, 8);
    row(simDesc_, 64, 10);
    simContent_.setSize(width, y + 26 + 8);
    auto pr = juce::Rectangle<int>(x, y, w, 26);
    savePresetBtn_.setBounds(pr.removeFromLeft(w / 2 - 4));
    loadPresetBtn_.setBounds(pr.removeFromRight(w - w / 2 - 4));
}

void MainComponent::buildLightTab() {
    adsrHdr_.setText("ADSR (light envelope)", juce::dontSendNotification);
    adsrHdr_.setFont(juce::Font(13.0f, juce::Font::bold));
    adsrHdr_.setColour(juce::Label::textColourId, juce::Colours::orange);
    lightTab_.addAndMakeVisible(adsrHdr_);

    struct Spec { const char* name; double lo, hi, val; };
    const Spec specs[kNumAdsr] = {
        {"Attack (s)", 0.0, 1.0, currentAdsr_.attack},
        {"Decay (s)", 0.0, 2.0, currentAdsr_.decay},
        {"Sustain", 0.0, 1.0, currentAdsr_.sustain},
        {"Release (s)", 0.0, 2.0, currentAdsr_.release},
        {"Bright min", 0.0, 1.0, currentAdsr_.brightMin},
        {"Bright max", 0.0, 1.0, currentAdsr_.brightMax},
    };
    for (int i = 0; i < kNumAdsr; ++i) {
        adsrLabels_[i].setText(specs[i].name, juce::dontSendNotification);
        adsrLabels_[i].setColour(juce::Label::textColourId, juce::Colours::white);
        adsrLabels_[i].setFont(11.5f);
        lightTab_.addAndMakeVisible(adsrLabels_[i]);
        auto& s = adsrSliders_[i];
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 56, 18);
        s.setRange(specs[i].lo, specs[i].hi, 0.001);
        s.setValue(specs[i].val, juce::dontSendNotification);
        s.onValueChange = [this] { applyAdsrFromSliders(); };
        lightTab_.addAndMakeVisible(s);
    }

    lightTab_.onResized = [this] {
        auto r = lightTab_.getLocalBounds().reduced(8);
        adsrHdr_.setBounds(r.removeFromTop(16));
        r.removeFromTop(6);
        for (int i = 0; i < kNumAdsr; ++i) {
            auto row = r.removeFromTop(24);
            adsrLabels_[i].setBounds(row.removeFromLeft(80));
            adsrSliders_[i].setBounds(row);
            r.removeFromTop(4);
        }
    };
}

void MainComponent::buildMixTab() {
    mixHdr_.setText("TRACK LEVELS", juce::dontSendNotification);
    mixHdr_.setFont(juce::Font(13.0f, juce::Font::bold));
    mixHdr_.setColour(juce::Label::textColourId, juce::Colours::orange);
    mixTab_.addAndMakeVisible(mixHdr_);

    levelSliders_.clear();
    levelLabels_.clear();
    for (int i = 0; i < (int)violins_.size(); ++i) {
        auto lbl = std::make_unique<juce::Label>();
        lbl->setText(violins_[(size_t)i].label + (violins_[(size_t)i].live ? "  (LIVE)" : ""),
                     juce::dontSendNotification);
        lbl->setColour(juce::Label::textColourId,
                       violins_[(size_t)i].live ? juce::Colours::deepskyblue : juce::Colours::white);
        lbl->setFont(juce::Font(violins_[(size_t)i].live ? 12.5f : 11.5f, juce::Font::bold));
        mixTab_.addAndMakeVisible(*lbl);
        levelLabels_.push_back(std::move(lbl));

        auto s = std::make_unique<juce::Slider>();
        s->setSliderStyle(juce::Slider::LinearHorizontal);
        s->setTextBoxStyle(juce::Slider::TextBoxRight, false, 52, 18);
        s->setRange(0.0, 1.0, 0.001);
        s->setValue(1.0, juce::dontSendNotification);
        const int idx = i;
        s->onValueChange = [this, idx] {
            setViolinLevel(idx, (float)levelSliders_[(size_t)idx]->getValue());
        };
        mixTab_.addAndMakeVisible(*s);
        levelSliders_.push_back(std::move(s));
    }

    mixTab_.onResized = [this] {
        auto r = mixTab_.getLocalBounds().reduced(8);
        mixHdr_.setBounds(r.removeFromTop(16));
        r.removeFromTop(8);
        for (int i = 0; i < (int)levelSliders_.size(); ++i) {
            levelLabels_[(size_t)i]->setBounds(r.removeFromTop(16));
            levelSliders_[(size_t)i]->setBounds(r.removeFromTop(24));
            r.removeFromTop(10);
        }
    };
}

void MainComponent::buildAudioTab() {
    auto addHdr = [this](juce::Label& l, const juce::String& t) {
        l.setText(t, juce::dontSendNotification);
        l.setFont(juce::Font(13.0f, juce::Font::bold));
        l.setColour(juce::Label::textColourId, juce::Colours::orange);
        audioTab_.addAndMakeVisible(l);
    };

    addHdr(audioHdr_, "AUDIO INPUT (Violin 2 live)");
    audioTab_.addAndMakeVisible(inputChannelBox_);
    inputChannelBox_.onChange = [this] {
        if (pipeline_)
            pipeline_->setInputChannel(inputChannelBox_.getSelectedId() - 1);
    };
    audioTab_.addAndMakeVisible(audioBtn_);
    audioBtn_.onClick = [this] { openAudioSettings(); };

    addHdr(midiHdr_, "MIDI OUTPUT (cues)");
    audioTab_.addAndMakeVisible(midiOutBox_);
    midiOutBox_.onChange = [this] { openMidiOut(); };

    addHdr(oscHdr_, "OSC OUTPUT (MadMapper)");
    audioTab_.addAndMakeVisible(hostEditor_);
    hostEditor_.setText("127.0.0.1");
    audioTab_.addAndMakeVisible(portEditor_);
    portEditor_.setText("8000");
    audioTab_.addAndMakeVisible(oscBtn_);
    oscBtn_.onClick = [this] { connectOscOut(); };

    addHdr(oscInHdr_, "OSC INPUT (start / bpm / levels)");
    audioTab_.addAndMakeVisible(oscInPortEditor_);
    oscInPortEditor_.setText("9000");
    audioTab_.addAndMakeVisible(oscInBtn_);
    oscInBtn_.onClick = [this] { connectOscIn(); };

    audioTab_.onResized = [this] {
        auto r = audioTab_.getLocalBounds().reduced(8);
        auto row = [&](juce::Component& c, int h, int gap = 4) {
            c.setBounds(r.removeFromTop(h));
            r.removeFromTop(gap);
        };
        row(audioHdr_, 16);
        row(inputChannelBox_, 24);
        row(audioBtn_, 24, 12);
        row(midiHdr_, 16);
        row(midiOutBox_, 24, 12);
        row(oscHdr_, 16);
        auto hp = r.removeFromTop(24);
        hostEditor_.setBounds(hp.removeFromLeft(hp.getWidth() - 70));
        hp.removeFromLeft(6);
        portEditor_.setBounds(hp);
        r.removeFromTop(4);
        row(oscBtn_, 24, 12);
        row(oscInHdr_, 16);
        auto ip = r.removeFromTop(24);
        oscInPortEditor_.setBounds(ip.removeFromLeft(80));
        ip.removeFromLeft(6);
        oscInBtn_.setBounds(ip);
    };
}

void MainComponent::buildDisplayTab() {
    dispHdr_.setText("DISPLAY", juce::dontSendNotification);
    dispHdr_.setFont(juce::Font(13.0f, juce::Font::bold));
    dispHdr_.setColour(juce::Label::textColourId, juce::Colours::orange);
    dispTab_.addAndMakeVisible(dispHdr_);

    for (auto* t : {&gridToggle_, &numbersToggle_, &namesToggle_}) {
        t->setColour(juce::ToggleButton::textColourId, juce::Colours::white);
        t->onClick = [this] { applyDisplayToggles(); };
        dispTab_.addAndMakeVisible(*t);
    }
    followToggle_.setColour(juce::ToggleButton::textColourId, juce::Colours::white);
    followToggle_.setToggleState(true, juce::dontSendNotification);
    followToggle_.onClick = [this] { scoreView_.setFollow(followToggle_.getToggleState()); };
    dispTab_.addAndMakeVisible(followToggle_);

    dispTab_.onResized = [this] {
        auto r = dispTab_.getLocalBounds().reduced(8);
        auto row = [&](juce::Component& c, int h, int gap = 4) {
            c.setBounds(r.removeFromTop(h));
            r.removeFromTop(gap);
        };
        row(dispHdr_, 16, 6);
        row(gridToggle_, 22);
        row(numbersToggle_, 22);
        row(namesToggle_, 22, 10);
        row(followToggle_, 22);
    };
}

// ---------------------------------------------------------------------------
// Control handlers
// ---------------------------------------------------------------------------

void MainComponent::setMode(Mode m) {
    mode_ = m;
    stopPlayback();
    if (m == Mode::Live) {
        if (simPlayer_)
            deviceManager_.removeAudioCallback(simPlayer_.get());
        simArmed_ = false;
        if (!pipeline_)
            pipeline_ = std::make_unique<AudioPipeline>(liveScore());
        pipeline_->setInputChannel(std::max(0, inputChannelBox_.getSelectedId() - 1));
        deviceManager_.addAudioCallback(pipeline_.get());
        // Give the position bar a meaningful range in Live (no sim buffer to size it).
        const auto&  ln  = liveScore().notes();
        const double dur = ln.empty() ? 1.0 : ln.back().refTimeSec + 1.0;
        posSlider_.setRange(0.0, std::max(0.001, dur), 0.001);
    } else {
        if (pipeline_)
            deviceManager_.removeAudioCallback(pipeline_.get());
    }
    simDesc_.setText(modeSourceSummary(), juce::dontSendNotification);
}

// Build the warp, the warped audio buffer (always audible: tones for Event, the
// recording/synth for the audio sources), and the simulated onset stream for Violin 2.
// Leaves the transport untouched; startPlayback() resets the followers and plays.
void MainComponent::armSimulation() {
    simSource_ = (SimSource)(simSourceBox_.getSelectedId() - 1);

    const auto& notes = liveScore().notes();
    if (notes.empty())
        return;
    const double dur = notes.back().refTimeSec + 1.0;

    vpcore::WarpParams wp;
    wp.globalTempo    = warpS_[0].getValue();
    wp.driftAmount    = warpS_[1].getValue();
    wp.driftPeriodSec = warpS_[2].getValue();
    const double phasing = warpS_[3].getValue();
    if (phasing > 0.0)
        wp.phasing = {{dur * 0.3, dur * 0.5, phasing}};
    warp_ = std::make_unique<vpcore::WarpModel>(wp, dur);

    gtOnsetTimes_.clear();
    gtOnsetTimes_.reserve(notes.size());
    for (const auto& n : notes)
        gtOnsetTimes_.push_back(warp_->refToPerf(n.refTimeSec));

    vpcore::AudioBuffer src;
    const Violin&       v = violins_[(size_t)liveViolin_];
    bool                loaded = false;
    if (simSource_ == SimSource::AudioSynth && juce::File(v.synthPath).existsAsFile()) {
        try { src = vpcore::loadAudioMono(v.synthPath); loaded = true; } catch (...) {}
    }
    if (!loaded && simSource_ != SimSource::Event && !v.audioPath.empty() &&
        juce::File(v.audioPath).existsAsFile()) {
        try { src = vpcore::loadAudioMono(v.audioPath); loaded = true; } catch (...) {}
    }
    if (!loaded) {
        std::vector<vpcore::NoteSpec> ns;
        for (const auto& n : notes)
            ns.push_back({n.refTimeSec, n.pitchMidi, n.durationSec, 100});
        vpcore::ToneOptions to;
        to.harmonics    = (int)toneS_[0].getValue();
        to.vibratoHz    = toneS_[1].getValue();
        to.vibratoCents = toneS_[2].getValue();
        to.noiseLevel   = toneS_[3].getValue();
        to.attackSec    = toneS_[4].getValue();
        to.releaseSec   = toneS_[5].getValue();
        src = vpcore::renderTones(ns, to);
    }
    const vpcore::AudioBuffer warped = vpcore::warpAudio(src, warp_->groundTruth());
    simAudio_     = warped.samples;
    simAudioRate_ = warped.sampleRate;

    if (simSource_ == SimSource::Event) {
        simStream_ = vpcore::buildOnsetStream(notes, warp_->groundTruth());
        vpcore::AdversaryParams ap;
        ap.dropProb       = advS_[0].getValue();
        ap.insertProb     = advS_[1].getValue();
        ap.pitchErrorProb = advS_[2].getValue();
        ap.jitterSec      = advS_[3].getValue();
        ap.seed           = (unsigned)advS_[4].getValue();
        if (ap.dropProb > 0.0 || ap.insertProb > 0.0 || ap.pitchErrorProb > 0.0 ||
            ap.jitterSec > 0.0)
            simStream_ = vpcore::perturb(simStream_, ap);
    }

    if (simPlayer_) {
        simPlayer_->setBuffer(simAudio_, simAudioRate_);
        simPlayer_->setSpeed(speedSlider_.getValue());
        deviceManager_.addAudioCallback(simPlayer_.get());
    }

    posSlider_.setRange(0.0, std::max(0.001, simPlayer_ ? simPlayer_->durationSec() : dur), 0.001);

    simArmed_ = true;
    simDesc_.setText(modeSourceSummary(), juce::dontSendNotification);
}

void MainComponent::resetFollowers() {
    simPos_ = 0;
    eventLine_.clear();
    if (mode_ == Mode::Live) {
        if (pipeline_)
            pipeline_->forceResync(0);
        simFollower_.reset();
        audioSim_.reset();
    } else if (simArmed_) {
        if (simSource_ == SimSource::Event) {
            simFollower_ = std::make_unique<vpcore::LiveFollower>(liveScore());
            audioSim_.reset();
        } else {
            simFollower_.reset();
            audioSim_ = std::make_unique<AudioSimRunner>();
            audioSim_->prepare(liveScore(), simAudio_, simAudioRate_);
        }
    }
}

// ---------------------------------------------------------------------------
// Transport
// ---------------------------------------------------------------------------

void MainComponent::startPlayback() {
    if (transport_ == Transport::Playing)
        return;

    if (transport_ == Transport::Paused) {
        // Resume: don't reset the timelines, just continue.
        liveStreamPrev_ = (mode_ == Mode::Live && pipeline_) ? pipeline_->streamTimeSec() : 0.0;
        if (mode_ == Mode::Simulate && simPlayer_)
            simPlayer_->play();
        transport_ = Transport::Playing;
        playBtn_.setPlaying(true);
        updateStateLabel();
        return;
    }

    // Fresh start from Stopped.
    if (mode_ == Mode::Simulate) {
        if (!simArmed_)
            armSimulation();
        if (!simArmed_)
            return; // nothing to play (empty score)
    }
    perfTime_       = 0.0;
    loopPhase_      = 0.0;
    liveStreamPrev_ = (mode_ == Mode::Live && pipeline_) ? pipeline_->streamTimeSec() : 0.0;
    midiOut_.allNotesOff();
    rebuildEngines(); // fresh loop schedules + cleared envelopes
    resetFollowers();
    if (mode_ == Mode::Simulate && simPlayer_)
        simPlayer_->play();
    transport_ = Transport::Playing;
    playBtn_.setPlaying(true);
    updateStateLabel();
}

void MainComponent::pausePlayback() {
    if (simPlayer_)
        simPlayer_->pause();
    transport_ = Transport::Paused;
    playBtn_.setPlaying(false);
    updateStateLabel();
}

void MainComponent::togglePlay() {
    if (transport_ == Transport::Playing)
        pausePlayback();
    else
        startPlayback();
}

void MainComponent::stopPlayback() {
    if (simPlayer_)
        simPlayer_->stop();
    transport_      = Transport::Stopped;
    playBtn_.setPlaying(false);
    updateStateLabel();
    perfTime_       = 0.0;
    loopPhase_      = 0.0;
    liveStreamPrev_ = (mode_ == Mode::Live && pipeline_) ? pipeline_->streamTimeSec() : 0.0;
    perfClock_.set(0.0);
    loopClock_.set(-1.0);
    midiOut_.allNotesOff();
    rebuildEngines();
    for (auto& e : engines_)
        e.sink->blackout(); // zero the OSC lights + preview (MIDI already silenced)
    resetFollowers();
    posSlider_.setValue(0.0, juce::dontSendNotification);
}

void MainComponent::seekTo(double sec) {
    if (mode_ != Mode::Simulate || !simArmed_)
        return;
    const double dur = simPlayer_ ? simPlayer_->durationSec() : sec;
    sec = juce::jlimit(0.0, dur, sec);
    const int  gt       = gtIndexAtPerfTime(sec);
    const bool backward = sec < perfTime_;

    if (simSource_ == SimSource::Event) {
        simPos_ = 0;
        while (simPos_ < simStream_.size() && simStream_[simPos_].tSec < sec)
            ++simPos_;
        if (simFollower_)
            simFollower_->forceResync(std::max(0, gt));
    } else {
        if (backward) {
            audioSim_ = std::make_unique<AudioSimRunner>();
            audioSim_->prepare(liveScore(), simAudio_, simAudioRate_);
        }
        if (audioSim_)
            audioSim_->advance(sec);
        if (audioSim_)
            audioSim_->forceResync(std::max(0, gt));
    }
    if (simPlayer_)
        simPlayer_->setPosition(sec);
    perfTime_ = sec;
    // The loops restart from their pattern at a seek (a burst-free approximation; loop
    // re-phasing mid-stream isn't supported by the baked schedule).
    loopPhase_ = 0.0;
    midiOut_.allNotesOff();
    rebuildEngines();
    for (auto& e : engines_)
        e.sink->blackout();
}

void MainComponent::setSpeed(double x) {
    if (simPlayer_)
        simPlayer_->setSpeed(x);
}

void MainComponent::rewindToStart() {
    seekTo(0.0); // no-op outside armed Simulate mode; preserves play/pause state
}

void MainComponent::skipBy(double delta) {
    seekTo(perfTime_ + delta);
}

void MainComponent::updateStateLabel() {
    switch (transport_) {
        case Transport::Stopped:
            stateLabel_.setText("STOPPED", juce::dontSendNotification);
            stateLabel_.setColour(juce::Label::textColourId, juce::Colours::grey);
            break;
        case Transport::Playing:
            stateLabel_.setText("PLAYING", juce::dontSendNotification);
            stateLabel_.setColour(juce::Label::textColourId, juce::Colours::limegreen);
            break;
        case Transport::Paused:
            stateLabel_.setText("PAUSED", juce::dontSendNotification);
            stateLabel_.setColour(juce::Label::textColourId, juce::Colours::orange);
            break;
    }
}

bool MainComponent::keyPressed(const juce::KeyPress& key) {
    // Don't hijack keys while the user is typing into a slider's text box.
    if (dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()))
        return false;
    const int kc = key.getKeyCode();
    if (kc == juce::KeyPress::spaceKey) { togglePlay(); return true; }
    if (kc == juce::KeyPress::homeKey)  { rewindToStart(); return true; }
    if (kc == juce::KeyPress::leftKey)  { skipBy(-kSkipSec); return true; }
    if (kc == juce::KeyPress::rightKey) { skipBy(+kSkipSec); return true; }
    return false;
}

void MainComponent::setBpm(double bpm) {
    bpm_ = juce::jlimit(40.0, 240.0, bpm);
    bpmSlider_.setValue(bpm_, juce::dontSendNotification);
    // No reschedule: the loop clock advances at bpm/120 each tick, so the change is
    // smooth and phase-continuous.
}

void MainComponent::setViolinLevel(int violinIndex, float level) {
    if (violinIndex < 0 || violinIndex >= (int)violins_.size())
        return;
    level = juce::jlimit(0.0f, 1.0f, level);
    level_[(size_t)violinIndex].store(level);
    if (violinIndex < (int)levelSliders_.size())
        levelSliders_[(size_t)violinIndex]->setValue(level, juce::dontSendNotification);
}

void MainComponent::setViolinLevelById(int violinId, float level) {
    for (int i = 0; i < (int)violins_.size(); ++i)
        if (violins_[(size_t)i].violinId == violinId) {
            setViolinLevel(i, level);
            return;
        }
}

void MainComponent::applyLevelsToFaders() {
    for (int i = 0; i < (int)levelSliders_.size(); ++i)
        levelSliders_[(size_t)i]->setValue(level_[(size_t)i].load(), juce::dontSendNotification);
}

void MainComponent::openAudioSettings() {
    auto selector = std::make_unique<juce::AudioDeviceSelectorComponent>(
        deviceManager_, 1, 8, 0, 0, false, false, true, false);
    selector->setSize(500, 400);
    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(selector.release());
    opts.dialogTitle = "Audio device settings";
    opts.dialogBackgroundColour = juce::Colours::darkgrey;
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar = true;
    opts.launchAsync();
}

void MainComponent::refreshInputChannels() {
    const int prev = inputChannelBox_.getSelectedId();
    inputChannelBox_.clear(juce::dontSendNotification);
    if (auto* dev = deviceManager_.getCurrentAudioDevice()) {
        const auto names = dev->getInputChannelNames();
        for (int i = 0; i < names.size(); ++i)
            inputChannelBox_.addItem(juce::String(i + 1) + ": " + names[i], i + 1);
    }
    if (inputChannelBox_.getNumItems() == 0)
        inputChannelBox_.addItem("(no inputs)", 1);
    inputChannelBox_.setSelectedId(prev > 0 && prev <= inputChannelBox_.getNumItems() ? prev : 1,
                                   juce::dontSendNotification);
}

void MainComponent::refreshMidiOutputs() {
    const juce::String prev = midiOutBox_.getText();
    midiOutBox_.clear(juce::dontSendNotification);
    const auto devices = juce::MidiOutput::getAvailableDevices();
    for (int i = 0; i < devices.size(); ++i)
        midiOutBox_.addItem(devices[i].name, i + 1);
    if (midiOutBox_.getNumItems() == 0) {
        midiOutBox_.addItem("(no MIDI outputs)", 1);
        return;
    }
    // Keep the previous selection by name when possible.
    for (int id = 1; id <= midiOutBox_.getNumItems(); ++id)
        if (midiOutBox_.getItemText(id - 1) == prev) {
            midiOutBox_.setSelectedId(id, juce::dontSendNotification);
            return;
        }
}

void MainComponent::openMidiOut() {
    const auto devices = juce::MidiOutput::getAvailableDevices();
    const int  sel     = midiOutBox_.getSelectedId() - 1;
    if (sel >= 0 && sel < devices.size())
        midiOut_.open(devices[sel].identifier);
}

void MainComponent::connectOscOut() {
    const juce::String host = hostEditor_.getText();
    const int          port = portEditor_.getText().getIntValue();
    bool               ok   = !engines_.empty();
    for (auto& e : engines_)
        ok = e.osc->connect(host, port) && ok;
    oscBtn_.setButtonText(ok ? "OSC out connected" : "OSC out failed");
}

void MainComponent::connectOscIn() {
    const int port = oscInPortEditor_.getText().getIntValue();
    oscInBtn_.setButtonText(oscIn_.connect(port) ? "OSC in listening" : "OSC in failed");
}

void MainComponent::applyAdsrFromSliders() {
    currentAdsr_.attack    = adsrSliders_[0].getValue();
    currentAdsr_.decay     = adsrSliders_[1].getValue();
    currentAdsr_.sustain   = adsrSliders_[2].getValue();
    currentAdsr_.release   = adsrSliders_[3].getValue();
    currentAdsr_.brightMin = adsrSliders_[4].getValue();
    currentAdsr_.brightMax = adsrSliders_[5].getValue();
    for (auto& e : engines_)
        if (e.adsr)
            e.adsr->setParams(currentAdsr_);
}

void MainComponent::applyDisplayToggles() {
    for (auto& s : laneStrips_) {
        s->setShowGrid(gridToggle_.getToggleState());
        s->setShowNumbers(numbersToggle_.getToggleState());
        s->setShowNoteNames(namesToggle_.getToggleState());
        s->repaint();
    }
}

void MainComponent::doResync() {
    if (mode_ == Mode::Live && pipeline_) {
        pipeline_->forceResync(0);
    } else if (simArmed_) {
        const int gt = gtIndexAtPerfTime(perfTime_);
        if (simSource_ == SimSource::Event && simFollower_)
            simFollower_->forceResync(std::max(0, gt));
        else if (audioSim_)
            audioSim_->forceResync(std::max(0, gt));
    }
}

// ---------------------------------------------------------------------------
// Per-frame
// ---------------------------------------------------------------------------

int MainComponent::gtIndexAtPerfTime(double perfTimeSec) const {
    int idx = -1;
    for (int i = 0; i < (int)gtOnsetTimes_.size(); ++i) {
        if (gtOnsetTimes_[(size_t)i] <= perfTimeSec)
            idx = i;
        else
            break;
    }
    return idx;
}

juce::String MainComponent::modeSourceSummary() const {
    const juce::String v2  = violins_[(size_t)liveViolin_].label;
    const juce::String bpm = juce::String(bpm_, 0);
    if (mode_ == Mode::Live)
        return "LIVE - " + v2 + " followed from audio input; loops 1/3/4 play from MIDI at " + bpm +
               " BPM.";
    juce::String src = simSource_ == SimSource::Event
                           ? "Event ground-truth onsets"
                       : simSource_ == SimSource::AudioReal
                           ? "real recording through the detector"
                           : "SoundFont synth through the detector";
    return "SIMULATE - " + v2 + " (" + src + "); loops 1/3/4 at " + bpm + " BPM.";
}

void MainComponent::timerCallback() {
    const double nowReal = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const double dt = nowReal - lastTickSec_;
    lastTickSec_ = nowReal;

    const bool simMode = (mode_ == Mode::Simulate);

    // ---- advance the performance + loop clocks ----
    double dPerf = 0.0;
    if (transport_ == Transport::Playing) {
        if (mode_ == Mode::Live && pipeline_) {
            const double now = pipeline_->streamTimeSec();
            dPerf = std::max(0.0, now - liveStreamPrev_);
            liveStreamPrev_ = now;
            perfTime_ += dPerf;
        } else if (mode_ == Mode::Simulate && simArmed_) {
            const bool audioMaster = simPlayer_ && simPlayer_->isPlaying() &&
                                     deviceManager_.getCurrentAudioDevice() != nullptr;
            if (audioMaster) {
                const double now = simPlayer_->positionSec();
                dPerf = std::max(0.0, now - perfTime_);
                perfTime_ = now;
            } else {
                dPerf = dt * speedSlider_.getValue();
                perfTime_ += dPerf;
            }
        }
        loopPhase_ += dPerf * (bpm_ / 120.0);
        perfClock_.set(perfTime_);
        loopClock_.set(loopPhase_);
    } else if (transport_ == Transport::Paused) {
        perfClock_.set(perfTime_);
        loopClock_.set(loopPhase_);
    } else { // Stopped: freeze the loops before t=0 so nothing fires.
        perfClock_.set(0.0);
        loopClock_.set(-1.0);
    }

    // ---- drive the Violin-2 source into its engine ----
    vpcore::FollowerState st;
    auto& v2 = engines_[(size_t)liveViolin_];
    if (transport_ == Transport::Playing) {
        if (mode_ == Mode::Live && pipeline_) {
            for (const auto& ev : pipeline_->drainEvents())
                v2.router->onNoteEvent(ev);
            st = pipeline_->followerState();
        } else if (mode_ == Mode::Simulate && simArmed_) {
            if (simSource_ == SimSource::Event && simFollower_) {
                while (simPos_ < simStream_.size() && simStream_[simPos_].tSec <= perfTime_) {
                    const auto& o = simStream_[simPos_];
                    if (auto ev = simFollower_->onOnset(o.tSec, o.f0Hz, o.f0Conf))
                        v2.router->onNoteEvent(*ev);
                    ++simPos_;
                }
                st = simFollower_->state();
            } else if (audioSim_) {
                for (const auto& ev : audioSim_->advance(perfTime_))
                    v2.router->onNoteEvent(ev);
                st = audioSim_->followerState();
            }
        }
    } else if (mode_ == Mode::Live && pipeline_) {
        pipeline_->drainEvents(); // discard backlog while not playing
        st = pipeline_->followerState();
    }

    // ---- render every engine (Violin 2 + loops) ----
    for (auto& e : engines_)
        e.router->tick();

    if (mode_ == Mode::Simulate && transport_ == Transport::Playing) {
        const double dur = simPlayer_ ? simPlayer_->durationSec() : 0.0;
        if (dur > 0.0 && perfTime_ >= dur)
            stopPlayback();
    }

    const int   followerIndex = st.index;
    const float tempo = (float)st.tempoRatio;
    const float conf  = st.confidence;
    int         gtIndex = -1;
    if (simMode && simArmed_) {
        gtIndex   = gtIndexAtPerfTime(perfTime_);
        eventLine_ = (followerIndex >= 0 && gtIndex >= 0 && followerIndex != gtIndex)
                         ? juce::String("DRIFT - recovering")
                         : juce::String("tracking OK");
    }

    if (!scrubbing_)
        posSlider_.setValue(perfTime_, juce::dontSendNotification);

    {
        const double dur = simPlayer_ ? simPlayer_->durationSec() : 0.0;
        auto mmss = [](double s) {
            const int t = juce::jmax(0, (int)s);
            return juce::String(t / 60) + ":" + juce::String(t % 60).paddedLeft('0', 2);
        };
        timeLabel_.setText(mmss(perfTime_) + " / " + mmss(dur), juce::dontSendNotification);
    }

    // ScoreView playheads (driven by Violin 2 on the reference timeline).
    const auto& liveNotes = liveScore().notes();
    auto scoreTimeOf = [&](int idx) -> double {
        if (idx < 0 || idx >= (int)liveNotes.size())
            return idx < 0 ? 0.0 : liveNotes.back().refTimeSec;
        return liveNotes[(size_t)idx].refTimeSec;
    };
    ScoreView::State vs;
    vs.followerIndex  = followerIndex;
    vs.gtIndex        = gtIndex;
    vs.scoreTimeSec   = scoreTimeOf(followerIndex);
    vs.gtScoreTimeSec = simMode && gtIndex >= 0 ? scoreTimeOf(gtIndex) : -1.0;
    vs.perfTimeSec    = perfTime_;
    vs.tempoRatio     = tempo;
    vs.simMode        = simMode;
    vs.infoLine       = modeSourceSummary();
    vs.eventLine      = simMode ? eventLine_ : juce::String();
    scoreView_.setState(vs);

    // Light lanes: one strip per violin, fed from its own snapshot. The live strip
    // shows the follower cursor.
    for (int i = 0; i < (int)laneStrips_.size(); ++i) {
        laneStrips_[(size_t)i]->setValues(engines_[(size_t)i].sink->snapshot());
        laneStrips_[(size_t)i]->setCursorLane(-1);
    }
    if (!laneStrips_.empty()) {
        int        cursorLane = -1;
        const auto& cues      = liveScore().cuesForNote(followerIndex);
        if (!cues.empty())
            cursorLane = liveScore().lightCues()[(size_t)cues.front()].lightId -
                         violins_[(size_t)liveViolin_].lightLo;
        laneStrips_[(size_t)liveViolin_]->setCursorLane(cursorLane);
    }
    for (auto& s : laneStrips_)
        s->repaint();

    // Status strip.
    const char* tState = transport_ == Transport::Playing ? "playing"
                       : transport_ == Transport::Paused  ? "paused"
                                                          : "idle";
    bool anyOscOut = false;
    for (auto& e : engines_)
        anyOscOut = anyOscOut || e.osc->isConnected();
    juce::String status = (mode_ == Mode::Live ? juce::String("LIVE") : juce::String("SIM"));
    status += juce::String(" ") + tState;
    status += "  |  BPM " + juce::String(bpm_, 0);
    status += "  |  V2 tempo x" + juce::String(tempo, 3) + " conf " + juce::String(conf, 2);
    status += "  |  MIDI " + (midiOut_.isOpen() ? midiOut_.deviceName() : juce::String("off"));
    status += "  |  OSC out " + juce::String(anyOscOut ? "on" : "off") + " / in " +
              juce::String(oscIn_.isConnected() ? "on" : "off");
    statusLabel_.setText(status, juce::dontSendNotification);
}

void MainComponent::changeListenerCallback(juce::ChangeBroadcaster*) {
    refreshInputChannels();
    refreshMidiOutputs();
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

void MainComponent::paint(juce::Graphics& g) { g.fillAll(juce::Colours::black); }

void MainComponent::resized() {
    auto area = getLocalBounds();
    auto status = area.removeFromBottom(24);
    statusLabel_.setBounds(status.reduced(8, 2));

    const int sidebarW = 380;
    auto sidebarArea = area.removeFromRight(sidebarW);
    const int headerH = 205; // pinned: Mode + BPM + Transport (buttons / position / speed)
    header_.setBounds(sidebarArea.removeFromTop(headerH));
    tabs_.setBounds(sidebarArea);

    // Left preview: ScoreView (top) over the stacked light-lane strips.
    auto preview = area;
    scoreView_.setBounds(preview.removeFromTop(juce::roundToInt(preview.getHeight() * 0.5f)));

    int totalWeight = 0;
    for (const auto& v : violins_)
        totalWeight += v.live ? 2 : 1; // the live violin's strip is twice as tall
    if (totalWeight <= 0)
        totalWeight = 1;
    const int n = (int)laneStrips_.size();
    const int H = preview.getHeight();
    for (int i = 0; i < n; ++i) {
        const int weight = violins_[(size_t)i].live ? 2 : 1;
        auto row = (i == n - 1) ? preview : preview.removeFromTop((H * weight) / totalWeight);
        stripLabels_[(size_t)i]->setBounds(row.removeFromLeft(96));
        laneStrips_[(size_t)i]->setBounds(row);
    }

    // The pinned header and each tab page lay out their own children via onResized.
}

// ---------------------------------------------------------------------------
// Persistence
// ---------------------------------------------------------------------------

AppSettings MainComponent::collectSettings() const {
    AppSettings s;
    s.mode           = (mode_ == Mode::Live) ? 1 : 0;
    s.operatedViolin = liveViolin_;
    s.simSource      = (int)simSource_;
    s.simScenario    = simScenarioBox_.getSelectedId();
    s.adsr           = currentAdsr_;
    s.oscHost        = hostEditor_.getText();
    s.oscPort        = portEditor_.getText().getIntValue();
    s.inputChannel   = inputChannelBox_.getSelectedId();
    s.showGrid       = gridToggle_.getToggleState();
    s.showNumbers    = numbersToggle_.getToggleState();
    s.showNames      = namesToggle_.getToggleState();
    s.speed          = speedSlider_.getValue();
    s.followPlayhead = followToggle_.getToggleState();
    s.zoomSpanSec    = scoreView_.viewSpan();
    s.bpm            = bpm_;
    s.oscInPort      = oscInPortEditor_.getText().getIntValue();
    s.midiOutDevice  = midiOutBox_.getText();
    for (int i = 0; i < (int)violins_.size(); ++i)
        s.levels.push_back(level_[(size_t)i].load());
    s.globalTempo    = warpS_[0].getValue();
    s.driftAmount    = warpS_[1].getValue();
    s.driftPeriodSec = warpS_[2].getValue();
    s.phasingRatio   = warpS_[3].getValue();
    s.dropProb       = advS_[0].getValue();
    s.insertProb     = advS_[1].getValue();
    s.pitchErrorProb = advS_[2].getValue();
    s.jitterSec      = advS_[3].getValue();
    s.seed           = (int)advS_[4].getValue();
    s.toneHarmonics  = (int)toneS_[0].getValue();
    s.vibratoHz      = toneS_[1].getValue();
    s.vibratoCents   = toneS_[2].getValue();
    s.noiseLevel     = toneS_[3].getValue();
    s.toneAttack     = toneS_[4].getValue();
    s.toneRelease    = toneS_[5].getValue();
    return s;
}

void MainComponent::applySettings(const AppSettings& s) {
    simSource_ = (SimSource)juce::jlimit(0, 2, s.simSource);
    simSourceBox_.setSelectedId((int)simSource_ + 1, juce::dontSendNotification);
    simScenarioBox_.setSelectedId(s.simScenario > 0 ? s.simScenario : 2, juce::dontSendNotification);

    const double warpVals[kNumWarp] = {s.globalTempo, s.driftAmount, s.driftPeriodSec,
                                       s.phasingRatio};
    for (int i = 0; i < kNumWarp; ++i)
        warpS_[i].setValue(warpVals[i], juce::dontSendNotification);
    const double advVals[kNumAdv] = {s.dropProb, s.insertProb, s.pitchErrorProb, s.jitterSec,
                                     (double)s.seed};
    for (int i = 0; i < kNumAdv; ++i)
        advS_[i].setValue(advVals[i], juce::dontSendNotification);
    const double toneVals[kNumTone] = {(double)s.toneHarmonics, s.vibratoHz, s.vibratoCents,
                                       s.noiseLevel, s.toneAttack, s.toneRelease};
    for (int i = 0; i < kNumTone; ++i)
        toneS_[i].setValue(toneVals[i], juce::dontSendNotification);

    currentAdsr_ = s.adsr;
    const double vals[kNumAdsr] = {currentAdsr_.attack,    currentAdsr_.decay,
                                   currentAdsr_.sustain,   currentAdsr_.release,
                                   currentAdsr_.brightMin, currentAdsr_.brightMax};
    for (int i = 0; i < kNumAdsr; ++i)
        adsrSliders_[i].setValue(vals[i], juce::dontSendNotification);

    bpm_ = juce::jlimit(40.0, 240.0, s.bpm);
    bpmSlider_.setValue(bpm_, juce::dontSendNotification);
    for (int i = 0; i < (int)violins_.size(); ++i)
        setViolinLevel(i, i < (int)s.levels.size() ? (float)s.levels[(size_t)i] : 1.0f);

    hostEditor_.setText(s.oscHost, false);
    portEditor_.setText(juce::String(s.oscPort), false);
    oscInPortEditor_.setText(juce::String(s.oscInPort > 0 ? s.oscInPort : 9000), false);
    if (s.inputChannel > 0 && s.inputChannel <= inputChannelBox_.getNumItems())
        inputChannelBox_.setSelectedId(s.inputChannel, juce::dontSendNotification);
    if (s.midiOutDevice.isNotEmpty()) {
        for (int id = 1; id <= midiOutBox_.getNumItems(); ++id)
            if (midiOutBox_.getItemText(id - 1) == s.midiOutDevice) {
                midiOutBox_.setSelectedId(id, juce::dontSendNotification);
                openMidiOut();
                break;
            }
    }

    gridToggle_.setToggleState(s.showGrid, juce::dontSendNotification);
    numbersToggle_.setToggleState(s.showNumbers, juce::dontSendNotification);
    namesToggle_.setToggleState(s.showNames, juce::dontSendNotification);
    applyDisplayToggles();

    speedSlider_.setValue(s.speed, juce::dontSendNotification);
    setSpeed(s.speed);

    followToggle_.setToggleState(s.followPlayhead, juce::dontSendNotification);
    scoreView_.setViewSpan(s.zoomSpanSec);
    scoreView_.setFollow(s.followPlayhead);

    applyLaneLayout();
    simArmed_ = false; // force a rebuild on next play with the restored settings

    if (s.mode == 1) {
        modeBox_.setSelectedId(2, juce::dontSendNotification);
        setMode(Mode::Live);
    } else {
        modeBox_.setSelectedId(1, juce::dontSendNotification);
        setMode(Mode::Simulate);
    }
    simDesc_.setText(modeSourceSummary(), juce::dontSendNotification);
}

void MainComponent::savePresetDialog() {
    chooser_ = std::make_unique<juce::FileChooser>("Save settings preset", juce::File(), "*.json");
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode |
                              juce::FileBrowserComponent::canSelectFiles,
                          [this](const juce::FileChooser& fc) {
                              auto f = fc.getResult();
                              if (f != juce::File())
                                  collectSettings().save(f.withFileExtension("json"));
                          });
}

void MainComponent::loadPresetDialog() {
    chooser_ = std::make_unique<juce::FileChooser>("Load settings preset", juce::File(), "*.json");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode |
                              juce::FileBrowserComponent::canSelectFiles,
                          [this](const juce::FileChooser& fc) {
                              auto f = fc.getResult();
                              if (f.existsAsFile())
                                  applySettings(AppSettings::load(f));
                          });
}

} // namespace vplight
