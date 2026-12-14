// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/media/GifWriter.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using canawesome::media::AnimationOptions;
using canawesome::media::GifWriter;

namespace {

// A GIF read back: every frame as the viewer sees it (0xRRGGBB), how long it shows, and the loop count.
struct Decoded {
    int width = 0;
    int height = 0;
    int loops = -1; // the NETSCAPE2.0 count; -1: no loop block (plays once)
    std::vector<std::vector<std::uint32_t>> frames;
    std::vector<int> delays; // hundredths of a second
    std::vector<int> rectArea; // pixels each frame stored
    bool globalTable = false;
};

std::vector<std::uint8_t> lzwDecode(const std::vector<std::uint8_t>& data, int minCode, std::size_t pixels)
{
    std::vector<std::uint8_t> out;
    const int clear = 1 << minCode;
    int width = minCode + 1;
    std::vector<std::vector<std::uint8_t>> table;
    const auto reset = [&] {
        table.clear();
        for (int i = 0; i < clear + 2; ++i) table.push_back({static_cast<std::uint8_t>(i)});
        width = minCode + 1;
    };
    reset();
    std::size_t bit = 0;
    int previous = -1;
    while (bit + static_cast<std::size_t>(width) <= data.size() * 8) {
        int code = 0;
        for (int i = 0; i < width; ++i, ++bit) code |= ((data[bit / 8] >> (bit % 8)) & 1) << i;
        if (code == clear) {
            reset();
            previous = -1;
            continue;
        }
        if (code == clear + 1) break;
        std::vector<std::uint8_t> entry;
        if (code < static_cast<int>(table.size())) {
            entry = table[static_cast<std::size_t>(code)];
            if (previous >= 0) {
                auto added = table[static_cast<std::size_t>(previous)];
                added.push_back(entry[0]);
                table.push_back(added);
            }
        } else {
            REQUIRE(previous >= 0);
            entry = table[static_cast<std::size_t>(previous)];
            entry.push_back(entry[0]);
            table.push_back(entry);
        }
        out.insert(out.end(), entry.begin(), entry.end());
        if (static_cast<int>(table.size()) == (1 << width) && width < 12) ++width;
        previous = code;
    }
    REQUIRE(out.size() == pixels);
    return out;
}

Decoded decode(const fs::path& path)
{
    std::ifstream f(path, std::ios::binary);
    const std::vector<std::uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    REQUIRE(b.size() > 13);
    REQUIRE(std::string(b.begin(), b.begin() + 6) == "GIF89a");
    std::size_t at = 6;
    const auto u16 = [&](std::size_t i) { return b[i] | (b[i + 1] << 8); };
    Decoded d;
    d.width = u16(at);
    d.height = u16(at + 2);
    const std::uint8_t flags = b[at + 4];
    at += 7;
    std::vector<std::uint32_t> global;
    const auto readTable = [&](int bits) {
        std::vector<std::uint32_t> t;
        for (int i = 0; i < (1 << bits); ++i, at += 3) t.push_back((std::uint32_t{b[at]} << 16) | (std::uint32_t{b[at + 1]} << 8) | b[at + 2]);
        return t;
    };
    if (flags & 0x80) {
        d.globalTable = true;
        global = readTable((flags & 7) + 1);
    }
    std::vector<std::uint32_t> screen(static_cast<std::size_t>(d.width) * static_cast<std::size_t>(d.height), 0);
    int delay = 0;
    int transparent = -1;
    while (at < b.size()) {
        const std::uint8_t kind = b[at++];
        if (kind == 0x3B) break;
        if (kind == 0x21) {
            const std::uint8_t label = b[at++];
            if (label == 0xF9) {
                REQUIRE(b[at] == 4);
                REQUIRE(((b[at + 1] >> 2) & 7) == 1); // left in place
                delay = u16(at + 2);
                transparent = (b[at + 1] & 1) ? b[at + 4] : -1;
            } else if (label == 0xFF && std::string(b.begin() + static_cast<std::ptrdiff_t>(at) + 1, b.begin() + static_cast<std::ptrdiff_t>(at) + 12) == "NETSCAPE2.0") {
                d.loops = u16(at + 14);
            }
            while (b[at] != 0) at += b[at] + 1u;
            ++at;
            continue;
        }
        REQUIRE(kind == 0x2C);
        const int x = u16(at);
        const int y = u16(at + 2);
        const int w = u16(at + 4);
        const int h = u16(at + 6);
        const std::uint8_t local = b[at + 8];
        at += 9;
        REQUIRE(x + w <= d.width);
        REQUIRE(y + h <= d.height);
        const std::vector<std::uint32_t> table = (local & 0x80) ? readTable((local & 7) + 1) : global;
        const int minCode = b[at++];
        std::vector<std::uint8_t> data;
        while (b[at] != 0) {
            data.insert(data.end(), b.begin() + static_cast<std::ptrdiff_t>(at) + 1, b.begin() + static_cast<std::ptrdiff_t>(at) + 1 + b[at]);
            at += b[at] + 1u;
        }
        ++at;
        const auto indices = lzwDecode(data, minCode, static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
        for (int yy = 0; yy < h; ++yy)
            for (int xx = 0; xx < w; ++xx) {
                const int i = indices[static_cast<std::size_t>(yy * w + xx)];
                if (i == transparent) continue;
                screen[static_cast<std::size_t>((y + yy) * d.width + x + xx)] = table.at(static_cast<std::size_t>(i));
            }
        d.frames.push_back(screen);
        d.delays.push_back(delay);
        d.rectArea.push_back(w * h);
    }
    return d;
}

// A BGRA picture from a function of (x, y) giving 0xRRGGBB.
std::vector<std::uint8_t> picture(int w, int h, auto colourAt)
{
    std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::uint32_t c = colourAt(x, y);
            std::uint8_t* p = out.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
            p[0] = static_cast<std::uint8_t>(c);
            p[1] = static_cast<std::uint8_t>(c >> 8);
            p[2] = static_cast<std::uint8_t>(c >> 16);
            p[3] = 255;
        }
    return out;
}

std::uint32_t at(const std::vector<std::uint8_t>& bgra, int w, int x, int y)
{
    const std::uint8_t* p = bgra.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
    return (std::uint32_t{p[2]} << 16) | (std::uint32_t{p[1]} << 8) | p[0];
}

fs::path tempGif(const char* name)
{
    return fs::temp_directory_path() / (std::string("canawesome-test-") + name + ".gif");
}

// A slide with a box that moves across it, in four flat colours: every frame exact.
std::vector<std::vector<std::uint8_t>> movingBox(int w, int h, int frames)
{
    std::vector<std::vector<std::uint8_t>> out;
    for (int k = 0; k < frames; ++k)
        out.push_back(picture(w, h, [&](int x, int y) -> std::uint32_t {
            if (x >= 10 + k * 7 && x < 30 + k * 7 && y >= 20 && y < 40) return 0xE03020;
            return y < 10 ? 0x202020 : ((x / 16 + y / 16) % 2 ? 0xF0F0F0 : 0x3060C0);
        }));
    return out;
}

void writeAll(const fs::path& path, const std::vector<std::vector<std::uint8_t>>& frames, int w, int h, int fps, const AnimationOptions& o)
{
    auto gif = GifWriter::open(path.string(), w, h, fps, o);
    for (const auto& f : frames) gif->write(f.data(), w * 4);
    gif->finish();
}

} // namespace

TEST_CASE("a GIF of few colours plays back every frame exactly, storing only what moved", "[media][gif]")
{
    const int w = 120;
    const int h = 64;
    const auto frames = movingBox(w, h, 6);
    const fs::path path = tempGif("exact");
    AnimationOptions o;
    writeAll(path, frames, w, h, 10, o);
    const Decoded d = decode(path);
    REQUIRE(d.width == w);
    REQUIRE(d.height == h);
    REQUIRE(d.loops == 0); // for ever
    REQUIRE(d.frames.size() == frames.size());
    for (std::size_t k = 0; k < frames.size(); ++k) {
        CHECK(d.delays[k] == 10);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) REQUIRE(d.frames[k][static_cast<std::size_t>(y * w + x)] == at(frames[k], w, x, y));
    }
    CHECK(d.rectArea[0] == w * h);
    for (std::size_t k = 1; k < frames.size(); ++k) CHECK(d.rectArea[k] < w * h / 4); // the box's strip only
    fs::remove(path);
}

TEST_CASE("noise that fills the LZW table many times reads back exactly", "[media][gif]")
{
    // 200 colours scattered at random: the code table fills and starts again over and over.
    for (const int size : {7, 61, 257}) {
        CAPTURE(size);
        std::uint32_t seed = 12345;
        const auto frame = picture(size, size, [&](int, int) {
            seed = seed * 1664525u + 1013904223u;
            const std::uint32_t i = (seed >> 24) % 200;
            return (i * 0x010305u) & 0xFFFFFFu;
        });
        const fs::path path = tempGif("noise");
        writeAll(path, {frame, frame}, size, size, 10, {});
        const Decoded d = decode(path);
        REQUIRE(d.frames.size() == 1);
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) REQUIRE(d.frames[0][static_cast<std::size_t>(y * size + x)] == at(frame, size, x, y));
        fs::remove(path);
    }
}

TEST_CASE("frames that change nothing make the one before show longer", "[media][gif]")
{
    const int w = 40;
    const int h = 30;
    auto frames = movingBox(w, h, 2);
    frames.insert(frames.begin() + 1, 2, frames[0]); // A A A B
    const fs::path path = tempGif("merge");
    AnimationOptions o;
    o.plays = 3;
    writeAll(path, frames, w, h, 20, o);
    const Decoded d = decode(path);
    REQUIRE(d.frames.size() == 2);
    CHECK(d.delays[0] == 15); // three frames at 20 fps
    CHECK(d.delays[1] == 5);
    CHECK(d.loops == 2); // plays three times: repeats twice
    fs::remove(path);
}

TEST_CASE("a GIF that plays once has no loop block", "[media][gif]")
{
    const fs::path path = tempGif("once");
    AnimationOptions o;
    o.plays = 1;
    writeAll(path, movingBox(32, 32, 2), 32, 32, 10, o);
    CHECK(decode(path).loops == -1);
    fs::remove(path);
}

TEST_CASE("delays add up to the frame rate in hundredths of a second", "[media][gif]")
{
    const int w = 64;
    const int h = 48;
    const fs::path path = tempGif("delays");
    writeAll(path, movingBox(w, h, 6), w, h, 30, {});
    const Decoded d = decode(path);
    REQUIRE(d.delays.size() == 6);
    int total = 0;
    for (const int delay : d.delays) {
        CHECK((delay == 3 || delay == 4));
        total += delay;
    }
    CHECK(total == 20); // 6 frames at 30 fps
    fs::remove(path);
}

TEST_CASE("every palette and dither writes a GIF that reads back close to the pictures", "[media][gif]")
{
    const int w = 96;
    const int h = 48;
    // A gradient (many colours) under a moving box.
    std::vector<std::vector<std::uint8_t>> frames;
    for (int k = 0; k < 4; ++k)
        frames.push_back(picture(w, h, [&](int x, int y) -> std::uint32_t {
            if (x >= k * 10 && x < k * 10 + 12 && y < 12) return 0xFFFFFF;
            return static_cast<std::uint32_t>(((x * 255 / w) << 16) | ((y * 255 / h) << 8) | 0x40);
        }));
    for (const char* palette : {"frame", "shared", "gray"})
        for (const char* dither : {"none", "ordered", "floyd", "sierra", "atkinson"})
            for (const bool unchanged : {true, false}) {
                CAPTURE(palette, dither, unchanged);
                const fs::path path = tempGif("modes");
                AnimationOptions o;
                o.palette = palette;
                o.dither = dither;
                o.transparentUnchanged = unchanged;
                o.colours = 64;
                writeAll(path, frames, w, h, 10, o);
                CHECK_FALSE(fs::exists(fs::path(path.string() + ".frames.tmp")));
                const Decoded d = decode(path);
                REQUIRE(d.frames.size() == frames.size());
                CHECK(d.globalTable == (std::string(palette) != "frame"));
                // On average each pixel lands near its own colour (grays: near its brightness).
                const bool gray = std::string(palette) == "gray";
                for (std::size_t k = 0; k < frames.size(); ++k) {
                    double error = 0;
                    for (int y = 0; y < h; ++y)
                        for (int x = 0; x < w; ++x) {
                            const std::uint32_t want = at(frames[k], w, x, y);
                            const std::uint32_t got = d.frames[k][static_cast<std::size_t>(y * w + x)];
                            const auto channel = [](std::uint32_t c, int s) { return static_cast<int>((c >> s) & 0xFF); };
                            if (gray) {
                                const int luma = (channel(want, 16) * 2 + channel(want, 8) * 4 + channel(want, 0) * 3) / 9;
                                error += std::abs(channel(got, 8) - luma);
                            } else {
                                error += std::abs(channel(got, 16) - channel(want, 16)) + std::abs(channel(got, 8) - channel(want, 8));
                            }
                        }
                    // Dithering trades error at each pixel for the right colour on average over a few.
                    CHECK(error / (w * h) < (gray ? 60 : std::string(dither) == "none" ? 24 : 40));
                }
                fs::remove(path);
            }
}

TEST_CASE("a frame with fewer colours allowed keeps to them", "[media][gif]")
{
    const int w = 64;
    const int h = 64;
    const auto bgra = picture(w, h, [](int x, int y) { return static_cast<std::uint32_t>((x * 4) << 16 | (y * 4) << 8 | ((x + y) * 2)); });
    const auto p = canawesome::media::quantize(bgra.data(), w, h, w * 4, 16);
    CHECK(p.colours <= 16);
    for (const std::uint8_t i : p.indices) REQUIRE(i < p.colours);
}
