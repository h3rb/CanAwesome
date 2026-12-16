// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/media/AudioMixer.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <vector>

using namespace canawesome::media;

namespace {

// A file whose every sample is its position in the file in seconds, times `scale` (so reads show where they
// came from), or a file with no sound.
class FakeReader final : public AudioReader {
public:
    FakeReader(double scale, int streams, int rate, int channels) : scale_(scale), streams_(streams), rate_(rate), channels_(channels) {}
    [[nodiscard]] int streams() const override { return streams_; }
    void seek(std::int64_t ns) override
    {
        pos_ = ns * rate_ / 1'000'000'000;
        ++seeks;
    }
    void read(float* out, int frames) override
    {
        for (int f = 0; f < frames; ++f, ++pos_) {
            for (int c = 0; c < channels_; ++c) out[f * channels_ + c] = static_cast<float>(scale_ * static_cast<double>(pos_) / rate_);
        }
    }
    int seeks = 0;

private:
    double scale_;
    int streams_;
    int rate_;
    int channels_;
    std::int64_t pos_ = 0;
};

constexpr int kRate = 1000; // 1 ms per sample keeps the arithmetic readable

// A file of a 440 Hz tone at amplitude 0.5.
class ToneReader final : public AudioReader {
public:
    ToneReader(int rate, int channels) : rate_(rate), channels_(channels) {}
    [[nodiscard]] int streams() const override { return 1; }
    void seek(std::int64_t ns) override { pos_ = ns * rate_ / 1'000'000'000; }
    void read(float* out, int frames) override
    {
        for (int f = 0; f < frames; ++f, ++pos_) {
            const auto v = static_cast<float>(0.5 * std::sin(2 * 3.14159265358979 * 440.0 * static_cast<double>(pos_) / rate_));
            for (int c = 0; c < channels_; ++c) out[f * channels_ + c] = v;
        }
    }

private:
    int rate_;
    int channels_;
    std::int64_t pos_ = 0;
};

// The pitch of the first channel of `out` (interleaved stereo), in Hz, from its upward zero crossings.
double pitchOf(const std::vector<float>& out, int rate)
{
    int first = -1, last = -1, count = 0;
    for (std::size_t i = 2; i < out.size(); i += 2) {
        if (out[i - 2] < 0 && out[i] >= 0) {
            const int frame = static_cast<int>(i / 2);
            if (first < 0) first = frame;
            last = frame;
            ++count;
        }
    }
    return count > 1 ? static_cast<double>(count - 1) * rate / (last - first) : 0;
}

double rmsOf(const std::vector<float>& out)
{
    double sum = 0;
    for (std::size_t i = 0; i < out.size(); i += 2) sum += static_cast<double>(out[i]) * out[i];
    return std::sqrt(sum / static_cast<double>(out.size() / 2));
}

AudioMixer::Opener fakes(std::map<std::string, int>* opened = nullptr)
{
    return [opened](const std::string& path, int rate, int channels, bool) -> std::unique_ptr<AudioReader> {
        if (opened != nullptr) ++(*opened)[path];
        if (path == "missing") throw std::runtime_error("no such file");
        return std::make_unique<FakeReader>(0.1, path == "silent" ? 0 : 1, rate, channels);
    };
}

std::vector<float> mixed(AudioMixer& m, int frames)
{
    std::vector<float> out(static_cast<std::size_t>(frames) * 2);
    m.mix(out.data(), frames);
    return out;
}

} // namespace

TEST_CASE("the mixer places each clip's sound on the timeline", "[media][mixer]")
{
    // 1 s of the file from 2 s in, at 0.5 s on the timeline.
    AudioMixer m({{"a", 500'000'000, 2'000'000'000, 1'000'000'000}}, kRate, 2, fakes());
    m.seek(0);
    const auto out = mixed(m, 2000);
    CHECK(out[2 * 499] == 0.0f);                              // before the clip
    CHECK(out[2 * 500] == Catch::Approx(0.2).margin(1e-6));   // its first sample: 2 s into the file
    CHECK(out[2 * 500 + 1] == out[2 * 500]);                   // both channels
    CHECK(out[2 * 1499] == Catch::Approx(0.2999).margin(1e-6));
    CHECK(out[2 * 1500] == 0.0f);                             // after it
    CHECK(m.positionNs() == 2'000'000'000);
}

TEST_CASE("a ducked clip is turned down while the others are heard", "[media][mixer]")
{
    // Steady files: music at 0.1, a voice at 0.2.
    class Steady final : public AudioReader {
    public:
        Steady(float level, int channels) : level_(level), channels_(channels) {}
        [[nodiscard]] int streams() const override { return 1; }
        void seek(std::int64_t) override {}
        void read(float* out, int frames) override { std::fill(out, out + frames * channels_, level_); }

    private:
        float level_;
        int channels_;
    };
    const AudioMixer::Opener steady = [](const std::string& path, int, int channels, bool) -> std::unique_ptr<AudioReader> {
        return std::make_unique<Steady>(path == "voice" ? 0.2f : 0.1f, channels);
    };
    // Music over the whole 8 s, the voice from 2 s to 4 s.
    AudioMixer m({{"music", 0, 0, 8'000'000'000}, {"voice", 2'000'000'000, 0, 2'000'000'000}}, kRate, 2, steady);
    m.setDucked({true, false});
    m.seek(0);
    const auto out = mixed(m, 8000);
    const auto at = [&](double s) { return out[2 * static_cast<std::size_t>(s * kRate)]; };
    CHECK(at(1.0) == Catch::Approx(0.1));                          // music alone, untouched
    CHECK(at(3.5) == Catch::Approx(0.2 + 0.1 * AudioMixer::kDuckGain).margin(1e-3)); // under the voice
    CHECK(at(4.2) == Catch::Approx(0.1 * AudioMixer::kDuckGain).margin(1e-3));       // held through a short gap
    CHECK(at(4.6) > at(4.4));                                      // then back up, gradually
    CHECK(at(4.6) < 0.1f);
    CHECK(at(7.9) == Catch::Approx(0.1).margin(1e-3));

    // Not ducked: the music stays where it is.
    AudioMixer plain({{"music", 0, 0, 8'000'000'000}, {"voice", 2'000'000'000, 0, 2'000'000'000}}, kRate, 2, steady);
    plain.seek(3'000'000'000);
    CHECK(mixed(plain, 10)[0] == Catch::Approx(0.3));
}

TEST_CASE("the mixer applies volume and fades, and sums clips", "[media][mixer]")
{
    MixClip faded{"a", 0, 0, 1'000'000'000, 0.5, 100'000'000, 0};
    MixClip other{"b", 0, 10'000'000'000, 1'000'000'000}; // 1.0 + t/10: loud enough for the limiter
    AudioMixer m({faded}, kRate, 2, fakes());
    m.seek(0);
    const auto out = mixed(m, 1000);
    CHECK(out[2 * 50] == Catch::Approx(0.5 * 0.5 * 0.005).margin(1e-6)); // halfway through the fade-in
    CHECK(out[2 * 500] == Catch::Approx(0.5 * 0.05).margin(1e-6));
    AudioMixer sum({faded, other}, kRate, 2, fakes());
    sum.seek(0);
    for (float v : mixed(sum, 1000)) CHECK(v <= 1.0f); // limited, never over full scale
}

TEST_CASE("the mixer seeks into the middle of a clip and skips files it cannot use", "[media][mixer]")
{
    std::map<std::string, int> opened;
    AudioMixer m({{"a", 0, 0, 2'000'000'000}, {"missing", 0, 0, 2'000'000'000}, {"silent", 0, 0, 2'000'000'000},
                  {"later", 5'000'000'000, 0, 1'000'000'000}},
                 kRate, 2, fakes(&opened));
    m.seek(1'000'000'000);
    // Files under the playhead open on seek; the later one waits.
    CHECK(opened["a"] == 1);
    CHECK(opened["missing"] == 1);
    CHECK(opened["silent"] == 1);
    CHECK(opened.count("later") == 0);
    const auto out = mixed(m, 10);
    CHECK(out[0] == Catch::Approx(0.1).margin(1e-6)); // 1 s into "a"
    m.seek(1'500'000'000);
    CHECK(mixed(m, 1)[0] == Catch::Approx(0.15).margin(1e-6));
    CHECK(opened["missing"] == 1); // not tried again
}

TEST_CASE("a clip played faster or slower keeps its pitch", "[media][mixer]")
{
    constexpr int kToneRate = 48000;
    const AudioMixer::Opener tone = [](const std::string&, int rate, int channels, bool) { return std::make_unique<ToneReader>(rate, channels); };
    for (const double speed : {2.0, 0.5, 1.5, 4.0}) {
        MixClip c{"tone", 0, 0, 4'000'000'000};
        c.speed = speed;
        AudioMixer m({c}, kToneRate, 2, tone);
        m.seek(0);
        // In blocks, as playback asks for it.
        std::vector<float> out;
        for (int i = 0; i < 100; ++i) {
            const auto block = mixed(m, 480);
            out.insert(out.end(), block.begin(), block.end());
        }
        CHECK(pitchOf(out, kToneRate) == Catch::Approx(440).margin(4));
        CHECK(rmsOf(out) == Catch::Approx(0.5 / std::sqrt(2.0)).epsilon(0.08));
        // No clicks where the windows overlap: no step bigger than the tone's own steepest (0.029).
        float steepest = 0;
        for (std::size_t i = 2; i < out.size(); i += 2) steepest = std::max(steepest, std::abs(out[i] - out[i - 2]));
        CHECK(steepest < 0.04f);
        // After a jump too.
        m.seek(1'000'000'000);
        CHECK(pitchOf(mixed(m, 9600), kToneRate) == Catch::Approx(440).margin(4));
    }
    // Like a tape, the pitch follows the speed.
    MixClip tape{"tone", 0, 0, 4'000'000'000};
    tape.speed = 2.0;
    tape.keepPitch = false;
    AudioMixer m({tape}, kToneRate, 2, tone);
    m.seek(0);
    CHECK(pitchOf(mixed(m, 48000), kToneRate) == Catch::Approx(880).margin(8));
}

TEST_CASE("the mixer plays a clip faster or slower", "[media][mixer]")
{
    // Twice as fast: each timeline sample is the average of the two file samples it covers.
    MixClip fast{"a", 0, 0, 500'000'000};
    fast.speed = 2.0;
    fast.keepPitch = false; // like a tape: easy to follow sample by sample
    AudioMixer m({fast}, kRate, 2, fakes());
    m.seek(0);
    auto out = mixed(m, 150);
    CHECK(out[2 * 100] == Catch::Approx(0.1 * 200.5 / kRate).margin(1e-6));
    out = mixed(m, 150); // carries on where it stopped
    CHECK(out[2 * 50] == Catch::Approx(0.1 * 400.5 / kRate).margin(1e-6));
    m.seek(250'000'000);
    out = mixed(m, 10);
    CHECK(out[0] == Catch::Approx(0.1 * 500.5 / kRate).margin(1e-6));

    // Half as fast: between the two nearest file samples.
    MixClip slow{"a", 0, 1'000'000'000, 2'000'000'000};
    slow.speed = 0.5;
    slow.keepPitch = false;
    AudioMixer s({slow}, kRate, 2, fakes());
    s.seek(0);
    out = mixed(s, 200);
    CHECK(out[2 * 101] == Catch::Approx(0.1 * (1000 + 50.5) / kRate).margin(1e-6));
    CHECK(out[2 * 101 + 1] == out[2 * 101]);
}

TEST_CASE("the mixer adds a tick at each click, wherever the block boundaries fall", "[media][mixer]")
{
    constexpr int kTickRate = 1000; // a sample a millisecond
    AudioMixer mixer({}, kTickRate, 1);
    mixer.setClicks({100'000'000, 20'000'000}); // 100 ms and 20 ms, out of order
    const std::vector<float> tick = AudioMixer::clickSound(kTickRate);
    REQUIRE(tick.size() == 15);
    std::vector<float> out(200);
    mixer.mix(out.data(), 7); // odd block sizes, so ticks straddle blocks
    for (int at = 7; at < 200;) {
        const int n = std::min(13, 200 - at);
        mixer.mix(out.data() + at, n);
        at += n;
    }
    for (int i = 0; i < 200; ++i) {
        float want = 0;
        if (i >= 20 && i < 35) want = tick[static_cast<std::size_t>(i - 20)];
        if (i >= 100 && i < 115) want = tick[static_cast<std::size_t>(i - 100)];
        CHECK(out[static_cast<std::size_t>(i)] == Catch::Approx(want).margin(1e-6));
    }
    float loudest = 0;
    for (float v : AudioMixer::clickSound(48000)) loudest = std::max(loudest, std::abs(v));
    CHECK(loudest > 0.2f);
    CHECK(loudest <= AudioMixer::kClickGain);

    // From a seek into the middle of a tick.
    mixer.seek(25'000'000);
    std::vector<float> rest(10);
    mixer.mix(rest.data(), 10);
    CHECK(rest[0] == Catch::Approx(tick[5]).margin(1e-6));
}

TEST_CASE("a clip's sound effects run on its whole sound, once, before its volume", "[media][mixer][sound]")
{
    AudioMixer::clearRenderCache();
    // 1 s of the file from 2 s in, at 0.5 s on the timeline, reversed then made 6 dB quieter, at half volume.
    MixClip c{"a", 500'000'000, 2'000'000'000, 1'000'000'000};
    c.volume = 0.5;
    c.effects = {{"reverse", {}}, {"amplify", {{"gain", -6.0206}}}, {"tone", {}}, {"no-such-effect", {}}};
    const int before = AudioMixer::renderCount();
    std::vector<float> out;
    {
        AudioMixer m({c}, kRate, 2, fakes());
        m.seek(0);
        out = mixed(m, 2000);
    }
    CHECK(AudioMixer::renderCount() == before + 1);
    CHECK(out[2 * 499] == 0.0f);
    // Reversed: the clip starts with the file's last sample (2.999 s × 0.1), halved by the effect and by the volume.
    CHECK(out[2 * 500] == Catch::Approx(0.2999 * 0.25).margin(1e-4));
    CHECK(out[2 * 1499] == Catch::Approx(0.2 * 0.25).margin(1e-4));
    CHECK(out[2 * 1500] == 0.0f); // the generator and the unknown effect were left out: same length, no tone after

    // Another mixer of the same clip, with another volume, takes it from the cache; from the middle as well.
    c.volume = 1.0;
    {
        AudioMixer m({c}, kRate, 2, fakes());
        m.seek(1'000'000'000);
        const auto again = mixed(m, 10);
        CHECK(again[0] == Catch::Approx((0.2999 - 0.05) * 0.5).margin(1e-4));
    }
    CHECK(AudioMixer::renderCount() == before + 1);

    // Changed params: rendered again.
    c.effects[1].params["gain"] = 0;
    {
        AudioMixer m({c}, kRate, 2, fakes());
        m.seek(0);
        const auto louder = mixed(m, 1000);
        CHECK(louder[2 * 500] == Catch::Approx(0.2999).margin(1e-4));
    }
    CHECK(AudioMixer::renderCount() == before + 2);

    // A clip whose only effects cannot run on the timeline plays as it is, without a render.
    MixClip plain{"a", 0, 2'000'000'000, 1'000'000'000};
    plain.effects = {{"tone", {}}};
    AudioMixer m({plain}, kRate, 2, fakes());
    m.seek(0);
    CHECK(mixed(m, 10)[0] == Catch::Approx(0.2).margin(1e-6));
    CHECK(AudioMixer::renderCount() == before + 2);
}
