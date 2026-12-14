// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/media/AudioMixer.hpp"
#include "canawesome/media/Denoiser.hpp"
#include "canawesome/media/VoiceClarity.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <random>
#include <vector>

using namespace canawesome::media;

namespace {

constexpr int kRate = 48000;

// Mono: steady hiss throughout, and a 440 Hz tone from 1 s to 2 s. Three seconds.
std::vector<float> hissAndTone()
{
    std::mt19937 rng(7);
    std::normal_distribution<float> hiss(0.0f, 0.02f);
    std::vector<float> s(3 * kRate);
    for (std::size_t i = 0; i < s.size(); ++i) {
        s[i] = hiss(rng);
        if (i >= kRate && i < 2 * kRate) s[i] += 0.4f * static_cast<float>(std::sin(2 * std::numbers::pi * 440.0 * static_cast<double>(i) / kRate));
    }
    return s;
}

double rms(const std::vector<float>& s, std::size_t from, std::size_t to)
{
    double sum = 0;
    for (std::size_t i = from; i < to; ++i) sum += static_cast<double>(s[i]) * s[i];
    return std::sqrt(sum / static_cast<double>(to - from));
}

double db(double ratio)
{
    return 20 * std::log10(ratio);
}

// A file holding hissAndTone() (mono, repeated on every channel).
class SignalReader final : public AudioReader {
public:
    SignalReader(std::vector<float> s, int channels) : s_(std::move(s)), channels_(channels) {}
    [[nodiscard]] int streams() const override { return 1; }
    void seek(std::int64_t ns) override { pos_ = ns * kRate / 1'000'000'000; }
    void read(float* out, int frames) override
    {
        for (int f = 0; f < frames; ++f, ++pos_) {
            const float v = pos_ >= 0 && pos_ < static_cast<std::int64_t>(s_.size()) ? s_[static_cast<std::size_t>(pos_)] : 0.0f;
            for (int c = 0; c < channels_; ++c) out[f * channels_ + c] = v;
        }
    }

private:
    std::vector<float> s_;
    int channels_;
    std::int64_t pos_ = 0;
};

} // namespace

TEST_CASE("the FFT and its inverse give back the input")
{
    std::vector<std::complex<float>> x(64);
    for (std::size_t i = 0; i < x.size(); ++i) x[i] = {static_cast<float>(std::sin(0.3 * static_cast<double>(i))), 0.0f};
    const auto original = x;
    fft(x, false);
    fft(x, true);
    for (std::size_t i = 0; i < x.size(); ++i) CHECK(std::abs(x[i] / 64.0f - original[i]) < 1e-5f);
}

TEST_CASE("noise removal turns the hiss down and leaves the speech, on time")
{
    const std::vector<float> in = hissAndTone();
    const std::vector<float> noise = Denoiser::profile(in.data(), in.size(), 1);
    REQUIRE(noise.size() == static_cast<std::size_t>(Denoiser::kBins));
    CHECK(Denoiser::profile(in.data(), 100, 1).empty());

    Denoiser d(1, noise, 1.0);
    std::vector<float> out(in.size());
    d.process(in.data(), out.data(), in.size());
    // out[i] is in[i - kLatency].
    const std::size_t lag = Denoiser::kLatency;
    const double hissBefore = rms(in, 10000, 40000);
    const double hissAfter = rms(out, 10000 + lag, 40000 + lag);
    CHECK(db(hissAfter / hissBefore) < -15.0);
    const double toneBefore = rms(in, kRate + 4800, 2 * kRate - 4800);
    const double toneAfter = rms(out, kRate + 4800 + lag, 2 * kRate - 4800 + lag);
    CHECK(std::abs(db(toneAfter / toneBefore)) < 1.0);
    // In step with the input: the tone, delayed by the latency, matches closely.
    double err = 0;
    for (std::size_t i = kRate + 4800; i < 2 * kRate - 4800; ++i) err += std::abs(out[i + lag] - in[i]);
    CHECK(err / (kRate - 9600) < 0.03);
}

TEST_CASE("a gentle setting removes less")
{
    const std::vector<float> in = hissAndTone();
    const std::vector<float> noise = Denoiser::profile(in.data(), in.size(), 1);
    std::vector<float> gentle(in.size());
    std::vector<float> strong(in.size());
    Denoiser(1, noise, 0.0).process(in.data(), gentle.data(), in.size());
    Denoiser(1, noise, 1.0).process(in.data(), strong.data(), in.size());
    CHECK(rms(gentle, 10000, 40000) > 2 * rms(strong, 10000, 40000));
}

TEST_CASE("the mixer removes a clip's noise without moving its sound, also after a jump")
{
    const std::vector<float> signal = hissAndTone();
    auto open = [&signal](const std::string&, int, int channels, bool) -> std::unique_ptr<AudioReader> {
        return std::make_unique<SignalReader>(signal, channels);
    };
    MixClip clip{"a", 0, 0, 3'000'000'000, 1.0, 0, 0};
    clip.denoise = 1.0;
    AudioMixer mixer({clip}, kRate, 2, open);
    // Jump into the middle of the tone and compare with the file at the same place.
    mixer.seek(1'500'000'000);
    std::vector<float> out(4800 * 2);
    mixer.mix(out.data(), 4800);
    double err = 0;
    for (std::size_t i = 0; i < 4800; ++i) err += std::abs(out[i * 2] - signal[kRate + kRate / 2 + i]);
    CHECK(err / 4800 < 0.03);
    // And the hiss before it is quieter than in the file.
    mixer.seek(200'000'000);
    std::vector<float> hiss(9600 * 2);
    mixer.mix(hiss.data(), 9600);
    double sum = 0;
    for (std::size_t i = 0; i < 9600; ++i) sum += static_cast<double>(hiss[i * 2]) * hiss[i * 2];
    CHECK(db(std::sqrt(sum / 9600) / rms(signal, 9600, 19200)) < -12.0);
}

TEST_CASE("voice clarity takes out rumble and lifts the presence range", "[media][clarity]")
{
    const auto gainAt = [](double hz, double amount) {
        constexpr int rate = 48000;
        std::vector<float> s(static_cast<std::size_t>(rate) * 2); // 1 s, stereo
        for (std::size_t i = 0; i < s.size() / 2; ++i) {
            const auto v = static_cast<float>(0.25 * std::sin(2 * std::numbers::pi * hz * static_cast<double>(i) / rate));
            s[2 * i] = s[2 * i + 1] = v;
        }
        VoiceClarity eq(rate, 2, amount);
        eq.process(s.data(), s.size() / 2);
        float peak = 0; // over the second half, once the filters settle
        for (std::size_t i = s.size() / 2; i < s.size(); ++i) peak = std::max(peak, std::fabs(s[i]));
        return peak / 0.25f;
    };
    CHECK(gainAt(40, 1) < 0.25f);                                // rumble: down more than 12 dB
    CHECK(gainAt(3000, 1) == Catch::Approx(1.778).margin(0.03)); // presence: +5 dB
    CHECK(gainAt(250, 1) == Catch::Approx(0.75).margin(0.05));   // mud: about -3 dB (the high-pass adds a little)
    CHECK(gainAt(1000, 0) == Catch::Approx(1.0).margin(0.01));   // amount 0: only the rumble filter
    CHECK(gainAt(3000, 0) == Catch::Approx(1.0).margin(0.01));
}
