#include "core/resample.h"

#include <cmath>

static int gcd(int a, int b) { return b ? gcd(b, a % b) : a; }

bool Resampler::init(int in_rate)
{
    if (in_rate < 4000 || in_rate > 384000)
        return false;
    const int g = gcd(in_rate, kOut);
    up_ = kOut / g;
    down_ = in_rate / g;
    const double pi = 3.14159265358979323846;
    const double ratio = in_rate > kOut ? double(kOut) / in_rate : 1.0;
    const double cut = 0.92 * ratio; // of the Nyquist frequency of the input
    half_ = int(std::ceil(24 / ratio));
    const int n = 2 * half_ + 1;
    taps_.assign(size_t(up_) * n, 0.f);
    for (int p = 0; p < up_; ++p) {
        double sum = 0;
        std::vector<double> t(n);
        for (int i = 0; i < n; ++i) {
            const double x = i - half_ - double(p) / up_;
            const double w = x / (half_ + 1);
            const double win = std::fabs(w) >= 1 ? 0 : 0.42 + 0.5 * std::cos(pi * w) + 0.08 * std::cos(2 * pi * w);
            t[i] = win * (std::fabs(x) < 1e-9 ? cut : std::sin(pi * cut * x) / (pi * x));
            sum += t[i];
        }
        for (int i = 0; i < n; ++i)
            taps_[size_t(p) * n + i] = float(t[i] / sum);
    }
    buf_.assign(half_, 0.f);
    pos_ = size_t(half_);
    phase_ = 0;
    in_total_ = out_total_ = 0;
    return true;
}

void Resampler::drain(std::vector<float>& out)
{
    const int n = 2 * half_ + 1;
    while (pos_ + half_ < buf_.size()) {
        const float* t = &taps_[size_t(phase_) * n];
        const float* b = &buf_[pos_ - half_];
        float acc = 0;
        for (int i = 0; i < n; ++i)
            acc += t[i] * b[i];
        out.push_back(acc);
        ++out_total_;
        phase_ += down_;
        pos_ += size_t(phase_ / up_);
        phase_ %= up_;
    }
    size_t drop = pos_ - half_;
    if (drop > buf_.size())
        drop = buf_.size();
    buf_.erase(buf_.begin(), buf_.begin() + std::ptrdiff_t(drop));
    pos_ -= drop;
}

void Resampler::push(const float* in, size_t count, std::vector<float>& out)
{
    buf_.insert(buf_.end(), in, in + count);
    in_total_ += (long long)count;
    drain(out);
}

void Resampler::finish(std::vector<float>& out)
{
    const long long want = (in_total_ * up_ + down_ - 1) / down_;
    const long long before = out_total_;
    const size_t at = out.size();
    buf_.insert(buf_.end(), size_t(half_) + down_ / up_ + 2, 0.f);
    drain(out);
    if (out_total_ > want && want >= before)
        out.resize(at + size_t(want - before));
}
