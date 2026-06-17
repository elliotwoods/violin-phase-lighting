#include "vpcore/AudioFile.h"

#define DR_WAV_IMPLEMENTATION
#include "dr_libs/dr_wav.h"

#ifdef VPCORE_WITH_MP3
#define DR_MP3_IMPLEMENTATION
#include "dr_libs/dr_mp3.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace vpcore {
namespace {

bool endsWithCI(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size())
        return false;
    return std::equal(suffix.rbegin(), suffix.rend(), s.rbegin(),
                      [](char a, char b) { return std::tolower(a) == std::tolower(b); });
}

// Downmix interleaved float frames to mono by averaging channels.
std::vector<float> downmix(const float* interleaved, std::uint64_t frames, unsigned channels) {
    std::vector<float> mono(static_cast<std::size_t>(frames));
    for (std::uint64_t i = 0; i < frames; ++i) {
        float acc = 0.0f;
        for (unsigned c = 0; c < channels; ++c)
            acc += interleaved[i * channels + c];
        mono[static_cast<std::size_t>(i)] = acc / static_cast<float>(channels);
    }
    return mono;
}

AudioBuffer loadWav(const std::string& path) {
    unsigned int  channels   = 0;
    unsigned int  sampleRate = 0;
    drwav_uint64  frames     = 0;
    float* data = drwav_open_file_and_read_pcm_frames_f32(path.c_str(), &channels, &sampleRate,
                                                          &frames, nullptr);
    if (!data)
        throw std::runtime_error("AudioFile: cannot decode WAV: " + path);
    AudioBuffer buf;
    buf.sampleRate = sampleRate;
    buf.samples    = downmix(data, frames, channels);
    drwav_free(data, nullptr);
    return buf;
}

#ifdef VPCORE_WITH_MP3
AudioBuffer loadMp3(const std::string& path) {
    drmp3_config config{};
    drmp3_uint64 frames = 0;
    float* data = drmp3_open_file_and_read_pcm_frames_f32(path.c_str(), &config, &frames, nullptr);
    if (!data)
        throw std::runtime_error("AudioFile: cannot decode MP3: " + path);
    AudioBuffer buf;
    buf.sampleRate = config.sampleRate;
    buf.samples    = downmix(data, frames, config.channels);
    drmp3_free(data, nullptr);
    return buf;
}
#endif

} // namespace

AudioBuffer loadAudioMono(const std::string& path) {
    if (endsWithCI(path, ".wav"))
        return loadWav(path);
    if (endsWithCI(path, ".mp3")) {
#ifdef VPCORE_WITH_MP3
        return loadMp3(path);
#else
        throw std::runtime_error("AudioFile: MP3 support disabled (VPCORE_WITH_MP3 off): " + path);
#endif
    }
    throw std::runtime_error("AudioFile: unsupported extension: " + path);
}

AudioBuffer resampleLinear(const AudioBuffer& in, double targetRate) {
    if (in.sampleRate <= 0.0 || targetRate <= 0.0)
        throw std::invalid_argument("resampleLinear: invalid sample rate");
    if (std::abs(in.sampleRate - targetRate) < 1e-9)
        return in;

    const double ratio = targetRate / in.sampleRate;
    const std::size_t outN =
        static_cast<std::size_t>(std::llround(static_cast<double>(in.samples.size()) * ratio));
    AudioBuffer out;
    out.sampleRate = targetRate;
    out.samples.resize(outN);
    for (std::size_t i = 0; i < outN; ++i) {
        const double srcPos = static_cast<double>(i) / ratio;
        const std::size_t i0 = static_cast<std::size_t>(srcPos);
        const double frac    = srcPos - static_cast<double>(i0);
        const float a = in.samples[std::min(i0, in.samples.size() - 1)];
        const float b = in.samples[std::min(i0 + 1, in.samples.size() - 1)];
        out.samples[i] = static_cast<float>(a + (b - a) * frac);
    }
    return out;
}

} // namespace vpcore
