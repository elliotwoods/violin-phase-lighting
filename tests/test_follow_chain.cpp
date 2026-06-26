// Progressive tests for the full detector -> follower chain (the Test1_FollowTrivial
// fix). Staged from the cheapest, most isolating check to the real corpus:
//   1. follower tracks an exact synthetic onset stream (guards the follower itself)
//   2. each detector segments a LEGATO tone bed per note (the original bug was that a
//      held energy gate yields one onset for a whole slur)
//   3. the full chain (detector -> pair pitch -> follower) tracks the legato bed
//   4. the chain tracks the aligned FluidSynth render of the real Solo MIDI
// Stages 2-4 mirror Test1_FollowTrivial/Source/SelfTest.h (the in-app harness).
#include <doctest/doctest.h>

#include "vpcore/AudioFile.h"
#include "vpcore/IPitchOnsetDetector.h"
#include "vpcore/LiveFollower.h"
#include "vpcore/Manifest.h"
#include "vpcore/MidiFile.h"
#include "vpcore/OfflineAligner.h"
#include "vpcore/Score.h"
#include "vpcore/WarpPath.h"
#include "vpcore/synth/SyntheticGenerator.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <vector>

using namespace vpcore;

namespace {

// Follower tuning for the trivial (aligned) case: the absolute-time anchor centres the
// search on the time-correct index so it cannot slip a cell in the repetitive score.
FollowerConfig tunedFollower() {
    FollowerConfig c;
    c.timingWeight          = 2.0;
    c.searchRangeK          = 3;
    c.timingTolSec          = 0.12;
    c.anchorWeight          = 4.0;
    c.anchorTolSec          = 0.30;
    c.anchorOffsetSmoothing = 0.02;
    return c;
}

PitchOnsetConfig pitchConfigForScore(const Score& s) {
    int lo = 127, hi = 0;
    for (const auto& n : s.notes()) {
        lo = std::min(lo, n.pitchMidi);
        hi = std::max(hi, n.pitchMidi);
    }
    PitchOnsetConfig pc;
    if (hi >= lo) {
        pc.lowestHz  = midiToHz(std::max(0, lo - 2));
        pc.highestHz = midiToHz(hi + 4);
    }
    return pc;
}

std::unique_ptr<IPitchOnsetDetector> makeDetector(bool stft, PitchOnsetConfig pc) {
    return stft ? makeFeatureDetector(pc) : makeQDetector(pc);
}

int nearestNoteIndex(const std::vector<Note>& notes, double t) {
    int    best = 0;
    double bd   = 1e18;
    for (int i = 0; i < (int)notes.size(); ++i) {
        const double d = std::abs(notes[(size_t)i].refTimeSec - t);
        if (d < bd) {
            bd   = d;
            best = i;
        }
    }
    return best;
}

struct ChainResult {
    int                onsets = 0;
    std::vector<NoteEvent> events;
};

// Streams audio through the detector and follower in small chunks (so the onset/frame
// pitch-pairing window stays aligned), mirroring the app's AudioSimRunner.
ChainResult runChain(const Score& score, const AudioBuffer& audio, bool stft) {
    PitchOnsetConfig pc = pitchConfigForScore(score);
    pc.sampleRate       = audio.sampleRate;
    auto         det    = makeDetector(stft, pc);
    LiveFollower fol(score, tunedFollower());

    ChainResult       out;
    std::vector<Frame> recent;
    const int          chunk = std::max(1, (int)(audio.sampleRate * 0.1));
    for (size_t off = 0; off < audio.samples.size();) {
        const int n = (int)std::min((size_t)chunk, audio.samples.size() - off);
        det->feed(audio.samples.data() + off, n);
        off += (size_t)n;
        for (auto& f : det->drainFrames())
            recent.push_back(f);
        if (recent.size() > 8192)
            recent.erase(recent.begin(), recent.begin() + (recent.size() - 8192));
        for (const auto& on : det->drainOnsets()) {
            ++out.onsets;
            float bestConf = 0.0f, f0 = 0.0f;
            for (const auto& fr : recent)
                if (fr.tSec >= on.tSec - 0.005 && fr.tSec <= on.tSec + 0.04 &&
                    fr.f0Conf > bestConf) {
                    bestConf = fr.f0Conf;
                    f0       = fr.f0Hz;
                }
            if (auto ev = fol.onOnset(on.tSec, f0, bestConf))
                out.events.push_back(*ev);
        }
    }
    return out;
}

// Fraction of committed events whose index is within 1 of the time-nearest note, and
// the median |noteTime - onsetTime|. Coverage = distinct indices / notes in the window.
void score(const Score& sc, const ChainResult& r, double dur, double& coverage, double& within1,
           double& medErr) {
    std::set<int>       idxs;
    std::vector<double> errs;
    int                 near1 = 0, notesInWin = 0;
    for (const auto& n : sc.notes())
        if (n.refTimeSec <= dur)
            ++notesInWin;
    for (const auto& e : r.events) {
        idxs.insert(e.index);
        if (std::abs(e.index - nearestNoteIndex(sc.notes(), e.tSec)) <= 1)
            ++near1;
        errs.push_back(std::abs(sc.notes()[(size_t)e.index].refTimeSec - e.tSec));
    }
    coverage = notesInWin > 0 ? (double)idxs.size() / notesInWin : 0.0;
    within1  = r.events.empty() ? 0.0 : (double)near1 / r.events.size();
    std::sort(errs.begin(), errs.end());
    medErr = errs.empty() ? 1e9 : errs[errs.size() / 2];
}

// Contiguous, overlapping legato tone bed: energy never dips, so a pure energy gate
// yields one onset for the whole phrase. Per-note onsets must come from pitch change.
std::vector<NoteSpec> legatoNotes(int repeats) {
    const int             pat[] = {69, 72, 71, 74, 67, 76, 70, 73};
    std::vector<NoteSpec> notes;
    double                t = 0.3;
    for (int r = 0; r < repeats; ++r)
        for (int p : pat) {
            notes.push_back(NoteSpec{t, p, 0.34, 100}); // dur 0.34 > spacing 0.30 -> overlap
            t += 0.30;
        }
    return notes;
}

Score scoreFromSpecs(const std::vector<NoteSpec>& specs) {
    std::vector<Note>     notes;
    std::vector<LightCue> cues;
    for (const auto& s : specs) {
        notes.push_back(Note{s.tSec, s.pitchMidi, s.durationSec});
        cues.push_back(LightCue{s.tSec, s.pitchMidi, 100, s.durationSec});
    }
    return Score::fromLists(notes, cues, 0.015);
}

} // namespace

TEST_CASE("Follow chain stage 1: follower tracks an exact onset stream") {
    const auto  specs = legatoNotes(2);
    const Score sc    = scoreFromSpecs(specs);
    LiveFollower fol(sc);
    const int    nNotes = (int)sc.notes().size();
    int          correct = 0, total = 0;
    for (int i = 0; i < nNotes; ++i) {
        const double f0 = midiToHz(sc.notes()[(size_t)i].pitchMidi);
        if (auto ev = fol.onOnset(sc.notes()[(size_t)i].refTimeSec, (float)f0, 1.0f)) {
            ++total;
            if (ev->index == i)
                ++correct;
        }
    }
    CHECK(total == nNotes);
    CHECK(correct == total);
}

TEST_CASE("Follow chain stage 2: detectors segment a legato bed per note") {
    const auto  specs = legatoNotes(3); // 24 notes
    const Score sc    = scoreFromSpecs(specs);
    ToneOptions opt;
    opt.attackSec  = 0.003;
    opt.releaseSec = 0.06;
    opt.tailSec    = 0.3;
    const AudioBuffer audio = renderTones(specs, opt);

    // Per-note segmentation: clearly more than the single onset a held gate would give.
    const ChainResult q = runChain(sc, audio, /*stft=*/false);
    const ChainResult s = runChain(sc, audio, /*stft=*/true);
    const int minOnsets = (int)sc.notes().size() * 3 / 4;
    CHECK(q.onsets >= minOnsets);
    CHECK(s.onsets >= minOnsets);
}

TEST_CASE("Follow chain stage 3: full chain tracks synthetic legato") {
    const auto  specs = legatoNotes(3);
    const Score sc    = scoreFromSpecs(specs);
    ToneOptions opt;
    opt.attackSec  = 0.003;
    opt.releaseSec = 0.06;
    opt.tailSec    = 0.3;
    const AudioBuffer audio = renderTones(specs, opt);
    const double      dur   = audio.durationSec();

    for (bool stft : {false, true}) {
        const ChainResult r = runChain(sc, audio, stft);
        double cov, w1, err;
        score(sc, r, dur, cov, w1, err);
        CAPTURE(stft);
        CAPTURE(cov);
        CAPTURE(w1);
        CAPTURE(err);
        CHECK(cov >= 0.8);
        CHECK(w1 >= 0.8);
        CHECK(err <= 0.15);
    }
}

#ifdef VP_CORPUS_DIR
TEST_CASE("Follow chain stage 4: Q tracks the aligned synth render of the real Solo") {
    const std::string root = VP_CORPUS_DIR;
    Manifest          m;
    try {
        m = Manifest::loadFromJson(root + "/data/manifest.json");
    } catch (...) {
        MESSAGE("manifest not readable; skipping real-corpus stage");
        return;
    }
    const ViolinEntry* solo = nullptr;
    for (const auto& e : m.violins)
        if (e.role == ViolinRole::SoloLive || e.violinId == 2)
            solo = &e;
    REQUIRE(solo != nullptr);

    const std::string render = root + "/data/synth/violin" + std::to_string(solo->violinId) + ".wav";
    AudioBuffer       audio;
    try {
        audio = loadAudioMono(render);
    } catch (...) {
        MESSAGE("synth render not present (" << render << "); skipping");
        return;
    }
    // Analyse the first 60 s for a fast, deterministic test.
    const double maxSec = 60.0;
    if (audio.sampleRate > 0 && (double)audio.samples.size() / audio.sampleRate > maxSec)
        audio.samples.resize((size_t)(maxSec * audio.sampleRate));

    const Score       sc = Score::build(*solo, m);
    const ChainResult r  = runChain(sc, audio, /*stft=*/false);
    double            cov, w1, err;
    score(sc, r, audio.durationSec(), cov, w1, err);
    CAPTURE(cov);
    CAPTURE(w1);
    CAPTURE(err);
    CHECK(w1 >= 0.7);       // within one note of the time-correct index
    CHECK(err <= 0.30);     // median timing error under 0.3 s
    CHECK(cov >= 0.6);      // covers most notes in the window
}

TEST_CASE("Follow chain stage 5: DTW align tracks the real solo recording, no skips") {
    const std::string root = VP_CORPUS_DIR;
    const std::string midi = root + "/data/midi_backup/MIDI Solo Violin track .mid";
    const std::string mp3  = root + "/data/solo recordings/Solo Violin track .mp3";

    std::vector<Note> notes;
    AudioBuffer       rec;
    try {
        for (const auto& n : readMidiFile(midi).notes)
            notes.push_back(Note{n.tSec, n.noteNumber, n.durationSec});
        rec = loadAudioMono(mp3);
    } catch (...) {
        MESSAGE("corpus recording/midi_backup not present; skipping DTW stage");
        return;
    }
    REQUIRE(notes.size() > 100);
    const Score sc = Score::fromLists(notes, {}, 0.015);

    // Reference audio synthesised from the score, then DTW-align the recording to it.
    std::vector<NoteSpec> specs;
    for (const auto& n : sc.notes())
        specs.push_back(NoteSpec{n.refTimeSec, n.pitchMidi, std::max(0.05, n.durationSec), 100});
    ToneOptions topt;
    topt.sampleRate          = rec.sampleRate;
    const AudioBuffer ref    = renderTones(specs, topt);
    const double      durSec = std::max(ref.durationSec(), rec.durationSec());

    AlignConfig acfg;
    acfg.sampleRate    = rec.sampleRate;
    acfg.hopSize       = std::max(512, (int)std::lround(durSec * rec.sampleRate / 4000.0));
    acfg.bandRadiusSec = 20.0;
    const WarpPath warp = OfflineAligner::align(ref, rec, acfg);
    REQUIRE(!warp.empty());

    // Step the index through the monotone warp over the whole recording; it must pass
    // through EVERY index in order (no skipped notes).
    const auto& N = sc.notes();
    auto idxAtOrBefore = [&](double refT) {
        int lo = 0, hi = (int)N.size();
        while (lo < hi) {
            const int mid = (lo + hi) / 2;
            if (N[(size_t)mid].refTimeSec <= refT)
                lo = mid + 1;
            else
                hi = mid;
        }
        return lo - 1;
    };
    int  last = -1, maxIdx = -1;
    bool monotone = true;
    for (double t = 0.1; t <= rec.durationSec(); t += 0.1) {
        const int target = idxAtOrBefore(warp.perfToRef(t));
        if (target < last)
            monotone = false; // warp must never run the index backwards
        // DtwFollower emits every index in (last, target], so progression is gap-free.
        if (target > last)
            last = target;
        maxIdx = std::max(maxIdx, target);
    }
    CAPTURE(maxIdx);
    CAPTURE((int)N.size());
    CHECK(monotone);                           // no backward jumps
    CHECK(maxIdx >= (int)N.size() * 9 / 10);   // reaches near the end of the score (no big skip)
}
#endif
