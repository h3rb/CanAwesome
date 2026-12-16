// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// WAV in and out without FFmpeg, and the parts of SoundFile shared by both builds.
#include "canawesome/media/SoundFile.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <stdexcept>

namespace canawesome::media {

namespace {

std::uint32_t le32(const unsigned char* p)
{
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) | (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}
std::uint16_t le16(const unsigned char* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }

void put16(std::vector<unsigned char>& v, std::uint16_t x)
{
    v.push_back(static_cast<unsigned char>(x & 0xff));
    v.push_back(static_cast<unsigned char>(x >> 8));
}
void put32(std::vector<unsigned char>& v, std::uint32_t x)
{
    for (int i = 0; i < 4; ++i) v.push_back(static_cast<unsigned char>((x >> (8 * i)) & 0xff));
}

} // namespace

std::string soundFormatForPath(const std::string& path)
{
    std::string ext = std::filesystem::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == ".wav" || ext == ".wave") return "wav";
    if (ext == ".flac") return "flac";
    if (ext == ".ogg" || ext == ".oga") return "ogg";
    if (ext == ".opus") return "opus";
    if (ext == ".mp3") return "mp3";
    if (ext == ".m4a" || ext == ".aac" || ext == ".mp4") return "m4a";
    if (ext == ".aif" || ext == ".aiff") return "aiff";
    return "";
}

SoundBuffer readWav(const std::string& path)
{
    std::ifstream in(std::filesystem::path(path), std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    unsigned char head[12];
    if (!in.read(reinterpret_cast<char*>(head), 12) || (std::memcmp(head, "RIFF", 4) != 0 && std::memcmp(head, "RF64", 4) != 0) ||
        std::memcmp(head + 8, "WAVE", 4) != 0) {
        throw std::runtime_error(path + " is not a WAV file");
    }
    int format = 0, channels = 0, rate = 0, bits = 0;
    bool haveFmt = false;
    std::uint64_t ds64Data = 0;
    for (;;) {
        unsigned char ch[8];
        if (!in.read(reinterpret_cast<char*>(ch), 8)) break;
        std::uint64_t size = le32(ch + 4);
        if (std::memcmp(ch, "ds64", 4) == 0) {
            std::vector<unsigned char> d(size);
            in.read(reinterpret_cast<char*>(d.data()), static_cast<std::streamsize>(size));
            if (size >= 16) ds64Data = le32(d.data() + 8) | (static_cast<std::uint64_t>(le32(d.data() + 12)) << 32);
        } else if (std::memcmp(ch, "fmt ", 4) == 0) {
            std::vector<unsigned char> d(size);
            in.read(reinterpret_cast<char*>(d.data()), static_cast<std::streamsize>(size));
            if (size < 16) throw std::runtime_error(path + ": bad WAV header");
            format = le16(d.data());
            channels = le16(d.data() + 2);
            rate = static_cast<int>(le32(d.data() + 4));
            bits = le16(d.data() + 14);
            if (format == 0xFFFE && size >= 26) format = le16(d.data() + 24); // WAVE_FORMAT_EXTENSIBLE: the sub-format
            haveFmt = true;
        } else if (std::memcmp(ch, "data", 4) == 0) {
            if (!haveFmt) throw std::runtime_error(path + ": WAV data before its format");
            if (size == 0xFFFFFFFFu && ds64Data > 0) size = ds64Data;
            if (!(format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) && !(format == 3 && (bits == 32 || bits == 64))) {
                throw std::runtime_error(path + ": a compressed or unusual WAV (format " + std::to_string(format) + ", " + std::to_string(bits) + "-bit)");
            }
            if (channels <= 0 || rate <= 0) throw std::runtime_error(path + ": bad WAV header");
            const std::size_t bytes = static_cast<std::size_t>(bits / 8);
            const std::size_t frames = static_cast<std::size_t>(size / (bytes * static_cast<std::size_t>(channels)));
            std::vector<unsigned char> raw(frames * bytes * static_cast<std::size_t>(channels));
            in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
            const auto got = static_cast<std::size_t>(in.gcount()) / (bytes * static_cast<std::size_t>(channels));
            SoundBuffer out(rate, channels, got);
            const unsigned char* p = raw.data();
            for (float& s : out.samples) {
                if (format == 3 && bits == 32) {
                    float v;
                    std::memcpy(&v, p, 4);
                    s = v;
                } else if (format == 3) {
                    double v;
                    std::memcpy(&v, p, 8);
                    s = static_cast<float>(v);
                } else if (bits == 8) {
                    s = (static_cast<float>(p[0]) - 128.0f) / 128.0f;
                } else if (bits == 16) {
                    s = static_cast<float>(static_cast<std::int16_t>(le16(p))) / 32768.0f;
                } else if (bits == 24) {
                    const std::int32_t v = static_cast<std::int32_t>((static_cast<std::uint32_t>(p[0]) << 8) | (static_cast<std::uint32_t>(p[1]) << 16) | (static_cast<std::uint32_t>(p[2]) << 24)) >> 8;
                    s = static_cast<float>(v) / 8388608.0f;
                } else {
                    s = static_cast<float>(static_cast<double>(static_cast<std::int32_t>(le32(p))) / 2147483648.0);
                }
                p += bytes;
            }
            return out;
        } else {
            in.seekg(static_cast<std::streamoff>(size + (size & 1)), std::ios::cur);
        }
    }
    throw std::runtime_error(path + ": no sound in the WAV file");
}

void writeWav(const std::string& path, const SoundBuffer& sound, int bits)
{
    if (bits != 16 && bits != 24 && bits != 32) bits = 24;
    const bool isFloat = bits == 32;
    const auto bytes = static_cast<std::size_t>(bits / 8);
    const std::uint64_t dataSize = sound.samples.size() * bytes;
    if (dataSize > 0xFFFFFFFFull - 64) throw std::runtime_error("the sound is too long for a WAV file (over 4 GB); save it as FLAC");
    std::vector<unsigned char> h;
    h.insert(h.end(), {'R', 'I', 'F', 'F'});
    put32(h, static_cast<std::uint32_t>(36 + dataSize));
    h.insert(h.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
    put32(h, 16);
    put16(h, isFloat ? 3 : 1);
    put16(h, static_cast<std::uint16_t>(sound.channels));
    put32(h, static_cast<std::uint32_t>(sound.rate));
    put32(h, static_cast<std::uint32_t>(static_cast<std::size_t>(sound.rate) * static_cast<std::size_t>(sound.channels) * bytes));
    put16(h, static_cast<std::uint16_t>(static_cast<std::size_t>(sound.channels) * bytes));
    put16(h, static_cast<std::uint16_t>(bits));
    h.insert(h.end(), {'d', 'a', 't', 'a'});
    put32(h, static_cast<std::uint32_t>(dataSize));

    std::ofstream out(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("cannot write " + path);
    out.write(reinterpret_cast<const char*>(h.data()), static_cast<std::streamsize>(h.size()));
    // 16-bit gets triangular dither, so quiet fades turn into soft hiss rather than gritty steps.
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> uni(-0.5f, 0.5f);
    std::vector<unsigned char> buf;
    buf.reserve(65536 * bytes);
    auto flush = [&] {
        out.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        buf.clear();
    };
    for (float s : sound.samples) {
        if (isFloat) {
            unsigned char b[4];
            std::memcpy(b, &s, 4);
            buf.insert(buf.end(), b, b + 4);
        } else if (bits == 16) {
            const float v = std::clamp(std::round(s * 32767.0f + uni(rng) + uni(rng)), -32768.0f, 32767.0f);
            put16(buf, static_cast<std::uint16_t>(static_cast<std::int16_t>(v)));
        } else {
            const auto v = static_cast<std::int32_t>(std::clamp(std::round(static_cast<double>(s) * 8388607.0), -8388608.0, 8388607.0));
            buf.push_back(static_cast<unsigned char>(v & 0xff));
            buf.push_back(static_cast<unsigned char>((v >> 8) & 0xff));
            buf.push_back(static_cast<unsigned char>((v >> 16) & 0xff));
        }
        if (buf.size() >= 65536 * bytes) flush();
    }
    flush();
    if (!out) throw std::runtime_error("could not finish writing " + path + " (disk full?)");
}

} // namespace canawesome::media
