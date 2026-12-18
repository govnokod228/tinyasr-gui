#include "resampler.h"

#include <algorithm>
#include <cmath>

namespace tiny {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

SincResampler::SincResampler(int srcRate, int dstRate) {
    configure(srcRate, dstRate);
}

void SincResampler::configure(int srcRate, int dstRate) {
    srcRate_ = srcRate > 0 ? srcRate : 48000;
    dstRate_ = dstRate > 0 ? dstRate : 16000;
    passthrough_ = (srcRate_ == dstRate_);
    step_ = static_cast<double>(srcRate_) / static_cast<double>(dstRate_);
    double cutoffHz = std::min(7600.0, srcRate_ * 0.5 * 0.94);
    fc_ = cutoffHz / static_cast<double>(srcRate_);  // cycles per source sample
    // About 14 zero crossings on each side of the sinc gives a steep, clean transition.
    double h = std::ceil(14.0 / (2.0 * fc_));
    half_ = static_cast<int>(std::clamp(h, 12.0, 160.0));
    buf_.clear();
    pos_ = 0.0;
}

void SincResampler::reset(int srcRate, int dstRate) {
    configure(srcRate, dstRate);
}

float SincResampler::sampleAt(double center) const {
    const int c = static_cast<int>(std::floor(center));
    const int n = static_cast<int>(buf_.size());
    double acc = 0.0;
    const double twoFc = 2.0 * fc_;
    for (int k = -half_ + 1; k <= half_; ++k) {
        int idx = c + k;
        if (idx < 0 || idx >= n) continue;
        double t = center - static_cast<double>(idx);
        double a = std::fabs(t) / static_cast<double>(half_);
        if (a >= 1.0) continue;
        double w = 0.5 + 0.5 * std::cos(kPi * t / static_cast<double>(half_));
        double x = kPi * twoFc * t;
        double s = (std::fabs(x) < 1e-9) ? 1.0 : std::sin(x) / x;
        acc += static_cast<double>(buf_[static_cast<size_t>(idx)]) * (twoFc * s * w);
    }
    return static_cast<float>(acc);
}

void SincResampler::process(const float* in, size_t n, std::vector<float>& out) {
    out.clear();
    if (n == 0) return;
    if (passthrough_) {
        out.assign(in, in + n);
        return;
    }
    double expected = static_cast<double>(n) / step_ + 2.0;
    out.reserve(static_cast<size_t>(expected));
    buf_.insert(buf_.end(), in, in + n);

    const int size = static_cast<int>(buf_.size());
    while (true) {
        int center = static_cast<int>(std::floor(pos_));
        if (center + half_ >= size) break;
        out.push_back(sampleAt(pos_));
        pos_ += step_;
    }

    // Discard source samples no longer needed by any future output sample.
    int center = static_cast<int>(std::floor(pos_));
    int drop = center - half_;
    if (drop > 0) {
        if (drop > static_cast<int>(buf_.size())) drop = static_cast<int>(buf_.size());
        buf_.erase(buf_.begin(), buf_.begin() + drop);
        pos_ -= static_cast<double>(drop);
    }
    if (buf_.size() > 1u << 20) buf_.clear();  // safety guard, should never happen
}

void SincResampler::flush(std::vector<float>& out) {
    out.clear();
    if (passthrough_) return;
    if (buf_.empty()) return;
    const size_t limit = buf_.size();
    // Pad with zeros so the final samples can be reconstructed.
    buf_.insert(buf_.end(), static_cast<size_t>(half_) + 2, 0.0f);
    int guard = 0;
    while (pos_ < static_cast<double>(limit) && guard++ < dstRate_ * 4) {
        out.push_back(sampleAt(pos_));
        pos_ += step_;
    }
    buf_.clear();
    pos_ = 0.0;
}

}  // namespace tiny
