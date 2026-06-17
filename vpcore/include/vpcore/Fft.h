// Real FFT behind a tiny interface so vpcore stays free of any third-party FFT
// (and JUCE) in its public surface. The default implementation is a compact,
// deterministic radix-2 Cooley-Tukey transform (sizes must be powers of two),
// which is plenty for our STFT and keeps the build dependency-free.
#pragma once

#include <complex>
#include <memory>
#include <vector>

namespace vpcore {

class IRealFft {
public:
    virtual ~IRealFft() = default;

    // Transform size N (number of real input samples). Power of two.
    virtual int size() const = 0;

    // Forward transform of N real samples -> N/2+1 complex bins (DC..Nyquist).
    virtual void forward(const float* timeIn, std::complex<float>* freqOut) const = 0;

    // Convenience: fill a magnitude spectrum (N/2+1 values).
    void magnitude(const float* timeIn, std::vector<float>& magOut) const;
};

// Creates a real FFT of the given power-of-two size. Throws if not a power of two.
std::unique_ptr<IRealFft> makeRealFft(int size);

} // namespace vpcore
