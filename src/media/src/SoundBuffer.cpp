// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/media/SoundBuffer.hpp"

#include <cmath>
#include <numbers>

namespace canawesome::media {

namespace {

constexpr int kTaps = 32;          // filter half-length, input frames
constexpr int kPhases = 512;       // table steps per input frame
constexpr double kKaiserBeta = 9.0; // about -90 dB stopband

double besselI0(double x)
{
    double sum = 1, term = 1;
    for (int k = 1; k < 40; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < sum * 1e-12) break;
    }
    return sum;
}

// The prototype filter, sinc(u) under a Kaiser window, for u from -kTaps to +kTaps, kPhases a unit. A
// resampler going down in rate stretches it by 1/fc so its cutoff lands under the output's Nyquist frequency.
const std::vector<float>& table()
{
    static const std::vector<float> t = [] {
        std::vector<float> v(static_cast<std::size_t>(2 * kTaps * kPhases + 2));
        const double i0b = besselI0(kKaiserBeta);
        for (std::size_t i = 0; i < v.size(); ++i) {
            const double u = static_cast<double>(static_cast<int>(i) - kTaps * kPhases) / kPhases;
            const double sinc = std::abs(u) < 1e-9 ? 1.0 : std::sin(std::numbers::pi * u) / (std::numbers::pi * u);
            const double r = u / kTaps;
            const double w = std::abs(r) >= 1 ? 0.0 : besselI0(kKaiserBeta * std::sqrt(1 - r * r)) / i0b;
            v[i] = static_cast<float>(sinc * w);
        }
        return v;
    }();
    return t;
}

} // namespace

SoundBuffer convertChannels(const SoundBuffer& in, int channels)
{
    if (channels <= 0 || in.channels == channels) return in;
    const std::size_t frames = in.frames();
    SoundBuffer out(in.rate, channels, frames);
    const auto ic = static_cast<std::size_t>(in.channels);
    const auto oc = static_cast<std::size_t>(channels);
    for (std::size_t f = 0; f < frames; ++f) {
        const float* src = in.frame(f);
        float* dst = out.frame(f);
        if (ic == 1) {
            for (std::size_t c = 0; c < oc; ++c) dst[c] = src[0];
        } else if (oc == 1) {
            float sum = 0;
            for (std::size_t c = 0; c < ic; ++c) sum += src[c];
            dst[0] = sum / static_cast<float>(ic);
        } else if (ic > oc) {
            // 5.1 order L R C LFE Ls Rs: the centre and surrounds folded into the front pair at -3 dB.
            for (std::size_t c = 0; c < oc; ++c) dst[c] = src[c];
            constexpr float k = 0.7071f;
            if (oc == 2 && ic >= 3) {
                dst[0] += k * src[2];
                dst[1] += k * src[2];
                if (ic >= 6) {
                    dst[0] += k * src[4];
                    dst[1] += k * src[5];
                }
            }
        } else {
            for (std::size_t c = 0; c < oc; ++c) dst[c] = c < ic ? src[c] : 0.0f;
        }
    }
    return out;
}

StreamResampler::StreamResampler(int fromRate, int toRate, int channels)
    : step_(static_cast<double>(fromRate) / static_cast<double>(toRate))
    , fc_((std::min)(1.0, static_cast<double>(toRate) / static_cast<double>(fromRate)) * 0.97)
    , span_(static_cast<int>(std::ceil(kTaps / fc_)))
    , pos_(span_)
    , channels_(channels)
    , same_(fromRate == toRate)
    , history_(static_cast<std::size_t>(span_ * channels), 0.0f)
{
}

void StreamResampler::process(const float* in, std::size_t frames, std::vector<float>& out)
{
    const auto ch = static_cast<std::size_t>(channels_);
    if (same_) {
        out.insert(out.end(), in, in + frames * ch);
        return;
    }
    history_.insert(history_.end(), in, in + frames * ch);
    const std::size_t have = history_.size() / ch;
    const std::vector<float>& t = table();
    const double maxIndex = static_cast<double>(t.size() - 2);
    std::vector<double> acc(ch);
    while (static_cast<std::size_t>(pos_) + static_cast<std::size_t>(span_) < have) {
        const auto base = static_cast<std::ptrdiff_t>(std::floor(pos_));
        const double frac = pos_ - static_cast<double>(base);
        std::fill(acc.begin(), acc.end(), 0.0);
        for (int k = -span_ + 1; k <= span_; ++k) {
            const double tp = (static_cast<double>(k) - frac) * fc_ * kPhases + kTaps * kPhases;
            if (tp < 0 || tp >= maxIndex) continue;
            const auto ti = static_cast<std::size_t>(tp);
            const double tf = tp - static_cast<double>(ti);
            const double h = t[ti] + (t[ti + 1] - t[ti]) * tf;
            const float* x = history_.data() + static_cast<std::size_t>(base + k) * ch;
            for (std::size_t c = 0; c < ch; ++c) acc[c] += h * x[c];
        }
        for (std::size_t c = 0; c < ch; ++c) out.push_back(static_cast<float>(acc[c] * fc_));
        pos_ += step_;
    }
    // Keep a filter's span of past before the next output position.
    const auto keepFrom = static_cast<std::ptrdiff_t>(std::floor(pos_)) - span_;
    if (keepFrom > 0) {
        history_.erase(history_.begin(), history_.begin() + keepFrom * static_cast<std::ptrdiff_t>(ch));
        pos_ -= static_cast<double>(keepFrom);
    }
}

SoundBuffer resample(const SoundBuffer& in, int rate)
{
    if (rate <= 0 || rate == in.rate || in.empty()) {
        SoundBuffer out = in;
        out.rate = rate > 0 ? rate : in.rate;
        return out;
    }
    StreamResampler r(in.rate, rate, in.channels);
    SoundBuffer out(rate, in.channels);
    r.process(in.samples.data(), in.frames(), out.samples);
    const std::size_t tailFrames = r.spanFrames() + 8;
    const std::vector<float> tail(tailFrames * static_cast<std::size_t>(in.channels), 0.0f);
    r.process(tail.data(), tailFrames, out.samples);
    const auto want = static_cast<std::size_t>(std::llround(static_cast<double>(in.frames()) * rate / in.rate));
    out.resize(want);
    return out;
}

SoundBuffer conform(const SoundBuffer& in, int rate, int channels)
{
    return resample(convertChannels(in, channels), rate);
}

} // namespace canawesome::media
