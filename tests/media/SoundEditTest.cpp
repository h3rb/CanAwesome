// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The audio editor's engine: edits and undo, resampling, effects, beat detection and WAV files.
#include "canawesome/media/BeatDetect.hpp"
#include "canawesome/media/SoundBuffer.hpp"
#include "canawesome/media/SoundDocument.hpp"
#include "canawesome/media/SoundFile.hpp"
#include "canawesome/media/SoundFx.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <set>

using namespace canawesome::media;

namespace {

SoundBuffer sine(double freq, double seconds, int rate = 48000, int channels = 2, double amp = 0.5)
{
    SoundBuffer b(rate, channels, static_cast<std::size_t>(seconds * rate));
    for (std::size_t f = 0; f < b.frames(); ++f) {
        const auto v = static_cast<float>(amp * std::sin(2 * std::numbers::pi * freq * static_cast<double>(f) / rate));
        for (int c = 0; c < channels; ++c) b.frame(f)[c] = v;
    }
    return b;
}

// Frames numbered 0, 1, 2... on every channel, so edits can be read back exactly.
SoundBuffer ramp(std::size_t frames, int channels = 2)
{
    SoundBuffer b(48000, channels, frames);
    for (std::size_t f = 0; f < frames; ++f)
        for (int c = 0; c < channels; ++c) b.frame(f)[c] = static_cast<float>(f);
    return b;
}

float peak(const SoundBuffer& b, std::size_t from = 0, std::size_t to = SIZE_MAX)
{
    float p = 0;
    to = (std::min)(to, b.frames());
    for (std::size_t f = from; f < to; ++f)
        for (int c = 0; c < b.channels; ++c) p = (std::max)(p, std::abs(b.frame(f)[c]));
    return p;
}

double rms(const SoundBuffer& b, std::size_t from = 0, std::size_t to = SIZE_MAX)
{
    double s = 0;
    to = (std::min)(to, b.frames());
    for (std::size_t f = from; f < to; ++f) s += static_cast<double>(b.frame(f)[0]) * b.frame(f)[0];
    return std::sqrt(s / static_cast<double>(std::max<std::size_t>(1, to - from)));
}

} // namespace

TEST_CASE("Cut, paste and undo restore the sound exactly", "[sound]")
{
    SoundDocument doc;
    doc.reset(ramp(1000));
    const SoundBuffer clip = doc.copy(100, 200);
    REQUIRE(clip.frames() == 100);
    CHECK(clip.frame(0)[0] == 100.0f);

    doc.erase(100, 200, "Cut");
    CHECK(doc.frames() == 900);
    CHECK(doc.sound().frame(100)[0] == 200.0f);

    const auto span = doc.insert(800, clip, "Paste");
    CHECK(span.from == 800);
    CHECK(span.to == 900);
    CHECK(doc.frames() == 1000);
    CHECK(doc.sound().frame(800)[1] == 100.0f);

    CHECK(doc.undoLabel() == "Paste");
    doc.undo();
    doc.undo();
    CHECK(doc.frames() == 1000);
    for (std::size_t f = 0; f < 1000; ++f) REQUIRE(doc.sound().frame(f)[0] == static_cast<float>(f));
    CHECK_FALSE(doc.modified());

    doc.redo();
    CHECK(doc.frames() == 900);
    CHECK(doc.redoLabel() == "Paste");
    CHECK(doc.modified());
}

TEST_CASE("A crossfaded cut is exactly as short as a plain one", "[sound]")
{
    SoundDocument doc;
    doc.reset(sine(440, 1.0));
    doc.erase(10000, 20000, "Cut", 480);
    CHECK(doc.frames() == 48000 - 10000);
    CHECK(peak(doc.sound()) <= 0.5f + 1e-4f);
}

TEST_CASE("Pasting converts channels and rate to the document's", "[sound]")
{
    SoundDocument doc(48000, 2);
    doc.reset(SoundBuffer(48000, 2, 100));
    const SoundBuffer mono = sine(1000, 0.5, 24000, 1);
    doc.insert(50, mono, "Paste");
    CHECK(doc.frames() == 100 + 24000);
    CHECK(doc.channels() == 2);
    CHECK(rms(doc.sound(), 1000, 20000) == Catch::Approx(0.5 / std::sqrt(2.0)).epsilon(0.02));
}

TEST_CASE("Recording live grows the sound and undoes as one step", "[sound]")
{
    SoundDocument doc;
    doc.reset(ramp(100));
    doc.beginLive(50, false);
    std::vector<float> chunk(20, 7.0f); // 10 stereo frames
    for (int i = 0; i < 5; ++i) doc.appendLive(chunk.data(), 10);
    CHECK(doc.frames() == 150);
    doc.endLive("Record");
    CHECK(doc.sound().frame(50)[0] == 7.0f);
    CHECK(doc.sound().frame(100)[0] == 50.0f);
    doc.undo();
    CHECK(doc.frames() == 100);
    CHECK(doc.sound().frame(50)[0] == 50.0f);

    // Punch-in writes over what is there and past the end.
    doc.beginLive(90, true);
    for (int i = 0; i < 3; ++i) doc.appendLive(chunk.data(), 10);
    CHECK(doc.frames() == 120);
    doc.endLive("Record");
    doc.undo();
    CHECK(doc.frames() == 100);
    CHECK(doc.sound().frame(95)[0] == 95.0f);
}

TEST_CASE("Waveform peaks match the samples at any zoom", "[sound]")
{
    SoundDocument doc;
    doc.reset(sine(50, 2.0));
    std::vector<PeakPair> cols;
    doc.peaks(0, static_cast<double>(doc.frames()), 100, cols);
    REQUIRE(cols.size() == 200);
    CHECK(cols[0].max == Catch::Approx(0.5).epsilon(0.01));
    CHECK(cols[0].min == Catch::Approx(-0.5).epsilon(0.01));
    doc.erase(0, 48000, "Cut");
    doc.peaks(0, 10, 10, cols); // closer than a sample a column
    CHECK(cols[2].max == doc.sound().frame(1)[0]);
}

TEST_CASE("Resampling keeps a tone's level and pitch", "[sound]")
{
    const SoundBuffer in = sine(1000, 1.0, 44100, 1);
    const SoundBuffer out = resample(in, 48000);
    CHECK(out.frames() == 48000);
    CHECK(rms(out, 1000, 47000) == Catch::Approx(0.5 / std::sqrt(2.0)).epsilon(0.01));
    // Zero crossings a second: twice the frequency.
    int crossings = 0;
    for (std::size_t f = 1; f < out.frames(); ++f)
        if ((out.frame(f - 1)[0] < 0) != (out.frame(f)[0] < 0)) ++crossings;
    CHECK(crossings == Catch::Approx(2000).margin(4));

    // Going down, a tone above the new Nyquist frequency is filtered out, not folded back.
    const SoundBuffer high = sine(15000, 0.5, 48000, 1);
    CHECK(rms(resample(high, 22050), 500, 10000) < 0.01);
}

TEST_CASE("Every effect runs on mono and stereo and returns finite sound", "[sound][fx]")
{
    const auto& all = SoundFx::list();
    REQUIRE(all.size() >= 40);
    std::set<std::string> ids;
    for (const FxInfo& fx : all) {
        INFO(fx.id);
        CHECK(ids.insert(fx.id).second);
        for (int channels : {1, 2}) {
            const SoundBuffer in = fx.generator ? SoundBuffer(48000, channels) : sine(220, 0.5, 48000, channels, 0.3);
            const SoundBuffer out = SoundFx::run(fx.id, in);
            CHECK(out.channels == channels);
            CHECK(out.rate == 48000);
            if (!fx.changesLength && !fx.generator) CHECK(out.frames() >= in.frames());
            for (float v : out.samples) REQUIRE(std::isfinite(v));
            if (fx.generator && fx.id != "silence") CHECK(peak(out) > 0.001f);
        }
    }
}

TEST_CASE("Effects do what they say", "[sound][fx]")
{
    const SoundBuffer in = sine(440, 1.0, 48000, 2, 0.25);
    CHECK(peak(SoundFx::run("amplify", in, {{"gain", 6.0206}})) == Catch::Approx(0.5).epsilon(0.001));
    CHECK(peak(SoundFx::run("normalize", in, {{"peak", -1}})) == Catch::Approx(std::pow(10, -1 / 20.0)).epsilon(0.001));

    const SoundBuffer faded = SoundFx::run("fadein", in);
    CHECK(peak(faded, 0, 480) < 0.01f);
    CHECK(peak(faded, 47000) > 0.24f);

    const SoundBuffer rev = SoundFx::run("reverse", ramp(10));
    CHECK(rev.frame(0)[0] == 9.0f);

    // Low-pass at 1 kHz leaves 440 Hz and takes out 8 kHz.
    CHECK(rms(SoundFx::run("lowpass", in, {{"freq", 1000}}), 4800) == Catch::Approx(rms(in, 4800)).epsilon(0.03));
    CHECK(rms(SoundFx::run("lowpass", sine(8000, 1.0), {{"freq", 1000}}), 4800) < 0.002);

    // Tempo halves the length, keeps the pitch; speed halves the length and doubles the pitch.
    const SoundBuffer faster = SoundFx::run("tempo", in, {{"percent", 200}});
    CHECK(faster.frames() == Catch::Approx(24000).margin(2));
    const SoundBuffer pitched = SoundFx::run("pitch", in, {{"semitones", 12}});
    CHECK(pitched.frames() == in.frames());
    auto crossings = [](const SoundBuffer& b) {
        int n = 0;
        for (std::size_t f = 4800; f + 4800 < b.frames(); ++f)
            if ((b.frame(f - 1)[0] < 0) != (b.frame(f)[0] < 0)) ++n;
        return static_cast<double>(n) / (static_cast<double>(b.frames() - 9600) / 48000.0);
    };
    CHECK(crossings(faster) == Catch::Approx(880).epsilon(0.03));
    CHECK(crossings(pitched) == Catch::Approx(1760).epsilon(0.03));

    // A reverb with its tail rings on past the end.
    const SoundBuffer wet = SoundFx::run("reverb", in, {{"tail", 1}});
    CHECK(wet.frames() > in.frames());
    CHECK(peak(wet, in.frames() + 2400, in.frames() + 9600) > 0.001f);

    const SoundBuffer tone = SoundFx::run("tone", SoundBuffer(44100, 1), {{"freq", 1000}, {"seconds", 2}, {"level", -6.0206}});
    CHECK(tone.frames() == 88200);
    CHECK(peak(tone) == Catch::Approx(0.5).epsilon(0.001));
}

TEST_CASE("Plugins can add effects to the registry", "[sound][fx]")
{
    FxInfo info;
    info.id = "test.half";
    info.name = "Half";
    info.group = "Volume";
    FxParam by;
    by.id = "by";
    by.value = 0.5;
    info.params.push_back(by);
    REQUIRE(SoundFx::add(info, [](const SoundBuffer& in, const FxParams& p) {
        SoundBuffer out = in;
        for (float& v : out.samples) v *= static_cast<float>(p.at("by"));
        return out;
    }));
    CHECK(SoundFx::find("test.half") != nullptr);
    CHECK(SoundFx::run("test.half", ramp(4)).frame(2)[0] == 1.0f);
    CHECK(SoundFx::remove("test.half"));
    CHECK_THROWS(SoundFx::run("test.half", ramp(4)));
}

TEST_CASE("Beat detection finds the tempo and beats of a click track", "[sound][beats]")
{
    for (double bpm : {90.0, 120.0, 140.0}) {
        INFO(bpm);
        const SoundBuffer clicks = SoundFx::run("click", SoundBuffer(44100, 2), {{"bpm", bpm}, {"beats", 40}});
        const BeatResult r = detectBeats(clicks);
        CHECK(r.bpm == Catch::Approx(bpm).epsilon(0.02));
        REQUIRE(r.beats.size() >= 30);
        // Every found beat within 25 ms of a click.
        const double period = 60.0 / bpm;
        for (double t : r.beats) {
            const double off = std::fmod(t + period / 2, period) - period / 2;
            CHECK(std::abs(off) < 0.025);
        }
        CHECK(r.onsets.size() == Catch::Approx(40).margin(2));
    }
    // Steady noise has no beat.
    const SoundBuffer noise = SoundFx::run("noise", SoundBuffer(44100, 1), {{"seconds", 10}});
    CHECK(detectBeats(noise).beats.size() < 5);
}

TEST_CASE("WAV files round-trip at every bit depth", "[sound][file]")
{
    const SoundBuffer in = sine(440, 0.25, 44100, 2, 0.7);
    const auto dir = std::filesystem::temp_directory_path();
    for (int bits : {16, 24, 32}) {
        INFO(bits);
        const std::string path = (dir / ("canawesome-sound-test-" + std::to_string(bits) + ".wav")).string();
        writeWav(path, in, bits);
        const SoundBuffer back = readWav(path);
        CHECK(back.rate == 44100);
        CHECK(back.channels == 2);
        REQUIRE(back.frames() == in.frames());
        const double tol = bits == 16 ? 1.0 / 10000 : bits == 24 ? 1.0 / 4000000 : 1e-7;
        for (std::size_t i = 0; i < in.samples.size(); ++i) REQUIRE(std::abs(back.samples[i] - in.samples[i]) < tol);
        std::filesystem::remove(path);
    }
    CHECK(soundFormatForPath("x/Song.FLAC") == "flac");
    CHECK(soundFormatForPath("a.m4a") == "m4a");
}
