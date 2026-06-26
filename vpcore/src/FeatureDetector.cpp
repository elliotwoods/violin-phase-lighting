// FeatureExtractor adapted to the IPitchOnsetDetector seam (see
// IPitchOnsetDetector.h). This exposes the hand-rolled STFT spectral-flux onset +
// MPM pitch backend as a drop-in alternative to the Cycfi Q detector, so a host
// (e.g. Test1_FollowTrivial) can switch detection backends behind the same
// interface the LiveFollower consumes. The mapping is mechanical: feed() forwards
// to process(); the Frame/Onset value types are already shared.
#include "vpcore/FeatureExtractor.h"
#include "vpcore/IPitchOnsetDetector.h"

namespace vpcore {
namespace {

FeatureConfig toFeatureConfig(const PitchOnsetConfig& c) {
    FeatureConfig fc;
    fc.sampleRate = c.sampleRate;
    fc.hopSize    = c.hopSize;
    fc.pitchMinHz = c.lowestHz;
    fc.pitchMaxHz = c.highestHz;
    return fc;
}

class FeatureDetector : public IPitchOnsetDetector {
public:
    explicit FeatureDetector(PitchOnsetConfig cfg) : extractor_(toFeatureConfig(cfg)) {}

    void feed(const float* mono, int numSamples) override { extractor_.process(mono, numSamples); }
    void finish() override { extractor_.finish(); }
    std::vector<Frame> drainFrames() override { return extractor_.drainFrames(); }
    std::vector<Onset> drainOnsets() override { return extractor_.drainOnsets(); }
    double expectedLatencySec() const override { return extractor_.expectedLatencySec(); }

private:
    FeatureExtractor extractor_;
};

} // namespace

std::unique_ptr<IPitchOnsetDetector> makeFeatureDetector(PitchOnsetConfig config) {
    return std::make_unique<FeatureDetector>(config);
}

} // namespace vpcore
