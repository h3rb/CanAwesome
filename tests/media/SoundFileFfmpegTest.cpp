// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Every sound format the audio editor offers, written and read back through FFmpeg.
#include "canawesome/media/SoundFile.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <numbers>

using namespace canawesome::media;

TEST_CASE("Each available sound format writes a file that reads back", "[sound][file][ffmpeg]")
{
    SoundBuffer in(44100, 2, 44100);
    for (std::size_t f = 0; f < in.frames(); ++f) {
        in.frame(f)[0] = static_cast<float>(0.5 * std::sin(2 * std::numbers::pi * 440.0 * static_cast<double>(f) / 44100));
        in.frame(f)[1] = static_cast<float>(0.25 * std::sin(2 * std::numbers::pi * 660.0 * static_cast<double>(f) / 44100));
    }
    const auto dir = std::filesystem::temp_directory_path();
    int written = 0;
    for (const SoundFormat& fmt : soundFormats()) {
        INFO(fmt.id);
        if (!fmt.available) continue;
        const std::string path = (dir / ("canawesome-sound-" + fmt.id + "." + fmt.extension)).string();
        SoundWriteOptions o;
        o.format = fmt.id;
        o.bits = 16;
        writeSoundFile(path, in, o);
        const SoundBuffer back = readSoundFile(path);
        CHECK(back.channels == 2);
        const double seconds = back.seconds();
        // Lossy codecs pad a little at the ends.
        CHECK(seconds == Catch::Approx(1.0).margin(fmt.lossless ? 0.001 : 0.08));
        double l = 0, r = 0;
        const std::size_t from = back.frames() / 4, to = back.frames() * 3 / 4;
        for (std::size_t f = from; f < to; ++f) {
            l += static_cast<double>(back.frame(f)[0]) * back.frame(f)[0];
            r += static_cast<double>(back.frame(f)[1]) * back.frame(f)[1];
        }
        CHECK(std::sqrt(l / static_cast<double>(to - from)) == Catch::Approx(0.5 / std::sqrt(2.0)).epsilon(0.08));
        CHECK(std::sqrt(r / static_cast<double>(to - from)) == Catch::Approx(0.25 / std::sqrt(2.0)).epsilon(0.08));
        std::filesystem::remove(path);
        ++written;
    }
    CHECK(written >= 4); // WAV, FLAC, AAC and AIFF are in every FFmpeg build
}
