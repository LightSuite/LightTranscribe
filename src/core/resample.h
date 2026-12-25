#pragma once
// Streaming mono resampler to 16 kHz (windowed sinc, one filter per phase).
#include <cstddef>
#include <vector>

class Resampler {
public:
    static constexpr int kOut = 16000;
    bool init(int in_rate);
    void push(const float* in, size_t count, std::vector<float>& out);
    void finish(std::vector<float>& out); // the samples that the filter still holds

private:
    void drain(std::vector<float>& out);
    int up_ = 1, down_ = 1, half_ = 0, phase_ = 0;
    size_t pos_ = 0;         // centre of the filter in buf_
    long long in_total_ = 0; // real samples received
    long long out_total_ = 0;
    std::vector<float> taps_; // up_ filters of 2 * half_ + 1
    std::vector<float> buf_;
};
