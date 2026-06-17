// Audio decoding behind a tiny interface. WAV and MP3 are decoded to mono float
// PCM via the vendored dr_libs (public domain); the dependency stays in the .cpp
// so vpcore's public surface remains dependency-free.
#pragma once

#include <string>
#include <vector>

namespace vpcore {

struct AudioBuffer {
    std::vector<float> samples;       // mono
    double             sampleRate = 0.0;

    double durationSec() const {
        return sampleRate > 0.0 ? static_cast<double>(samples.size()) / sampleRate : 0.0;
    }
};

// Loads an audio file (.wav or .mp3) as mono float PCM at its native sample rate.
// Multi-channel input is downmixed by averaging. Throws std::runtime_error on
// failure or on an unsupported/disabled format.
AudioBuffer loadAudioMono(const std::string& path);

// Resamples a mono buffer to targetRate using linear interpolation. Adequate for
// test fixtures; the realtime path runs at the device rate and does not resample.
AudioBuffer resampleLinear(const AudioBuffer& in, double targetRate);

} // namespace vpcore
