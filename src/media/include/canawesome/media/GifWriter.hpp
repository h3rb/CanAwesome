// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace canawesome::media {

// How an animation is written. Every field has a default that suits a screen recording.
struct AnimationOptions {
    // GIF: the most colours a frame may use, 2 to 256. Fewer makes a smaller file.
    int colours = 256;
    // GIF: where the colours come from. "frame": each frame picks its own from what changed in it (the best
    // colour, a little shimmer in gradients); "shared": one palette for the whole animation, from every
    // frame (steady colours, smaller; the frames wait in a temporary file until the last one is in);
    // "gray": shades of gray.
    std::string palette = "frame";
    // GIF: how colours the palette lacks are made up. "none": the nearest colour (crisp, can band);
    // "ordered": a fixed pattern (steady from frame to frame); "floyd" (Floyd-Steinberg), "sierra" (Sierra
    // Lite) and "atkinson": error diffusion (smoothest gradients, a little noise). Colours the palette has are
    // never dithered, so text and flat backgrounds stay clean.
    std::string dither = "none";
    // How many times it plays: 0 for ever.
    int plays = 0;
    // GIF: pixels that have not changed since the last frame are left out (see-through), so each frame
    // stores only what moved. Frames that change nothing are merged into the one before, always.
    bool transparentUnchanged = true;
    // GIF: a pixel whose red, green and blue each moved by no more than this counts as unchanged (0: exact).
    // A little tolerance shrinks recordings with noise or soft video; too much leaves smears behind.
    int tolerance = 0;
    // WebP: lossless (exact pixels, bigger) or lossy at `quality` (0 to 100).
    bool lossless = false;
    int quality = 80;
};

// An animation (GIF, animated PNG or animated WebP), written frame by frame from BGRA pictures.
class AnimationWriter {
public:
    enum class Format { Gif, Png, WebP };

    virtual ~AnimationWriter() = default;

    // GIF is written by CanAwesome itself; animated PNG and WebP need FFmpeg. Throws std::runtime_error if
    // the file cannot be created or this build cannot write the format.
    static std::unique_ptr<AnimationWriter> open(const std::string& path, Format format, int width, int height, int fps,
                                                 const AnimationOptions& options = {});

    // One frame, `width` x `height` BGRA (alpha ignored), rows `stride` bytes apart.
    virtual void write(const std::uint8_t* bgra, int stride) = 0;
    // Flushes and closes the file. Called by the destructor if not called before.
    virtual void finish() = 0;
};

// The GIF writer, for code that only makes GIFs.
struct GifWriter {
    static std::unique_ptr<AnimationWriter> open(const std::string& path, int width, int height, int fps,
                                                 const AnimationOptions& options = {})
    {
        return AnimationWriter::open(path, AnimationWriter::Format::Gif, width, height, fps, options);
    }
};

// Animated PNG and WebP, through FFmpeg (null in builds without it).
std::unique_ptr<AnimationWriter> openFfmpegAnimation(const std::string& path, AnimationWriter::Format format, int width,
                                                     int height, int fps, const AnimationOptions& options);

// Colours counted at 5 bits per channel, over one picture or many, plus the exact colours while there are few.
struct ColourCount {
    ColourCount();
    // Counts the pixels of a picture; with a mask (one byte a pixel, rows `width` apart), only those not 0.
    void add(const std::uint8_t* bgra, int width, int height, int stride, const std::uint8_t* mask = nullptr);

    std::vector<std::uint64_t> count; // per bin
    std::vector<std::uint64_t> sum;   // red, green, blue per bin
    std::unordered_set<std::uint32_t> exact; // 0xRRGGBB seen, while 256 or fewer
    bool many = false; // more than 256 exact colours
    std::uint64_t pixels = 0;
};

// Up to `colours` colours (0xFFRRGGBB) for what was counted: exactly those seen when they fit; otherwise the
// colours covering much of the picture each kept as they are and the rest chosen by median cut.
std::vector<std::uint32_t> choosePalette(const ColourCount& counted, int colours);
// `colours` shades of gray from black to white.
std::vector<std::uint32_t> grayPalette(int colours);

// Each pixel's palette index into `indices` (one byte a pixel, rows `width` apart), dithered as asked
// (AnimationOptions::dither). With a mask, pixels whose mask is 0 are left as they are and take no error.
void mapToPalette(const std::uint8_t* bgra, int width, int height, int stride, const std::vector<std::uint32_t>& palette,
                  const std::string& dither, std::uint8_t* indices, const std::uint8_t* mask = nullptr);

// A picture reduced to 256 colours: an index per pixel and the palette (0xFFRRGGBB).
struct Paletted {
    std::vector<std::uint8_t> indices;
    std::array<std::uint32_t, 256> palette{};
    int colours = 0; // palette entries in use
};

// The picture in up to `colours` colours (choosePalette), each pixel mapped to the nearest.
Paletted quantize(const std::uint8_t* bgra, int width, int height, int stride, int colours = 256);

} // namespace canawesome::media
