// AppSettings: all persistent UI state for the shell, serialised to JSON via JUCE's
// built-in juce::var / juce::JSON (juce_core). We use JUCE's JSON rather than the
// nlohmann/json that vpcore vendors, because that is a PRIVATE dependency of vpcore
// and not on vplight's include path; the on-disk format is the same JSON either way.
//
// The session is auto-restored from defaultFile() on launch and auto-saved on exit;
// named presets use the same (de)serialisation through save()/load().
#pragma once

#include "vpcore/Types.h"

#include <juce_core/juce_core.h>

#include <vector>

namespace vplight {

struct AppSettings {
    int                mode           = 0;  // 0 = Simulate, 1 = Live
    int                operatedViolin = -1; // -1 = unset (keep the default live violin)
    int                simSource      = 0; // 0 Event, 1 AudioReal, 2 AudioSynth
    int                simScenario    = 2; // combobox id: 1 clean, 2 phasing, 3 phasing+slips
    vpcore::AdsrParams adsr;
    juce::String       oscHost        = "127.0.0.1";
    int                oscPort        = 8000;
    int                inputChannel   = 1; // combobox id (1-based)
    bool               showGrid       = false;
    bool               showNumbers    = false;
    bool               showNames      = false;
    double             speed          = 1.0;
    bool               followPlayhead = true;
    double             zoomSpanSec     = 8.5;

    // Playback / output (the Violin-2-centric refactor).
    double              bpm           = 140.0; // loops 1/3/4 playback tempo
    int                 oscInPort     = 9000;  // OSC control input port
    juce::String        midiOutDevice;         // selected MIDI output device name
    std::vector<double> levels;                // per-violin level [0,1], in load order

    // Per-violin simulate parameters (default = the "phasing ramp" preset).
    double globalTempo    = 1.04;
    double driftAmount    = 0.03;
    double driftPeriodSec = 12.0;
    double phasingRatio   = 0.18;
    double dropProb       = 0.0;
    double insertProb     = 0.0;
    double pitchErrorProb = 0.0;
    double jitterSec      = 0.0;
    int    seed           = 1234;
    int    toneHarmonics  = 4;
    double vibratoHz      = 5.0;
    double vibratoCents   = 0.0;
    double noiseLevel     = 0.0;
    double toneAttack     = 0.005;
    double toneRelease    = 0.04;

    juce::var toVar() const {
        auto* o = new juce::DynamicObject();
        o->setProperty("mode", mode);
        o->setProperty("operatedViolin", operatedViolin);
        o->setProperty("simSource", simSource);
        o->setProperty("simScenario", simScenario);
        o->setProperty("adsrAttack", adsr.attack);
        o->setProperty("adsrDecay", adsr.decay);
        o->setProperty("adsrSustain", adsr.sustain);
        o->setProperty("adsrRelease", adsr.release);
        o->setProperty("adsrBrightMin", adsr.brightMin);
        o->setProperty("adsrBrightMax", adsr.brightMax);
        o->setProperty("oscHost", oscHost);
        o->setProperty("oscPort", oscPort);
        o->setProperty("inputChannel", inputChannel);
        o->setProperty("showGrid", showGrid);
        o->setProperty("showNumbers", showNumbers);
        o->setProperty("showNames", showNames);
        o->setProperty("speed", speed);
        o->setProperty("followPlayhead", followPlayhead);
        o->setProperty("zoomSpanSec", zoomSpanSec);
        o->setProperty("bpm", bpm);
        o->setProperty("oscInPort", oscInPort);
        o->setProperty("midiOutDevice", midiOutDevice);
        juce::Array<juce::var> lv;
        for (double d : levels)
            lv.add(d);
        o->setProperty("levels", lv);
        o->setProperty("globalTempo", globalTempo);
        o->setProperty("driftAmount", driftAmount);
        o->setProperty("driftPeriodSec", driftPeriodSec);
        o->setProperty("phasingRatio", phasingRatio);
        o->setProperty("dropProb", dropProb);
        o->setProperty("insertProb", insertProb);
        o->setProperty("pitchErrorProb", pitchErrorProb);
        o->setProperty("jitterSec", jitterSec);
        o->setProperty("seed", seed);
        o->setProperty("toneHarmonics", toneHarmonics);
        o->setProperty("vibratoHz", vibratoHz);
        o->setProperty("vibratoCents", vibratoCents);
        o->setProperty("noiseLevel", noiseLevel);
        o->setProperty("toneAttack", toneAttack);
        o->setProperty("toneRelease", toneRelease);
        return juce::var(o);
    }

    static AppSettings fromVar(const juce::var& v) {
        AppSettings s;
        auto* o = v.getDynamicObject();
        if (o == nullptr)
            return s;
        auto getD = [&](const char* k, double d) {
            return o->hasProperty(k) ? static_cast<double>(o->getProperty(k)) : d;
        };
        auto getI = [&](const char* k, int d) {
            return o->hasProperty(k) ? static_cast<int>(o->getProperty(k)) : d;
        };
        auto getB = [&](const char* k, bool d) {
            return o->hasProperty(k) ? static_cast<bool>(o->getProperty(k)) : d;
        };
        s.mode           = getI("mode", s.mode);
        s.operatedViolin = getI("operatedViolin", s.operatedViolin);
        s.simSource      = getI("simSource", s.simSource);
        s.simScenario    = getI("simScenario", s.simScenario);
        s.adsr.attack    = getD("adsrAttack", s.adsr.attack);
        s.adsr.decay     = getD("adsrDecay", s.adsr.decay);
        s.adsr.sustain   = getD("adsrSustain", s.adsr.sustain);
        s.adsr.release   = getD("adsrRelease", s.adsr.release);
        s.adsr.brightMin = getD("adsrBrightMin", s.adsr.brightMin);
        s.adsr.brightMax = getD("adsrBrightMax", s.adsr.brightMax);
        if (o->hasProperty("oscHost"))
            s.oscHost = o->getProperty("oscHost").toString();
        s.oscPort        = getI("oscPort", s.oscPort);
        s.inputChannel   = getI("inputChannel", s.inputChannel);
        s.showGrid       = getB("showGrid", s.showGrid);
        s.showNumbers    = getB("showNumbers", s.showNumbers);
        s.showNames      = getB("showNames", s.showNames);
        s.speed          = getD("speed", s.speed);
        s.followPlayhead = getB("followPlayhead", s.followPlayhead);
        s.zoomSpanSec    = getD("zoomSpanSec", s.zoomSpanSec);
        s.bpm            = getD("bpm", s.bpm);
        s.oscInPort      = getI("oscInPort", s.oscInPort);
        if (o->hasProperty("midiOutDevice"))
            s.midiOutDevice = o->getProperty("midiOutDevice").toString();
        if (auto* arr = o->getProperty("levels").getArray())
            for (const auto& e : *arr)
                s.levels.push_back(static_cast<double>(e));
        s.globalTempo    = getD("globalTempo", s.globalTempo);
        s.driftAmount    = getD("driftAmount", s.driftAmount);
        s.driftPeriodSec = getD("driftPeriodSec", s.driftPeriodSec);
        s.phasingRatio   = getD("phasingRatio", s.phasingRatio);
        s.dropProb       = getD("dropProb", s.dropProb);
        s.insertProb     = getD("insertProb", s.insertProb);
        s.pitchErrorProb = getD("pitchErrorProb", s.pitchErrorProb);
        s.jitterSec      = getD("jitterSec", s.jitterSec);
        s.seed           = getI("seed", s.seed);
        s.toneHarmonics  = getI("toneHarmonics", s.toneHarmonics);
        s.vibratoHz      = getD("vibratoHz", s.vibratoHz);
        s.vibratoCents   = getD("vibratoCents", s.vibratoCents);
        s.noiseLevel     = getD("noiseLevel", s.noiseLevel);
        s.toneAttack     = getD("toneAttack", s.toneAttack);
        s.toneRelease    = getD("toneRelease", s.toneRelease);
        return s;
    }

    bool save(const juce::File& f) const {
        f.getParentDirectory().createDirectory();
        return f.replaceWithText(juce::JSON::toString(toVar()));
    }

    static AppSettings load(const juce::File& f) {
        if (!f.existsAsFile())
            return {};
        return fromVar(juce::JSON::parse(f.loadFileAsString()));
    }

    static juce::File defaultFile() {
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("vplight")
            .getChildFile("settings.json");
    }
};

} // namespace vplight
