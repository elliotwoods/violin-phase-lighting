#include "MainComponent.h"

#include "vpcore/Manifest.h"
#include "vpcore/synth/SyntheticGenerator.h"
#include "vpcore/synth/WarpModel.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <cmath>

namespace vplight {
namespace {

// Loads the live (Solo) violin Score from the manifest, searching a few likely
// locations. Falls back to a synthetic repeating pattern so the app always runs.
std::unique_ptr<vpcore::Score> loadLiveScore() {
    const char* candidates[] = {"data/manifest.json", "../data/manifest.json",
                                "../../data/manifest.json"};
    for (const char* path : candidates) {
        juce::File f = juce::File::getCurrentWorkingDirectory().getChildFile(path);
        if (!f.existsAsFile())
            continue;
        try {
            vpcore::Manifest m = vpcore::Manifest::loadFromJson(f.getFullPathName().toStdString());
            const vpcore::ViolinEntry* live = nullptr;
            for (const auto& e : m.violins)
                if (e.role == vpcore::ViolinRole::SoloLive) {
                    live = &e;
                    break;
                }
            if (!live && !m.violins.empty())
                live = &m.violins.front();
            if (live)
                return std::make_unique<vpcore::Score>(vpcore::Score::build(*live, m));
        } catch (const std::exception&) {
            // fall through to synthetic
        }
    }
    // Synthetic fallback.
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
    return std::make_unique<vpcore::Score>(vpcore::Score::fromLists(notes, cues, 0.015));
}

} // namespace

MainComponent::MainComponent() {
    score_ = loadLiveScore();

    // Derive the lane layout from the score's light ids (default to 48..71).
    int lo = 48, hi = 71;
    if (!score_->lightCues().empty()) {
        lo = score_->lightCues().front().lightId;
        hi = lo;
        for (const auto& c : score_->lightCues()) {
            lo = std::min(lo, c.lightId);
            hi = std::max(hi, c.lightId);
        }
    }
    baseNote_ = lo;
    numLanes_ = std::max(1, hi - lo + 1);
    viz_.setLayout(baseNote_, numLanes_);
    addAndMakeVisible(viz_);

    sink_.setDownstream(&osc_);
    rebuildRouter();

    auto setupButton = [this](juce::TextButton& b, std::function<void()> fn) {
        addAndMakeVisible(b);
        b.onClick = std::move(fn);
    };
    setupButton(liveBtn_, [this] { setMode(Mode::Live); });
    setupButton(simBtn_, [this] { startSimulation(false); });
    setupButton(simSlipBtn_, [this] { startSimulation(true); });
    setupButton(audioBtn_, [this] { openAudioSettings(); });
    setupButton(oscBtn_, [this] { connectOsc(); });
    setupButton(resyncBtn_, [this] {
        if (mode_ == Mode::Live && pipeline_)
            pipeline_->forceResync(0);
        else if (simFollower_ && simPos_ < simStream_.size())
            simFollower_->forceResync(std::max(0, simStream_[simPos_].trueIndex));
    });

    addAndMakeVisible(hostEditor_);
    hostEditor_.setText("127.0.0.1");
    addAndMakeVisible(portEditor_);
    portEditor_.setText("8000");

    auto setupLabel = [this](juce::Label& l) {
        addAndMakeVisible(l);
        l.setColour(juce::Label::textColourId, juce::Colours::white);
    };
    setupLabel(statusLabel_);
    setupLabel(tempoLabel_);
    setupLabel(confLabel_);
    statusLabel_.setText("Mode: Simulate (idle)", juce::dontSendNotification);

    deviceManager_.initialiseWithDefaultDevices(2, 2);

    setSize(1100, 600);
    lastTickSec_ = juce::Time::getMillisecondCounterHiRes() * 0.001;
    startTimerHz(60);
}

MainComponent::~MainComponent() {
    stopTimer();
    if (pipeline_)
        deviceManager_.removeAudioCallback(pipeline_.get());
}

void MainComponent::rebuildRouter() {
    adsr_ = vpcore::AdsrEngine{}; // reset envelopes
    router_ = std::make_unique<vpcore::CueRouter>(*score_, adsr_, sink_, clock_, 60.0);
}

void MainComponent::setMode(Mode m) {
    mode_ = m;
    simRunning_ = false;
    if (m == Mode::Live) {
        rebuildRouter();
        if (!pipeline_)
            pipeline_ = std::make_unique<AudioPipeline>(*score_);
        deviceManager_.addAudioCallback(pipeline_.get());
        statusLabel_.setText("Mode: Live (listening)", juce::dontSendNotification);
    } else {
        if (pipeline_)
            deviceManager_.removeAudioCallback(pipeline_.get());
        statusLabel_.setText("Mode: Simulate (idle)", juce::dontSendNotification);
    }
}

void MainComponent::startSimulation(bool withPerturbations) {
    setMode(Mode::Simulate);
    rebuildRouter();

    const double dur = score_->notes().empty() ? 1.0 : score_->notes().back().refTimeSec + 1.0;
    vpcore::WarpParams wp;
    wp.globalTempo    = 1.05;
    wp.driftAmount    = 0.04;
    wp.driftPeriodSec = 10.0;
    wp.phasing        = {{dur * 0.3, dur * 0.45, 0.18}}; // a phasing ramp
    vpcore::WarpModel model(wp, dur);

    simStream_ = vpcore::buildOnsetStream(score_->notes(), model.groundTruth());
    if (withPerturbations) {
        vpcore::AdversaryParams ap;
        ap.dropProb       = 0.04;
        ap.insertProb     = 0.04;
        ap.pitchErrorProb = 0.03;
        ap.jitterSec      = 0.006;
        ap.seed           = 1234;
        simStream_ = vpcore::perturb(simStream_, ap);
    }
    simFollower_ = std::make_unique<vpcore::LiveFollower>(*score_);
    simPos_     = 0;
    simTime_    = 0.0;
    simRunning_ = true;
    statusLabel_.setText(juce::String("Mode: Simulate (") +
                             (withPerturbations ? "phasing+slips" : "clean") + ")",
                         juce::dontSendNotification);
}

void MainComponent::openAudioSettings() {
    auto selector = std::make_unique<juce::AudioDeviceSelectorComponent>(
        deviceManager_, 1, 4, 0, 0, false, false, true, false);
    selector->setSize(450, 350);
    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(selector.release());
    opts.dialogTitle = "Audio settings";
    opts.dialogBackgroundColour = juce::Colours::darkgrey;
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar = true;
    opts.launchAsync();
}

void MainComponent::connectOsc() {
    const int port = portEditor_.getText().getIntValue();
    if (osc_.connect(hostEditor_.getText(), port))
        oscBtn_.setButtonText("OSC connected");
    else
        oscBtn_.setButtonText("OSC failed");
}

int MainComponent::cursorLaneForIndex(int index) const {
    const auto& cues = score_->cuesForNote(index);
    if (cues.empty())
        return -1;
    return score_->lightCues()[static_cast<std::size_t>(cues.front())].lightId - baseNote_;
}

void MainComponent::timerCallback() {
    const double nowReal = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const double dt = nowReal - lastTickSec_;
    lastTickSec_ = nowReal;

    int cursorIndex = -1;
    float tempo = 1.0f, conf = 0.0f;

    if (mode_ == Mode::Live && pipeline_) {
        clock_.set(pipeline_->streamTimeSec());
        for (const auto& ev : pipeline_->drainEvents())
            router_->onNoteEvent(ev);
        router_->tick();
        const auto st = pipeline_->followerState();
        cursorIndex = st.index;
        tempo = static_cast<float>(st.tempoRatio);
        conf  = st.confidence;
    } else if (mode_ == Mode::Simulate && simRunning_) {
        simTime_ += dt; // play out in real time
        clock_.set(simTime_);
        while (simPos_ < simStream_.size() && simStream_[simPos_].tSec <= simTime_) {
            const auto& o = simStream_[simPos_];
            if (auto ev = simFollower_->onOnset(o.tSec, o.f0Hz, o.f0Conf))
                router_->onNoteEvent(*ev);
            ++simPos_;
        }
        router_->tick();
        const auto st = simFollower_->state();
        cursorIndex = st.index;
        tempo = static_cast<float>(st.tempoRatio);
        conf  = st.confidence;
        if (simPos_ >= simStream_.size())
            simRunning_ = false;
    } else {
        router_->tick();
    }

    viz_.setValues(sink_.snapshot());
    viz_.setCursorLane(cursorLaneForIndex(cursorIndex));
    viz_.repaint();
    tempoLabel_.setText("tempo x" + juce::String(tempo, 3), juce::dontSendNotification);
    confLabel_.setText("confidence " + juce::String(conf, 2), juce::dontSendNotification);
}

void MainComponent::paint(juce::Graphics& g) { g.fillAll(juce::Colours::black); }

void MainComponent::resized() {
    auto area = getLocalBounds();
    auto top = area.removeFromTop(36);
    auto place = [&top](juce::Component& c, int w) { c.setBounds(top.removeFromLeft(w).reduced(2)); };
    place(liveBtn_, 70);
    place(simBtn_, 130);
    place(simSlipBtn_, 170);
    place(resyncBtn_, 80);
    place(audioBtn_, 110);
    top.removeFromLeft(10);
    place(hostEditor_, 110);
    place(portEditor_, 60);
    place(oscBtn_, 120);

    auto bottom = area.removeFromBottom(26);
    auto pb = [&bottom](juce::Component& c, int w) { c.setBounds(bottom.removeFromLeft(w).reduced(2)); };
    pb(statusLabel_, 300);
    pb(tempoLabel_, 150);
    pb(confLabel_, 200);

    viz_.setBounds(area);
}

} // namespace vplight
