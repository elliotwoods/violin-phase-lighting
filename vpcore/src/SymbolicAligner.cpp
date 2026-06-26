#include "vpcore/SymbolicAligner.h"

#include <algorithm>
#include <cmath>

namespace vpcore {
namespace {

// Most-confident voiced pitch (MIDI) in a small window after an onset, or -1 if none.
int pitchAtOnset(const std::vector<Frame>& recent, double onsetSec) {
    float bestConf = 0.0f, f0 = 0.0f;
    for (const auto& fr : recent)
        if (fr.tSec >= onsetSec - 0.005 && fr.tSec <= onsetSec + 0.04 && fr.f0Conf > bestConf) {
            bestConf = fr.f0Conf;
            f0       = fr.f0Hz;
        }
    return f0 > 0.0f ? static_cast<int>(std::lround(69.0 + 12.0 * std::log2(f0 / 440.0))) : -1;
}

} // namespace

std::vector<std::pair<double, int>>
SymbolicAligner::detectPitches(const AudioBuffer& perf, const PitchOnsetConfig& pitchCfgIn,
                               std::function<bool(double)> onProgress) {
    std::vector<std::pair<double, int>> out;
    if (perf.samples.empty() || perf.sampleRate <= 0.0)
        return out;

    PitchOnsetConfig pc = pitchCfgIn;
    pc.sampleRate       = perf.sampleRate;
    auto det            = makeQDetector(pc);

    std::vector<Frame>  recent;
    const std::size_t   total = perf.samples.size();
    const int           chunk = std::max(1, static_cast<int>(perf.sampleRate * 0.1));

    auto harvest = [&] {
        for (auto& f : det->drainFrames())
            recent.push_back(f);
        if (recent.size() > 8192)
            recent.erase(recent.begin(), recent.begin() + (recent.size() - 8192));
        for (const auto& on : det->drainOnsets()) {
            const int midi = pitchAtOnset(recent, on.tSec);
            if (midi > 0)
                out.push_back({on.tSec, midi});
        }
    };

    for (std::size_t off = 0; off < total;) {
        const int n = static_cast<int>(std::min(static_cast<std::size_t>(chunk), total - off));
        det->feed(perf.samples.data() + off, n);
        off += static_cast<std::size_t>(n);
        harvest();
        if (onProgress &&
            !onProgress(0.05 + 0.55 * static_cast<double>(off) / static_cast<double>(total)))
            return {};
    }
    det->finish();
    harvest();
    return out;
}

WarpPath SymbolicAligner::align(const Score& score, const AudioBuffer& perf,
                                const PitchOnsetConfig& pitchCfg,
                                std::function<bool(double)> onProgress) {
    WarpPath     warp;
    const auto&  notes = score.notes();
    if (notes.empty())
        return warp;

    const auto det = detectPitches(perf, pitchCfg, onProgress);
    if (det.empty()) // nothing voiced, or cancelled during detection
        return warp;
    if (onProgress && !onProgress(0.65))
        return {};

    // Octave-invariant DTW of the detected pitch sequence (perf) against the score note
    // pitches (reference): cost 0 on a pitch-class match, else 1; horiz/vert = skip.
    // The band is in TIME, not index: a detected onset may only match a note whose
    // reference time is within +/-bandSec of the onset's time. The score is expected to be
    // roughly on the performance timeline (the app scales it to the recording), so this
    // diagonal absorbs lead-in / rubato while forbidding matches to the WRONG repetition of
    // this highly repetitive score - which an index-proportional band could not, landing
    // the mapped time a whole section off.
    const int    n       = static_cast<int>(det.size());
    const int    m       = static_cast<int>(notes.size());
    const double bandSec = 8.0;
    auto         pcMatch = [](int a, int b) {
        const int d = ((std::abs(a - b) % 12) + 12) % 12;
        return d <= 1 || d >= 11;
    };
    std::vector<double> refT(static_cast<std::size_t>(m));
    for (int j = 0; j < m; ++j)
        refT[static_cast<std::size_t>(j)] = notes[static_cast<std::size_t>(j)].refTimeSec;

    const int                     INF = 1 << 28;
    std::vector<std::vector<int>> D(static_cast<std::size_t>(n) + 1,
                                    std::vector<int>(static_cast<std::size_t>(m) + 1, INF));
    D[0][0] = 0;
    for (int i = 1; i <= n; ++i) {
        const double ti = det[static_cast<std::size_t>(i - 1)].first;
        const int    jlo =
            std::max(1, static_cast<int>(std::lower_bound(refT.begin(), refT.end(), ti - bandSec) -
                                         refT.begin()) +
                            1);
        const int jhi = std::min(
            m, static_cast<int>(std::upper_bound(refT.begin(), refT.end(), ti + bandSec) -
                                refT.begin()));
        D[static_cast<std::size_t>(i)][0] = i; // skip leading detected insertions
        for (int j = jlo; j <= jhi; ++j) {
            const int mc =
                pcMatch(det[static_cast<std::size_t>(i - 1)].second,
                        notes[static_cast<std::size_t>(j - 1)].pitchMidi)
                    ? 0
                    : 1;
            int best = D[static_cast<std::size_t>(i - 1)][static_cast<std::size_t>(j - 1)] + mc;
            best = std::min(best, D[static_cast<std::size_t>(i - 1)][static_cast<std::size_t>(j)] + 1);
            best = std::min(best, D[static_cast<std::size_t>(i)][static_cast<std::size_t>(j - 1)] + 1);
            D[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] = best;
        }
    }

    // Backtrack: emit a warp anchor at every diagonal step (onset i <-> note j). A
    // zero-cost step is a confident pitch match; a unit-cost diagonal is a substitution
    // where the detector misheard the pitch but DTW still aligns that onset to that note
    // (skipping would cost more) - those positions are usually still correct, and
    // including them densifies the warp so perfToRef interpolates across at most a note
    // or two instead of long gaps (which, in this fast repetitive score, was landing the
    // mapped time a whole note off and collapsing the per-onset agreement).
    std::vector<WarpAnchor> rev;
    int                     i = n, j = m;
    while (i > 0 && j > 0) {
        const int mc = pcMatch(det[static_cast<std::size_t>(i - 1)].second,
                               notes[static_cast<std::size_t>(j - 1)].pitchMidi)
                           ? 0
                           : 1;
        if (D[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] ==
            D[static_cast<std::size_t>(i - 1)][static_cast<std::size_t>(j - 1)] + mc) {
            rev.push_back({notes[static_cast<std::size_t>(j - 1)].refTimeSec,
                           det[static_cast<std::size_t>(i - 1)].first});
            --i;
            --j;
        } else if (D[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] ==
                   D[static_cast<std::size_t>(i - 1)][static_cast<std::size_t>(j)] + 1) {
            --i;
        } else {
            --j;
        }
    }

    for (auto it = rev.rbegin(); it != rev.rend(); ++it)
        warp.addAnchor(it->refTime, it->perfTime);
    warp.finalize();
    if (onProgress)
        onProgress(1.0);
    return warp;
}

} // namespace vpcore
