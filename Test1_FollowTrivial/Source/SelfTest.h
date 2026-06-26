// Headless self-test for the follow chain. Runs the same vpcore code the app uses
// (detectors -> AudioSimRunner -> LiveFollower) over staged inputs and writes a
// metrics + PASS/FAIL report to a file, then the caller quits. This is the
// measurement channel for environments where the console doctest exe cannot run;
// tests/test_follow_chain.cpp is the doctest equivalent for CI.
//
// Triggered by:  Test1_FollowTrivial.exe --selftest <outfile>
#pragma once

#include "AudioSimRunner.h"
#include "FollowTuning.h"
#include "PlayheadSmoother.h"
#include "VelocityPlayhead.h"
#include "TimeAxis.h"

#include "DtwFollower.h"

#include "vpcore/AudioFile.h"
#include "vpcore/IPitchOnsetDetector.h"
#include "vpcore/LiveFollower.h"
#include "vpcore/Manifest.h"
#include "vpcore/MidiFile.h"
#include "vpcore/Score.h"
#include "vpcore/SymbolicAligner.h"
#include "vpcore/synth/Scenario.h"
#include "vpcore/synth/SyntheticGenerator.h"

#include <juce_core/juce_core.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace vplight {
namespace selftest {

inline juce::File findManifest() {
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

inline int nearestNoteIndex(const std::vector<vpcore::Note>& notes, double t) {
    if (notes.empty())
        return -1;
    int    best = 0;
    double bd   = std::abs(notes[0].refTimeSec - t);
    for (int i = 1; i < (int)notes.size(); ++i) {
        const double d = std::abs(notes[(size_t)i].refTimeSec - t);
        if (d < bd) {
            bd   = d;
            best = i;
        }
    }
    return best;
}

inline double median(std::vector<double> v) {
    if (v.empty())
        return 0.0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}


struct Metrics {
    int    notes         = 0;
    int    notesInWindow = 0;
    int    onsets        = 0;
    int    events        = 0;
    int    distinctIdx   = 0;
    int    minIdx        = -1;
    int    maxIdx        = -1;
    int    missingIdx    = 0;   // indices in [minIdx,maxIdx] never committed (0 = no skips)
    double coverage      = 0.0; // distinct committed indices / notes in the window
    double correctness   = 0.0; // committed index == nearest note by time
    double within1       = 0.0; // committed index within 1 of nearest note by time
    double medTimeErrSec = 0.0;
};

// Builds a Score directly from a note-MIDI file (+ a light-MIDI file for cues),
// bypassing the manifest so we can follow against an arbitrary transcription.
inline vpcore::Score buildScoreFromMidi(const juce::String& noteMidiAbs,
                                        const juce::String& lightMidiAbs) {
    std::vector<vpcore::Note>     notes;
    std::vector<vpcore::LightCue> cues;
    for (const auto& n : vpcore::readMidiFile(noteMidiAbs.toStdString()).notes)
        notes.push_back(vpcore::Note{n.tSec, n.noteNumber, n.durationSec});
    if (lightMidiAbs.isNotEmpty()) {
        try {
            for (const auto& c : vpcore::readMidiFile(lightMidiAbs.toStdString()).notes)
                cues.push_back(vpcore::LightCue{c.tSec, c.noteNumber, c.velocity, c.durationSec});
        } catch (...) {
        }
    }
    return vpcore::Score::fromLists(std::move(notes), std::move(cues), 0.015);
}

inline Metrics metricsFromEvents(const vpcore::Score& score,
                                 const std::vector<vpcore::NoteEvent>& events, int onsets,
                                 double dur) {
    Metrics m;
    m.notes  = (int)score.notes().size();
    m.onsets = onsets;
    m.events = (int)events.size();
    for (const auto& n : score.notes())
        if (n.refTimeSec <= dur)
            ++m.notesInWindow;

    std::set<int>       idxs;
    std::vector<double> errs;
    int                 correct = 0, near1 = 0;
    for (const auto& e : events) {
        idxs.insert(e.index);
        m.maxIdx          = std::max(m.maxIdx, e.index);
        const int nearest = nearestNoteIndex(score.notes(), e.tSec);
        if (e.index == nearest)
            ++correct;
        if (std::abs(e.index - nearest) <= 1)
            ++near1;
        if (e.index >= 0 && e.index < (int)score.notes().size())
            errs.push_back(std::abs(score.notes()[(size_t)e.index].refTimeSec - e.tSec));
    }
    m.distinctIdx = (int)idxs.size();
    if (!idxs.empty()) {
        m.minIdx = *idxs.begin();
        for (int i = m.minIdx; i <= m.maxIdx; ++i)
            if (idxs.find(i) == idxs.end())
                ++m.missingIdx;
    }
    m.coverage      = m.notesInWindow > 0 ? (double)m.distinctIdx / m.notesInWindow : 0.0;
    m.correctness   = m.events > 0 ? (double)correct / m.events : 0.0;
    m.within1       = m.events > 0 ? (double)near1 / m.events : 0.0;
    m.medTimeErrSec = median(errs);
    return m;
}

// Streams the audio through the detector->follower the way the app does (small time
// steps, so the onset/frame pairing window stays aligned on long files). Uses the
// shared tunedFollower()/pitchConfigForScore() from FollowTuning.h.
inline Metrics evalPath(const vpcore::Score& score, const std::vector<float>& audioFull, double rate,
                        DetectorKind kind, double maxSeconds = 0.0,
                        vpcore::FollowerConfig cfg = tunedFollower()) {
    std::vector<float> audio = audioFull;
    if (maxSeconds > 0.0 && rate > 0.0 && (double)audio.size() / rate > maxSeconds)
        audio.resize((size_t)(maxSeconds * rate));

    AudioSimRunner r;
    r.prepare(score, audio, rate, cfg, kind, pitchConfigForScore(score));
    const double dur = rate > 0.0 ? (double)audio.size() / rate : 0.0;

    std::vector<vpcore::NoteEvent> events;
    for (double t = 0.1; t <= dur + 1.0; t += 0.1) {
        for (const auto& e : r.advance(t))
            events.push_back(e);
    }
    return metricsFromEvents(score, events, (int)r.detectedOnsetTimes().size(), dur);
}

// DTW-align follow path (DtwFollower): align the recording to a score-derived
// reference once, then step the index through the monotone warp during playback.
// DTW must align the WHOLE recording to the WHOLE score-derived reference (it is an
// offline, global alignment) - capping the audio would squash the full reference into
// the slice. We align/advance the full file; metrics are over the whole piece.
inline Metrics evalDtw(const vpcore::Score& score, const std::vector<float>& audio, double rate) {
    const double dur = rate > 0.0 ? (double)audio.size() / rate : 0.0;
    DtwFollower dtw;
    std::vector<vpcore::NoteEvent> events;
    if (dtw.prepare(score, audio, rate, pitchConfigForScore(score)))
        for (double t = 0.1; t <= dur; t += 0.1)
            for (const auto& e : dtw.advance(t))
                events.push_back(e);
    return metricsFromEvents(score, events, (int)events.size(), dur);
}

// Ground-truth-free DTW alignment check: at each detected onset, does the pitch the
// detector actually hears match the pitch of the note the DTW warp predicts there?
// High agreement => the warp is genuinely aligned (valid even when the recording is at
// a different tempo, since it compares pitch, not absolute time). Returns the agreeing
// fraction; sets nOnsets to the number of voiced onsets compared.
inline double dtwPitchAgree(const vpcore::Score& score, const std::vector<float>& audio,
                            double rate, int& nOnsets) {
    nOnsets = 0;
    DtwFollower dtw;
    if (!dtw.prepare(score, audio, rate, pitchConfigForScore(score)))
        return 0.0;
    vpcore::PitchOnsetConfig pc = pitchConfigForScore(score);
    pc.sampleRate               = rate;
    auto det                    = vpcore::makeQDetector(pc);

    std::vector<vpcore::Frame> recent;
    const int                  chunk = std::max(1, (int)(rate * 0.1));
    int                        agree = 0, total = 0;
    const auto&                notes = score.notes();
    for (size_t off = 0; off < audio.size();) {
        const int n = (int)std::min((size_t)chunk, audio.size() - off);
        det->feed(audio.data() + off, n);
        off += (size_t)n;
        for (auto& f : det->drainFrames())
            recent.push_back(f);
        if (recent.size() > 8192)
            recent.erase(recent.begin(), recent.begin() + (recent.size() - 8192));
        for (const auto& on : det->drainOnsets()) {
            float bestConf = 0.0f, f0 = 0.0f;
            pairOnsetPitch(recent, on.tSec, f0, bestConf);
            if (f0 <= 0.0f)
                continue;
            const int midi = (int)std::lround(69.0 + 12.0 * std::log2(f0 / 440.0));
            const int idx  = dtw.indexAt(on.tSec);
            if (idx < 0 || idx >= (int)notes.size())
                continue;
            ++total;
            if (std::abs(midi - notes[(size_t)idx].pitchMidi) <= 1)
                ++agree;
        }
    }
    nOnsets = total;
    return total > 0 ? (double)agree / total : 0.0;
}

// Detected (onsetTime, midi) pairs from the Q detector - the independent pitch
// observations used to score a candidate alignment.
inline std::vector<std::pair<double, int>> detectedPitches(const vpcore::Score& score,
                                                           const std::vector<float>& audio,
                                                           double rate) {
    vpcore::PitchOnsetConfig pc = pitchConfigForScore(score);
    pc.sampleRate               = rate;
    auto                       det = vpcore::makeQDetector(pc);
    std::vector<vpcore::Frame> recent;
    std::vector<std::pair<double, int>> out;
    const int                  chunk = std::max(1, (int)(rate * 0.1));
    for (size_t off = 0; off < audio.size();) {
        const int n = (int)std::min((size_t)chunk, audio.size() - off);
        det->feed(audio.data() + off, n);
        off += (size_t)n;
        for (auto& f : det->drainFrames())
            recent.push_back(f);
        if (recent.size() > 8192)
            recent.erase(recent.begin(), recent.begin() + (recent.size() - 8192));
        for (const auto& on : det->drainOnsets()) {
            float bestConf = 0.0f, f0 = 0.0f;
            pairOnsetPitch(recent, on.tSec, f0, bestConf);
            if (f0 > 0.0f)
                out.push_back({on.tSec, (int)std::lround(69.0 + 12.0 * std::log2(f0 / 440.0))});
        }
    }
    return out;
}

// Fraction of detected pitches that match the warp-predicted note's pitch (+/-1).
// Also reports octave-invariant (pitch-class) agreement to diagnose octave errors.
inline double agreeFor(const vpcore::Score& score, const vpcore::WarpPath& warp,
                       const std::vector<std::pair<double, int>>& obs, double* pcAgreeOut = nullptr) {
    const auto& n = score.notes();
    auto idxAt = [&](double refT) {
        int lo = 0, hi = (int)n.size();
        while (lo < hi) {
            const int mid = (lo + hi) / 2;
            if (n[(size_t)mid].refTimeSec <= refT)
                lo = mid + 1;
            else
                hi = mid;
        }
        return lo - 1;
    };
    int agree = 0, pcAgree = 0, total = 0;
    for (const auto& o : obs) {
        const int idx = idxAt(warp.perfToRef(o.first));
        if (idx < 0 || idx >= (int)n.size())
            continue;
        ++total;
        const int d = std::abs(o.second - n[(size_t)idx].pitchMidi);
        if (d <= 1)
            ++agree;
        const int pc = ((d % 12) + 12) % 12; // octave-invariant distance
        if (pc <= 1 || pc >= 11)
            ++pcAgree;
    }
    if (pcAgreeOut)
        *pcAgreeOut = total > 0 ? (double)pcAgree / total : 0.0;
    return total > 0 ? (double)agree / total : 0.0;
}

// Offset-robust real-time-follower check: run Q over the recording and look at
// (eventTime - committedNote.refTime) for each commit. If the follower is locked, this
// "offset" is ~constant (a lead-in shift / slow tempo drift); if it drifts or jumps,
// the spread explodes. Reports the median offset and the interquartile range (spread).
inline void qOffsetSpread(const vpcore::Score& score, const std::vector<float>& audioFull,
                          double rate, double maxSeconds, double& medOffset, double& iqr,
                          int& nEvents) {
    std::vector<float> audio = audioFull;
    if (maxSeconds > 0.0 && rate > 0.0 && (double)audio.size() / rate > maxSeconds)
        audio.resize((size_t)(maxSeconds * rate));
    AudioSimRunner r;
    r.prepare(score, audio, rate, tunedFollower(), DetectorKind::Q, pitchConfigForScore(score));
    const double dur = rate > 0.0 ? (double)audio.size() / rate : 0.0;
    std::vector<vpcore::NoteEvent> ev;
    for (double t = 0.1; t <= dur + 0.5; t += 0.1)
        for (const auto& e : r.advance(t))
            ev.push_back(e);
    std::vector<double> off;
    for (const auto& e : ev)
        if (e.index >= 0 && e.index < (int)score.notes().size())
            off.push_back(e.tSec - score.notes()[(size_t)e.index].refTimeSec);
    nEvents = (int)off.size();
    if (off.empty()) {
        medOffset = 0;
        iqr       = 1e9;
        return;
    }
    std::sort(off.begin(), off.end());
    medOffset = off[off.size() / 2];
    iqr       = off[(size_t)(off.size() * 3 / 4)] - off[(size_t)(off.size() / 4)];
}

// ---- group-2 playhead smoothness investigation -------------------------------------
// Committed (perfTime, noteIndex) stream from the Q follower over the (scaled) score.
inline std::vector<std::pair<double, int>> qCommits(const vpcore::Score& score,
                                                    const std::vector<float>& audioFull, double rate,
                                                    double maxSeconds) {
    std::vector<float> audio = audioFull;
    if (maxSeconds > 0.0 && rate > 0.0 && (double)audio.size() / rate > maxSeconds)
        audio.resize((size_t)(maxSeconds * rate));
    AudioSimRunner r;
    r.prepare(score, audio, rate, tunedFollower(), DetectorKind::Q, pitchConfigForScore(score));
    const double                        dur = rate > 0.0 ? (double)audio.size() / rate : 0.0;
    std::vector<std::pair<double, int>> out;
    for (double t = 0.05; t <= dur + 0.5; t += 0.05)
        for (const auto& e : r.advance(t))
            out.push_back({e.tSec, e.index});
    return out;
}

struct SmoothMetrics {
    int    backward = 0;
    double jerkRMS  = 0.0;
    double p99Step  = 0.0;
    double maxStep  = 0.0;
    double meanLag  = 0.0;
};

// Simulate the playhead trajectory s(t) at 60 Hz, feeding commits causally.
// strategy: 0 = OLD (last-2 dead-reckon + re-anchor + clamp), 1 = NEW (PlayheadSmoother).
inline SmoothMetrics simPlayhead(const vpcore::Score& score,
                                 const std::vector<std::pair<double, int>>& commits, int strategy,
                                 PlayheadSmootherConfig cfg = {}) {
    const auto& notes = score.notes();
    auto        refT  = [&](int i) {
        return (i >= 0 && i < (int)notes.size()) ? notes[(size_t)i].refTimeSec : 0.0;
    };
    if (commits.empty())
        return {};
    const double dt   = 1.0 / 60.0;
    const double tEnd = commits.back().first + 1.0;

    PlayheadSmoother sm(cfg);
    VelocityPlayhead vp; // strategy 2: constant-velocity predict/correct (Strategy A)
    // OLD-strategy state.
    int    lastIdx = -1, prevIdx = -1;
    double lastPerf = 0.0, prevPerf = 0.0;

    std::vector<double> s;
    std::vector<double> lagSamples;
    size_t              ci = 0;
    int                 curIdx = -1;
    double              curR   = 0.0; // latest committed refTime (for lag)
    for (double t = commits.front().first; t <= tEnd; t += dt) {
        while (ci < commits.size() && commits[ci].first <= t) {
            const int idx = commits[ci].second;
            if (idx > lastIdx) {
                prevIdx  = lastIdx;
                prevPerf = lastPerf;
                lastIdx  = idx;
                lastPerf = commits[ci].first;
            }
            sm.onCommit(commits[ci].first, refT(idx));
            vp.onCommit(commits[ci].first, refT(idx));
            curIdx = idx;
            curR   = refT(idx);
            ++ci;
        }
        double val;
        if (strategy == 1) {
            val = sm.update(t);
        } else if (strategy == 2) {
            val = vp.update(t);
        } else {
            // OLD: replicate MainComponent::groupTwoScoreTime.
            if (lastIdx < 0) {
                val = 0.0;
            } else {
                const double anchor = refT(lastIdx);
                double       rate   = 1.0;
                if (prevIdx >= 0 && lastIdx > prevIdx && (lastPerf - prevPerf) > 1e-4) {
                    const double dRef = refT(lastIdx) - refT(prevIdx);
                    if (dRef > 0.0)
                        rate = std::clamp(dRef / (lastPerf - prevPerf), 0.25, 4.0);
                }
                double       sc   = anchor + (t - lastPerf) * rate;
                const double next = (lastIdx + 1 < (int)notes.size()) ? refT(lastIdx + 1) : anchor + 5.0;
                val               = std::clamp(sc, anchor, next);
            }
        }
        s.push_back(val);
        if (curIdx >= 0)
            lagSamples.push_back(curR - val);
    }

    SmoothMetrics m;
    std::vector<double> steps;
    for (size_t i = 1; i < s.size(); ++i) {
        const double d = s[i] - s[i - 1];
        if (d < -1e-9)
            ++m.backward;
        steps.push_back(std::abs(d));
        m.maxStep = std::max(m.maxStep, std::abs(d));
    }
    double j2 = 0.0;
    int    jn = 0;
    for (size_t i = 2; i < s.size(); ++i) {
        const double jk = s[i] - 2 * s[i - 1] + s[i - 2];
        j2 += jk * jk;
        ++jn;
    }
    m.jerkRMS = jn > 0 ? std::sqrt(j2 / jn) : 0.0;
    if (!steps.empty()) {
        std::sort(steps.begin(), steps.end());
        m.p99Step = steps[(size_t)(steps.size() * 99 / 100)];
    }
    m.meanLag = median(lagSamples); // median lag is more robust than mean here
    return m;
}

inline std::string fmtSmooth(const SmoothMetrics& m) {
    std::ostringstream o;
    o << "backward=" << m.backward << " jerkRMS=" << juce::String(m.jerkRMS, 5).toStdString()
      << " p99step=" << juce::String(m.p99Step, 4).toStdString()
      << " maxStep=" << juce::String(m.maxStep, 3).toStdString()
      << " medLag=" << juce::String(m.meanLag, 3).toStdString() << "s";
    return o.str();
}

// Symbolic DTW of the detected pitch SEQUENCE against the score pitch sequence
// (octave-invariant cost). Timbre/offset/tempo-robust: it answers "do the notes the
// detector hears follow the score's note order?" Returns the fraction of score notes
// that got a same-pitch-class detected onset along the optimal alignment.
inline double symbolicMatchRate(const std::vector<int>& det, const std::vector<int>& score) {
    const int n = (int)det.size(), m = (int)score.size();
    if (n == 0 || m == 0)
        return 0.0;
    auto pcMatch = [&](int a, int b) {
        const int d = ((std::abs(a - b) % 12) + 12) % 12;
        return (d <= 1 || d >= 11);
    };
    // Banded DTW (band covers the count difference + slack); cost 0 on a pitch-class
    // match, else 1. Diagonal move = consume both; horiz/vert = skip an insertion.
    const int band = std::max(300, std::abs(n - m) + 200);
    std::vector<std::vector<int>> D((size_t)n + 1, std::vector<int>((size_t)m + 1, 1 << 28));
    D[0][0] = 0;
    for (int i = 1; i <= n; ++i) {
        const int c   = (int)std::lround((double)i * m / n);
        const int jlo = std::max(1, c - band), jhi = std::min(m, c + band);
        D[(size_t)i][0] = i; // skip leading detected insertions
        for (int j = jlo; j <= jhi; ++j) {
            const int mc   = pcMatch(det[(size_t)i - 1], score[(size_t)j - 1]) ? 0 : 1;
            int       best = D[(size_t)i - 1][(size_t)j - 1] + mc; // align
            best           = std::min(best, D[(size_t)i - 1][(size_t)j] + 1); // det insertion
            best           = std::min(best, D[(size_t)i][(size_t)j - 1] + 1); // missed score note
            D[(size_t)i][(size_t)j] = best;
        }
    }
    // Backtrack, counting score notes matched on a zero-cost diagonal step.
    int i = n, j = m, matched = 0;
    while (i > 0 && j > 0) {
        const int mc = pcMatch(det[(size_t)i - 1], score[(size_t)j - 1]) ? 0 : 1;
        if (D[(size_t)i][(size_t)j] == D[(size_t)i - 1][(size_t)j - 1] + mc) {
            if (mc == 0)
                ++matched;
            --i;
            --j;
        } else if (D[(size_t)i][(size_t)j] == D[(size_t)i - 1][(size_t)j] + 1) {
            --i;
        } else {
            --j;
        }
    }
    return (double)matched / m;
}

// Compare alignment backends (chroma DTW sweep vs the symbolic pitch-seq aligner) by
// warp pitch-agreement. Returns the SYMBOLIC agree (the default backend); writes the best
// chroma agree to *chromaOut if given.
inline double dtwSweep(std::ostream& rep, const vpcore::Score& score,
                       const std::vector<float>& audio, double rate, double* chromaOut = nullptr) {
    std::vector<vpcore::NoteSpec> specs;
    for (const auto& n : score.notes())
        specs.push_back(vpcore::NoteSpec{n.refTimeSec, n.pitchMidi, std::max(0.05, n.durationSec), 100});
    vpcore::ToneOptions topt;
    topt.sampleRate          = rate;
    const vpcore::AudioBuffer ref = vpcore::renderTones(specs, topt);
    vpcore::AudioBuffer       perf;
    perf.samples    = audio;
    perf.sampleRate = rate;
    const auto obs  = detectedPitches(score, audio, rate);

    // Detector sanity: are we even getting plausible pitches from this recording?
    {
        std::vector<int> ms;
        for (const auto& o : obs)
            ms.push_back(o.second);
        std::sort(ms.begin(), ms.end());
        std::vector<int> sp;
        for (const auto& n : score.notes())
            sp.push_back(n.pitchMidi);
        std::sort(sp.begin(), sp.end());
        const vpcore::PitchOnsetConfig pcd = pitchConfigForScore(score);
        rep << "      detected onsets=" << obs.size() << " midi=["
            << (ms.empty() ? 0 : ms.front()) << "," << (ms.empty() ? 0 : ms.back())
            << "] median=" << (ms.empty() ? 0 : ms[ms.size() / 2]) << "  score midi=["
            << sp.front() << "," << sp.back() << "] median=" << sp[sp.size() / 2]
            << "  detRangeHz=[" << juce::String(pcd.lowestHz, 0).toStdString() << ","
            << juce::String(pcd.highestHz, 0).toStdString() << "]\n";
        rep.flush();
    }

    // Symbolic pitch-sequence match (the offset/tempo/timbre-robust ground truth).
    {
        std::vector<int> det, sp;
        for (const auto& o : obs)
            det.push_back(o.second);
        for (const auto& n : score.notes())
            sp.push_back(n.pitchMidi);
        rep << "      symbolic pitch-seq match=" << juce::String(symbolicMatchRate(det, sp), 3).toStdString()
            << " (detected note order vs score, octave-invariant)\n";
        rep.flush();
    }

    const double durSec = std::max(ref.durationSec(), perf.durationSec());
    const int    hop    = std::max(512, (int)std::lround(durSec * rate / 4000.0));
    double       best   = 0.0;
    // Band 20s keeps the warp near the proportional diagonal; band<=0 is full DTW
    // (lets it find a non-linear alignment, at higher cost).
    for (double band : {20.0, -1.0}) {
        vpcore::AlignConfig acfg;
        acfg.sampleRate          = rate;
        acfg.hopSize             = hop;
        acfg.bandRadiusSec       = band;
        acfg.onsetWeight         = 0.5;
        const vpcore::WarpPath w = vpcore::OfflineAligner::align(ref, perf, acfg);
        double                 pc = 0.0;
        const double           a  = agreeFor(score, w, obs, &pc);
        rep << "      DTW band=" << (band > 0 ? juce::String(band, 0).toStdString() : "full")
            << " pitch-agree=" << juce::String(a, 3).toStdString()
            << " pitchClass-agree=" << juce::String(pc, 3).toStdString() << "\n";
        rep.flush();
        best = std::max(best, a);
    }
    if (chromaOut)
        *chromaOut = best;

    // Symbolic (detected pitch-sequence) aligner — the project's stronger signal, turned
    // into a warp.
    double                 spc = 0.0;
    const vpcore::WarpPath sw  = vpcore::SymbolicAligner::align(score, perf, pitchConfigForScore(score));
    const double           sa  = agreeFor(score, sw, obs, &spc);
    rep << "      SYMBOLIC pitch-agree=" << juce::String(sa, 3).toStdString()
        << " pitchClass-agree=" << juce::String(spc, 3).toStdString()
        << " anchors=" << sw.anchors().size() << "   (chroma best=" << juce::String(best, 3).toStdString()
        << ")\n";
    rep.flush();
    return sa;
}

// Raw detector stats (no follower) for diagnosis.
inline std::string diagDetector(const std::vector<float>& audioFull, double rate, DetectorKind kind,
                                double maxSeconds = 0.0, vpcore::PitchOnsetConfig pc = {}) {
    std::vector<float> audio = audioFull;
    if (maxSeconds > 0.0 && rate > 0.0 && (double)audio.size() / rate > maxSeconds)
        audio.resize((size_t)(maxSeconds * rate));

    pc.sampleRate = rate;
    auto det = kind == DetectorKind::Stft ? vpcore::makeFeatureDetector(pc)
                                          : vpcore::makeQDetector(pc);
    const int chunk = (int)(rate * 0.1);
    for (size_t off = 0; off < audio.size();) {
        const int n = (int)std::min((size_t)chunk, audio.size() - off);
        det->feed(audio.data() + off, n);
        off += (size_t)n;
    }
    det->finish();
    const auto frames = det->drainFrames();
    const auto onsets = det->drainOnsets();

    int    voiced = 0;
    double sumConf = 0.0, pLo = 1e9, pHi = -1e9;
    for (const auto& f : frames) {
        sumConf += f.f0Conf;
        if (f.f0Conf >= 0.3f && f.f0Hz > 0.0f) {
            ++voiced;
            const double m = 69.0 + 12.0 * std::log2(f.f0Hz / 440.0);
            pLo = std::min(pLo, m);
            pHi = std::max(pHi, m);
        }
    }
    std::ostringstream o;
    o << "onsets=" << onsets.size() << " frames=" << frames.size()
      << " voicedFrac=" << juce::String(frames.empty() ? 0.0 : (double)voiced / frames.size(), 2)
                               .toStdString()
      << " meanConf="
      << juce::String(frames.empty() ? 0.0 : sumConf / frames.size(), 2).toStdString()
      << " pitchMidi=[" << juce::String(voiced ? pLo : 0.0, 1).toStdString() << ","
      << juce::String(voiced ? pHi : 0.0, 1).toStdString() << "]";
    return o.str();
}

// Detailed trace of the first onsets on real audio: detected pitch vs committed
// index and the score time of that index. Reveals octave errors / forward jumps.
inline std::string traceReal(const vpcore::Score& score, const std::vector<float>& audioFull,
                             double rate, DetectorKind kind, double seconds, int maxLines) {
    std::vector<float> audio = audioFull;
    if (rate > 0.0 && (double)audio.size() / rate > seconds)
        audio.resize((size_t)(seconds * rate));

    vpcore::PitchOnsetConfig pc = pitchConfigForScore(score);
    pc.sampleRate = rate;
    auto det = kind == DetectorKind::Stft ? vpcore::makeFeatureDetector(pc)
                                          : vpcore::makeQDetector(pc);
    vpcore::LiveFollower fol(score, tunedFollower());

    std::vector<vpcore::Frame> frames;
    std::ostringstream        o;
    int                       line = 0;
    const int                 chunk = (int)(rate * 0.1);
    for (size_t off = 0; off < audio.size();) {
        const int n = (int)std::min((size_t)chunk, audio.size() - off);
        det->feed(audio.data() + off, n);
        off += (size_t)n;
        for (auto& f : det->drainFrames())
            frames.push_back(f);
        for (const auto& on : det->drainOnsets()) {
            float bestConf = 0.0f, f0 = 0.0f;
            pairOnsetPitch(frames, on.tSec, f0, bestConf);
            const int detMidi =
                f0 > 0 ? (int)std::lround(69.0 + 12.0 * std::log2(f0 / 440.0)) : -1;
            const auto ev = fol.onOnset(on.tSec, f0, bestConf);
            if (line < maxLines) {
                o << "  t=" << juce::String(on.tSec, 2).toStdString() << " detMidi=" << detMidi;
                if (ev) {
                    const auto& nt = score.notes()[(size_t)ev->index];
                    o << " -> idx=" << ev->index << " scorePitch=" << nt.pitchMidi
                      << " noteT=" << juce::String(nt.refTimeSec, 2).toStdString();
                } else {
                    o << " -> (rejected)";
                }
                o << "\n";
                ++line;
            }
        }
        if (line >= maxLines)
            break;
    }
    return o.str();
}

inline std::string fmt(const Metrics& m) {
    std::ostringstream o;
    o << "notesInWin=" << m.notesInWindow << " onsets=" << m.onsets << " events=" << m.events
      << " coverage=" << juce::String(m.coverage, 3).toStdString()
      << " within1=" << juce::String(m.within1, 3).toStdString()
      << " idxRange=[" << m.minIdx << "," << m.maxIdx << "] missing=" << m.missingIdx
      << " medTimeErr=" << juce::String(m.medTimeErrSec, 3).toStdString() << "s";
    return o.str();
}

// Contiguous, overlapping legato tone bed: energy never dips, so the Q energy gate
// stays open across the whole phrase (the failure mode). Per-note tracking must come
// from pitch changes.
inline std::vector<vpcore::NoteSpec> legatoNotes(int repeats = 3) {
    const int                    pat[] = {69, 72, 71, 74, 67, 76, 70, 73};
    std::vector<vpcore::NoteSpec> notes;
    double                       t = 0.3;
    for (int r = 0; r < repeats; ++r)
        for (int p : pat) {
            notes.push_back(vpcore::NoteSpec{t, p, 0.34, 100}); // dur 0.34 > spacing 0.30 => overlap
            t += 0.30;
        }
    return notes;
}

inline vpcore::Score scoreFromSpecs(const std::vector<vpcore::NoteSpec>& specs) {
    std::vector<vpcore::Note>     notes;
    std::vector<vpcore::LightCue> cues;
    for (const auto& s : specs) {
        notes.push_back(vpcore::Note{s.tSec, s.pitchMidi, s.durationSec});
        cues.push_back(vpcore::LightCue{s.tSec, s.pitchMidi, 100, s.durationSec});
    }
    return vpcore::Score::fromLists(notes, cues, 0.015);
}

// Returns 0 if all hard requirements passed, 1 otherwise.
inline int run(const std::string& outPath) {
    std::ofstream out(outPath);
    bool          allPass = true;
    auto check = [&](const char* name, bool pass) {
        out << (pass ? "[PASS] " : "[FAIL] ") << name << "\n";
        out.flush();
        allPass = allPass && pass;
    };
    // `rep` is aliased to the file stream so we write+flush incrementally; a hang in a
    // later stage still leaves the earlier results on disk.
    std::ofstream& rep = out;

    rep << "=== Test1_FollowTrivial self-test ===\n\n";
    rep.flush();

    // -- Stage 0: TimeAxis math (zoom keeps the anchor fixed; x<->t round-trip). -----
    {
        TimeAxis ax;
        ax.totalDurSec  = 100.0;
        ax.viewStartSec = 10.0;
        ax.viewSpanSec  = 8.0;
        const float  W      = 500.0f;
        const double rt     = ax.timeForX(ax.xForTime(33.0, 0.0f, W), 0.0f, W);
        const double anchor = 14.0;
        const float  xBefore = ax.xForTime(anchor, 0.0f, W);
        TimeAxis     z       = ax;
        z.zoomBy(0.5, anchor);
        const float xAfter = z.xForTime(anchor, 0.0f, W);
        rep << "Stage 0 TimeAxis: roundtrip=" << juce::String(rt, 4).toStdString()
            << " anchorX before/after=" << juce::String(xBefore, 1).toStdString() << "/"
            << juce::String(xAfter, 1).toStdString() << "\n";
        check("Stage 0: TimeAxis x<->t round-trip & zoom keeps anchor fixed",
              std::abs(rt - 33.0) < 1e-6 && std::abs(xBefore - xAfter) < 0.5f && z.viewSpanSec < 8.0);
    }

    // -- Stage 0b: seek equivalence - a forward "skip" that continues processing from
    //    the current position lands in the SAME follower state as processing straight
    //    through to that point (validates the direction-aware seekAudio). ------------
    {
        const auto          specs = legatoNotes(3);
        const auto          score = scoreFromSpecs(specs);
        vpcore::ToneOptions opt;
        opt.attackSec       = 0.003;
        opt.releaseSec      = 0.06;
        opt.tailSec         = 0.3;
        const auto   audio  = vpcore::renderTones(specs, opt);
        const double t1 = 3.0, t2 = 6.0;

        AudioSimRunner cont;
        cont.prepare(score, audio.samples, audio.sampleRate, tunedFollower(), DetectorKind::Q,
                     pitchConfigForScore(score));
        cont.advance(t1); // play to t1
        cont.advance(t2); // forward skip: continue to t2
        const int idxCont = cont.followerState().index;

        AudioSimRunner fresh;
        fresh.prepare(score, audio.samples, audio.sampleRate, tunedFollower(), DetectorKind::Q,
                      pitchConfigForScore(score));
        fresh.advance(t2); // straight through to t2
        const int idxFresh = fresh.followerState().index;

        rep << "Stage 0b seek-equivalence: continue idx=" << idxCont << " fromScratch idx=" << idxFresh
            << "\n";
        check("Stage 0b: forward-continue == processed-from-scratch", idxCont == idxFresh);
    }

    // -- Stage 1: follower regression on an exact synthetic onset stream. ----------
    {
        const auto  specs = legatoNotes(2);
        const auto  score = scoreFromSpecs(specs);
        const auto& notes = score.notes();
        vpcore::LiveFollower fol(score);
        int correct = 0, total = 0;
        for (int i = 0; i < (int)notes.size(); ++i) {
            const double f0 = vpcore::midiToHz(notes[(size_t)i].pitchMidi);
            if (auto ev = fol.onOnset(notes[(size_t)i].refTimeSec, (float)f0, 1.0f)) {
                ++total;
                if (ev->index == i)
                    ++correct;
            }
        }
        const double corr = total > 0 ? (double)correct / total : 0.0;
        rep << "Stage 1 follower regression (exact onsets): committed=" << total << "/"
            << notes.size() << " correctness=" << juce::String(corr, 3).toStdString() << "\n";
        check("Stage 1: follower tracks exact onsets (corr==1.0, all committed)",
              corr > 0.999 && total == (int)notes.size());
    }

    // -- Stages 2-4: synthetic legato through the real detectors. -------------------
    {
        const auto specs = legatoNotes(3);
        const auto score = scoreFromSpecs(specs);
        vpcore::ToneOptions opt;
        opt.attackSec  = 0.003;
        opt.releaseSec = 0.06;
        opt.tailSec    = 0.3;
        const auto audio = vpcore::renderTones(specs, opt);

        rep << "\nDIAG Q   raw: " << diagDetector(audio.samples, audio.sampleRate, DetectorKind::Q)
            << "\n";
        rep << "DIAG STFT raw: " << diagDetector(audio.samples, audio.sampleRate, DetectorKind::Stft)
            << "\n";
        rep.flush();
        const Metrics q = evalPath(score, audio.samples, audio.sampleRate, DetectorKind::Q);
        const Metrics s = evalPath(score, audio.samples, audio.sampleRate, DetectorKind::Stft);
        rep << "Stage 2-3 Q   (legato synth): " << fmt(q) << "\n";
        rep << "Stage 4   STFT(legato synth): " << fmt(s) << "\n";
        rep.flush();
        check("Stage 3: Q follows synthetic legato (coverage>=0.8 & correctness>=0.8)",
              q.coverage >= 0.8 && q.correctness >= 0.8);
        check("Stage 4: STFT follows synthetic legato (coverage>=0.6 & correctness>=0.6)",
              s.coverage >= 0.6 && s.correctness >= 0.6);
    }

    // -- Stage 5: the real Solo recording (trivial alignment). ---------------------
    {
        juce::File mf = findManifest();
        if (!mf.existsAsFile()) {
            rep << "\nStage 5: manifest not found (cwd=" +
                       juce::File::getCurrentWorkingDirectory().getFullPathName().toStdString() +
                       ") - SKIPPED\n";
            check("Stage 5: real recording reachable", false);
        } else {
            try {
                vpcore::Manifest m =
                    vpcore::Manifest::loadFromJson(mf.getFullPathName().toStdString());
                const vpcore::ViolinEntry* solo = nullptr;
                for (const auto& e : m.violins)
                    if (e.role == vpcore::ViolinRole::SoloLive || e.violinId == 2)
                        solo = &e;
                if (solo == nullptr)
                    throw std::runtime_error("no solo/live violin entry");

                vpcore::Score score = vpcore::Score::build(*solo, m);
                int notesIn90 = 0;
                for (const auto& n : score.notes())
                    if (n.refTimeSec <= 90.0)
                        ++notesIn90;
                rep << "\nStage 5: loaded score notes=" << score.notes().size()
                    << " (notes in first 90s=" << notesIn90
                    << ", first note t=" << juce::String(score.notes().front().refTimeSec, 2).toStdString()
                    << "), loading audio...\n";
                rep.flush();
                vpcore::AudioBuffer audio = vpcore::loadAudioMono(m.resolve(solo->audioFile));
                rep << "Stage 5: audio dur=" << juce::String(audio.durationSec(), 1).toStdString()
                    << "s rate=" << audio.sampleRate << " (analysing first 90s)\n";
                rep.flush();

                const vpcore::PitchOnsetConfig spc = pitchConfigForScore(score);
                rep << "Stage 5: pitch range Hz=[" << juce::String(spc.lowestHz, 0).toStdString()
                    << "," << juce::String(spc.highestHz, 0).toStdString() << "]\n";
                rep << "DIAG Q   raw(90s): "
                    << diagDetector(audio.samples, audio.sampleRate, DetectorKind::Q, 90.0, spc)
                    << "\n";
                rep << "DIAG STFT raw(90s): "
                    << diagDetector(audio.samples, audio.sampleRate, DetectorKind::Stft, 90.0, spc)
                    << "\n";
                rep.flush();
                const Metrics q =
                    evalPath(score, audio.samples, audio.sampleRate, DetectorKind::Q, 90.0);
                rep << "Stage 5 Q   (real Solo): " << fmt(q) << "\n";
                rep.flush();
                const Metrics s =
                    evalPath(score, audio.samples, audio.sampleRate, DetectorKind::Stft, 90.0);
                rep << "Stage 5 STFT(real Solo): " << fmt(s) << "\n";
                rep << "TRACE Q first onsets (real mp3):\n"
                    << traceReal(score, audio.samples, audio.sampleRate, DetectorKind::Q, 20.0, 24);
                rep.flush();

                // Stage 6: the FluidSynth render of the SAME MIDI - the genuinely
                // trivial case (audio synthesised from the score, solo-only, aligned).
                juce::File synth = mf.getParentDirectory().getChildFile("synth").getChildFile(
                    "violin" + juce::String(solo->violinId) + ".wav");
                if (synth.existsAsFile()) {
                    vpcore::AudioBuffer sa = vpcore::loadAudioMono(synth.getFullPathName().toStdString());
                    rep << "\nStage 6 (synth render " << synth.getFileName().toStdString()
                        << ", dur=" << juce::String(sa.durationSec(), 1).toStdString() << "s):\n";
                    const Metrics q6 = evalPath(score, sa.samples, sa.sampleRate, DetectorKind::Q, 90.0);
                    const Metrics s6 =
                        evalPath(score, sa.samples, sa.sampleRate, DetectorKind::Stft, 90.0);
                    rep << "Stage 6 Q   (synth render): " << fmt(q6) << "\n";
                    rep << "Stage 6 STFT(synth render): " << fmt(s6) << "\n";
                    rep.flush();
                    // CONTROL: DTW on the synth render (which IS the score). If the DTW
                    // pipeline is sound this should be high (~>0.8); if it is also low,
                    // the problem is the chroma DTW itself, not the real recording.
                    rep << "Stage 6 CONTROL DTW (synth render):\n";
                    double       c6   = 0.0;
                    const double s6sym = dtwSweep(rep, score, sa.samples, sa.sampleRate, &c6);
                    check("Stage 6b: symbolic aligner beats chroma on the synth control",
                          s6sym + 1e-9 >= c6);
                    rep << "TRACE Q first onsets (synth):\n"
                        << traceReal(score, sa.samples, sa.sampleRate, DetectorKind::Q, 20.0, 24);
                    check("Stage 6: a backend tracks the aligned synth render "
                          "(cov>=0.7 within1>=0.7 medErr<=0.3s)",
                          (q6.coverage >= 0.7 && q6.within1 >= 0.7 && q6.medTimeErrSec <= 0.3) ||
                              (s6.coverage >= 0.7 && s6.within1 >= 0.7 && s6.medTimeErrSec <= 0.3));
                    rep.flush();
                }
                // Informational: the studio mp3 has a ~1.7s lead-in and is not actually
                // score-aligned (a real performance/mix), so it is NOT the trivial case.
                // The aligned synth render (Stage 6) is the gating trivial test.
                rep << "[INFO] Stage 5 (studio mp3) is not score-aligned; see Stage 6 for the "
                       "trivial aligned case.\n";
            } catch (const std::exception& e) {
                rep << "\nStage 5: ERROR - " << e.what() << "\n";
                check("Stage 5: real recording ran", false);
            }
        }
    }

    // -- Stage 7: the real solo recordings against the midi_backup transcription. ----
    {
        juce::File mf = findManifest();
        if (!mf.existsAsFile()) {
            check("Stage 7: manifest reachable", false);
        } else {
            try {
                vpcore::Manifest m =
                    vpcore::Manifest::loadFromJson(mf.getFullPathName().toStdString());
                const vpcore::ViolinEntry* solo = nullptr;
                for (const auto& e : m.violins)
                    if (e.role == vpcore::ViolinRole::SoloLive || e.violinId == 2)
                        solo = &e;
                if (solo == nullptr)
                    throw std::runtime_error("no solo entry");

                juce::File dataDir   = mf.getParentDirectory();
                juce::File backMidi  = dataDir.getChildFile("midi_backup")
                                          .getChildFile("MIDI Solo Violin track .mid");
                juce::File recDir    = dataDir.getChildFile("solo recordings");
                juce::File mp3        = recDir.getChildFile("Solo Violin track .mp3");
                juce::File wav        = recDir.getChildFile("Violin Phase Recording.wav");
                juce::String lightAbs = juce::String(m.resolve(solo->lightMidiFile));

                // Probe: compare the two transcriptions.
                vpcore::Score srcScore = vpcore::Score::build(*solo, m);
                rep << "\nStage 7 PROBE:\n";
                rep << "  Source MIDI : notes=" << srcScore.notes().size() << " firstT="
                    << juce::String(srcScore.notes().front().refTimeSec, 2).toStdString()
                    << " lastT="
                    << juce::String(srcScore.notes().back().refTimeSec, 2).toStdString() << "\n";
                if (!backMidi.existsAsFile()) {
                    check("Stage 7: midi_backup present", false);
                } else {
                    vpcore::Score score =
                        withoutFirstNote(buildScoreFromMidi(backMidi.getFullPathName(), lightAbs));
                    rep << "  midi_backup (fake first note dropped): notes=" << score.notes().size()
                        << " firstT="
                        << juce::String(score.notes().front().refTimeSec, 2).toStdString()
                        << " lastT="
                        << juce::String(score.notes().back().refTimeSec, 2).toStdString() << "\n";
                    rep.flush();

                    // NOTE: within1/medTimeErr compare the committed index's absolute
                    // SCORE time against the RECORDING time, which differ by the tempo
                    // ratio for a real performance - so they are not a correctness
                    // measure here. The valid checks are: DTW is monotone with no skips,
                    // and the DTW-predicted note's pitch matches the pitch actually heard
                    // (dtwPitchAgree). Both recordings are aligned to midi_backup.
                    // The score is rescaled to each recording's duration (the MIDI parses
                    // at 120 BPM but is 140 BPM; recordings play at the true tempo).
                    const double rawDur = scoreDurationSec(score);
                    auto stage = [&](const char* name, juce::File& f, bool exact) {
                        if (!f.existsAsFile()) {
                            check((juce::String(name) + " present").toRawUTF8(), false);
                            return;
                        }
                        vpcore::AudioBuffer a = vpcore::loadAudioMono(f.getFullPathName().toStdString());
                        const double factor = rawDur > 0 ? a.durationSec() / rawDur : 1.0;
                        const vpcore::Score sc = scaledScore(score, factor);
                        rep << "\n" << name << " (dur=" << juce::String(a.durationSec(), 1).toStdString()
                            << "s, scoreScale=" << juce::String(factor, 3).toStdString() << "):\n";
                        rep.flush();
                        double medOff = 0, iqr = 1e9;
                        int    nEv = 0;
                        qOffsetSpread(sc, a.samples, a.sampleRate, 120.0, medOff, iqr, nEv);
                        rep << "      Q follower offset median=" << juce::String(medOff, 2).toStdString()
                            << "s  spread(IQR)=" << juce::String(iqr, 2).toStdString() << "s over "
                            << nEv << " events\n";
                        rep.flush();
                        double       chroma = 0.0;
                        const double symb   = dtwSweep(rep, sc, a.samples, a.sampleRate, &chroma);
                        rep << "      => aligner pitch-agree: symbolic=" << juce::String(symb, 3).toStdString()
                            << "  chroma=" << juce::String(chroma, 3).toStdString() << "\n";
                        rep.flush();
                        // Cancel check: aborting the symbolic align early yields no warp.
                        vpcore::AudioBuffer pbuf;
                        pbuf.samples    = a.samples;
                        pbuf.sampleRate = a.sampleRate;
                        const auto cw   = vpcore::SymbolicAligner::align(
                            sc, pbuf, pitchConfigForScore(sc), [](double f) { return f < 0.5; });
                        // On the isolated solo (wav) symbolic should beat chroma; the
                        // mp3 in this folder is a mix (noisy detection) so we only require
                        // a valid non-trivial warp there. Superiority is hard-gated on the
                        // clean synthetic control (Stage 6b). Cancel must yield no warp.
                        rep << "      (symbolic vs chroma: " << (symb + 1e-9 >= chroma ? "WINS" : "loses")
                            << ")\n";
                        check("Stage 7: symbolic produces a valid warp + cancel yields empty",
                              symb > 0.05 && cw.anchors().empty());

                        // Playhead smoothness: OLD (last-2 dead-reckon) vs NEW
                        // (PlayheadSmoother), plus a small N/alpha sweep to pick the knee.
                        const auto commits = qCommits(sc, a.samples, a.sampleRate, 120.0);
                        const SmoothMetrics old = simPlayhead(sc, commits, 0);
                        const SmoothMetrics nw  = simPlayhead(sc, commits, 1, {}); // shipped default
                        const SmoothMetrics vel = simPlayhead(sc, commits, 2); // shipped tracker
                        rep << "      playhead OLD            : " << fmtSmooth(old) << "\n";
                        rep << "      playhead NEW(regr+1pole): " << fmtSmooth(nw) << "\n";
                        rep << "      playhead VEL(shipped,A) : " << fmtSmooth(vel) << "\n";
                        rep << "      playhead NEW(N8,a0.20)  : "
                            << fmtSmooth(simPlayhead(sc, commits, 1, {8, 0.20, 0.25, 4.0})) << "\n";
                        rep << "      playhead NEW(N12,a0.30) : "
                            << fmtSmooth(simPlayhead(sc, commits, 1, {12, 0.30, 0.25, 4.0})) << "\n";
                        rep.flush();
                        check((juce::String(name) + ": NEW playhead smoother than OLD "
                               "(no backward & lower jerk)")
                                  .toRawUTF8(),
                              nw.backward == 0 && nw.jerkRMS < old.jerkRMS);
                        juce::ignoreUnused(exact);
                        // Correct lock: the recording and (rescaled) score share a timeline,
                        // so a follower locked to the RIGHT notes has |offset| ~ 0 (just the
                        // detection latency) AND a tight spread. A large |offset| means it
                        // locked onto the wrong repetition (a consistent IQR alone does NOT
                        // prove a correct lock in this repetitive score).
                        check((juce::String(name) + ": Q locks to the correct notes "
                               "(|offset|<=2s & IQR<=1.5s)")
                                  .toRawUTF8(),
                              std::abs(medOff) <= 2.0 && iqr <= 1.5);
                    };
                    stage("Stage 7A mp3 (exact->midi_backup)", mp3, /*exact=*/true);
                    stage("Stage 7B wav (tempo-varying)", wav, /*exact=*/false);
                }
            } catch (const std::exception& e) {
                rep << "\nStage 7: ERROR - " << e.what() << "\n";
                check("Stage 7: ran", false);
            }
        }
    }

    rep << "\n=== OVERALL: " << (allPass ? "PASS" : "FAIL") << " ===\n";
    out.close();
    return allPass ? 0 : 1;
}

} // namespace selftest
} // namespace vplight
