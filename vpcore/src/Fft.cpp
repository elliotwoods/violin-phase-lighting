#include "vpcore/Fft.h"

// pocketfft's internal thread pool triggers C4324 (struct padded for alignment)
// under MSVC /W4; harmless in vendored third-party code.
#if defined(_MSC_VER)
#  pragma warning(push)
#  pragma warning(disable : 4324)
#endif
#include "pocketfft/pocketfft_hdronly.h"
#if defined(_MSC_VER)
#  pragma warning(pop)
#endif

#include <cmath>
#include <stdexcept>

namespace vpcore {
namespace {

constexpr double kPi = 3.14159265358979323846;

bool isPowerOfTwo(int n) { return n > 0 && (n & (n - 1)) == 0; }

// Iterative in-place radix-2 complex FFT (decimation in time).
class Radix2Fft : public IRealFft {
public:
    explicit Radix2Fft(int n) : n_(n) {
        if (!isPowerOfTwo(n))
            throw std::invalid_argument("FFT size must be a power of two");
        // Precompute bit-reversal permutation and twiddle factors.
        int bits = 0;
        while ((1 << bits) < n_)
            ++bits;
        bits_ = bits;
        rev_.resize(static_cast<std::size_t>(n_));
        for (int i = 0; i < n_; ++i) {
            int r = 0;
            for (int b = 0; b < bits_; ++b)
                if (i & (1 << b))
                    r |= 1 << (bits_ - 1 - b);
            rev_[static_cast<std::size_t>(i)] = r;
        }
        // Twiddles for each stage: w = exp(-2pi i k / m).
        twiddles_.resize(static_cast<std::size_t>(n_ / 2));
        for (int k = 0; k < n_ / 2; ++k)
            twiddles_[static_cast<std::size_t>(k)] =
                std::polar(1.0, -2.0 * kPi * k / n_);
    }

    int size() const override { return n_; }

    void forward(const float* timeIn, std::complex<float>* freqOut) const override {
        std::vector<std::complex<double>> a(static_cast<std::size_t>(n_));
        for (int i = 0; i < n_; ++i)
            a[static_cast<std::size_t>(rev_[static_cast<std::size_t>(i)])] =
                std::complex<double>(timeIn[i], 0.0);

        for (int len = 2; len <= n_; len <<= 1) {
            const int half = len >> 1;
            const int step = n_ / len; // index into precomputed twiddles
            for (int i = 0; i < n_; i += len) {
                for (int j = 0; j < half; ++j) {
                    const std::complex<double> w = twiddles_[static_cast<std::size_t>(j * step)];
                    const std::complex<double> u = a[static_cast<std::size_t>(i + j)];
                    const std::complex<double> v = a[static_cast<std::size_t>(i + j + half)] * w;
                    a[static_cast<std::size_t>(i + j)]        = u + v;
                    a[static_cast<std::size_t>(i + j + half)] = u - v;
                }
            }
        }

        const int bins = n_ / 2 + 1;
        for (int i = 0; i < bins; ++i)
            freqOut[i] = std::complex<float>(static_cast<float>(a[static_cast<std::size_t>(i)].real()),
                                             static_cast<float>(a[static_cast<std::size_t>(i)].imag()));
    }

private:
    int                                n_ = 0;
    int                                bits_ = 0;
    std::vector<int>                   rev_;
    std::vector<std::complex<double>>  twiddles_;
};

// pocketfft-backed real FFT (BSD-3, third_party/pocketfft). Computes in double and
// casts to complex<float>, mirroring Radix2Fft's internal precision so golden output
// matches to float tolerance. fct=1.0 keeps the transform unnormalised (same as
// Radix2Fft), and pocketfft's forward sign (exp(-2*pi*i...)) matches our twiddles.
// Unlike Radix2Fft it accepts any size, not just powers of two.
class PocketFft : public IRealFft {
public:
    explicit PocketFft(int n) : n_(n) {
        if (n_ <= 0)
            throw std::invalid_argument("FFT size must be positive");
    }

    int size() const override { return n_; }

    void forward(const float* timeIn, std::complex<float>* freqOut) const override {
        const std::size_t n = static_cast<std::size_t>(n_);
        std::vector<double> in(n);
        for (std::size_t i = 0; i < n; ++i)
            in[i] = static_cast<double>(timeIn[i]);

        const std::size_t bins = n / 2 + 1;
        std::vector<std::complex<double>> out(bins);

        const pocketfft::shape_t  shape{n};
        const pocketfft::stride_t strideIn{static_cast<std::ptrdiff_t>(sizeof(double))};
        const pocketfft::stride_t strideOut{
            static_cast<std::ptrdiff_t>(sizeof(std::complex<double>))};
        pocketfft::r2c(shape, strideIn, strideOut, /*axis=*/0, pocketfft::FORWARD,
                       in.data(), out.data(), /*fct=*/1.0);

        for (std::size_t i = 0; i < bins; ++i)
            freqOut[i] = std::complex<float>(static_cast<float>(out[i].real()),
                                             static_cast<float>(out[i].imag()));
    }

private:
    int n_ = 0;
};

} // namespace

void IRealFft::magnitude(const float* timeIn, std::vector<float>& magOut) const {
    const int bins = size() / 2 + 1;
    std::vector<std::complex<float>> freq(static_cast<std::size_t>(bins));
    forward(timeIn, freq.data());
    magOut.resize(static_cast<std::size_t>(bins));
    for (int i = 0; i < bins; ++i)
        magOut[static_cast<std::size_t>(i)] = std::abs(freq[static_cast<std::size_t>(i)]);
}

std::unique_ptr<IRealFft> makeRealFft(int size) {
    return std::make_unique<PocketFft>(size);
}

} // namespace vpcore
