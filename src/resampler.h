#pragma once

#include <cstddef>
#include <vector>

namespace tiny {

// Streaming band-limited resampler (windowed sinc) from an arbitrary sample rate to
// 16 kHz mono float. A 7.6 kHz low-pass keeps speech-band content clean before decimation.
class SincResampler {
public:
    explicit SincResampler(int srcRate = 48000, int dstRate = 16000);

    void reset(int srcRate, int dstRate = 16000);
    // Processes n mono samples and replaces `out` with the resampled result.
    void process(const float* in, size_t n, std::vector<float>& out);
    // Flushes the remaining tail (call at end of a finite stream).
    void flush(std::vector<float>& out);

    int sourceRate() const { return srcRate_; }
    bool passthrough() const { return passthrough_; }

private:
    int srcRate_ = 48000;
    int dstRate_ = 16000;
    bool passthrough_ = false;
    double step_ = 1.0;
    double fc_ = 0.0;      // cutoff relative to source rate (cycles/sample)
    int half_ = 16;        // kernel half-width in source samples
    std::vector<float> buf_;
    double pos_ = 0.0;

    void configure(int srcRate, int dstRate);
    float sampleAt(double center) const;
};

}  // namespace tiny
