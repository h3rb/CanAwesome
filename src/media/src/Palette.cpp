// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/media/GifWriter.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <unordered_map>

namespace canawesome::media {

namespace {

constexpr int kBins = 1 << 15;

std::uint32_t rgbAt(const std::uint8_t* p)
{
    return (std::uint32_t{p[2]} << 16) | (std::uint32_t{p[1]} << 8) | p[0];
}

int bin15(int r, int g, int b)
{
    return ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
}

int distance(int dr, int dg, int db)
{
    return 2 * dr * dr + 4 * dg * dg + 3 * db * db; // weighted for the eye
}

// Finds palette entries for colours: exact ones by lookup, the rest by the nearest entry to their 5-bit bin,
// worked out the first time a bin is asked for.
class Nearest {
public:
    explicit Nearest(const std::vector<std::uint32_t>& palette) : cache_(kBins, -1)
    {
        for (std::size_t i = 0; i < palette.size(); ++i) {
            const std::uint32_t c = palette[i];
            rgb_.push_back({static_cast<int>((c >> 16) & 0xFF), static_cast<int>((c >> 8) & 0xFF), static_cast<int>(c & 0xFF)});
            exact_.try_emplace(c & 0xFFFFFF, static_cast<std::uint8_t>(i));
        }
    }

    // The entry for this exact colour, or -1 when the palette lacks it.
    int exact(std::uint32_t rgb) const
    {
        const auto it = exact_.find(rgb);
        return it == exact_.end() ? -1 : it->second;
    }

    int nearest(int r, int g, int b)
    {
        const int bin = bin15(r, g, b);
        std::int16_t& hit = cache_[static_cast<std::size_t>(bin)];
        if (hit < 0) {
            // The middle of the bin.
            const int cr = ((bin >> 10) << 3) | 4;
            const int cg = (((bin >> 5) & 31) << 3) | 4;
            const int cb = ((bin & 31) << 3) | 4;
            int best = 0;
            int bestDistance = std::numeric_limits<int>::max();
            for (std::size_t i = 0; i < rgb_.size(); ++i) {
                const int d = distance(cr - rgb_[i][0], cg - rgb_[i][1], cb - rgb_[i][2]);
                if (d < bestDistance) {
                    bestDistance = d;
                    best = static_cast<int>(i);
                }
            }
            hit = static_cast<std::int16_t>(best);
        }
        return hit;
    }

    const std::array<int, 3>& rgb(int index) const { return rgb_[static_cast<std::size_t>(index)]; }

private:
    std::vector<std::array<int, 3>> rgb_;
    std::unordered_map<std::uint32_t, std::uint8_t> exact_;
    std::vector<std::int16_t> cache_;
};

// The 8 x 8 Bayer matrix, 0 to 63.
constexpr int kBayer[8][8] = {{0, 32, 8, 40, 2, 34, 10, 42},  {48, 16, 56, 24, 50, 18, 58, 26}, {12, 44, 4, 36, 14, 46, 6, 38},
                              {60, 28, 52, 20, 62, 30, 54, 22}, {3, 35, 11, 43, 1, 33, 9, 41},  {51, 19, 59, 27, 49, 17, 57, 25},
                              {15, 47, 7, 39, 13, 45, 5, 37}, {63, 31, 55, 23, 61, 29, 53, 21}};

// An error-diffusion kernel: where the error goes (dx, dy) and its share, out of `divisor`.
struct Spread {
    int dx;
    int dy;
    int share;
};
struct Kernel {
    std::vector<Spread> spreads;
    int divisor;
};

const Kernel* kernelFor(const std::string& dither)
{
    static const Kernel floyd{{{1, 0, 7}, {-1, 1, 3}, {0, 1, 5}, {1, 1, 1}}, 16};
    static const Kernel sierra{{{1, 0, 2}, {-1, 1, 1}, {0, 1, 1}}, 4};
    static const Kernel atkinson{{{1, 0, 1}, {2, 0, 1}, {-1, 1, 1}, {0, 1, 1}, {1, 1, 1}, {0, 2, 1}}, 8}; // keeps 2/8 back
    if (dither == "floyd") return &floyd;
    if (dither == "sierra") return &sierra;
    if (dither == "atkinson") return &atkinson;
    return nullptr;
}

} // namespace

ColourCount::ColourCount() : count(kBins, 0), sum(static_cast<std::size_t>(kBins) * 3, 0) {}

void ColourCount::add(const std::uint8_t* bgra, int width, int height, int stride, const std::uint8_t* mask)
{
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* row = bgra + static_cast<std::ptrdiff_t>(y) * stride;
        const std::uint8_t* m = mask != nullptr ? mask + static_cast<std::ptrdiff_t>(y) * width : nullptr;
        for (int x = 0; x < width; ++x) {
            if (m != nullptr && m[x] == 0) continue;
            const std::uint8_t* p = row + x * 4;
            const auto b = static_cast<std::size_t>(bin15(p[2], p[1], p[0]));
            ++count[b];
            sum[b * 3] += p[2];
            sum[b * 3 + 1] += p[1];
            sum[b * 3 + 2] += p[0];
            ++pixels;
            if (!many) {
                exact.insert(rgbAt(p));
                if (exact.size() > 256) {
                    many = true;
                    exact.clear();
                }
            }
        }
    }
}

std::vector<std::uint32_t> choosePalette(const ColourCount& counted, int colours)
{
    colours = std::clamp(colours, 1, 256);
    // Few colours (a slide, a settings window): every one exactly.
    if (!counted.many && static_cast<int>(counted.exact.size()) <= colours) {
        std::vector<std::uint32_t> out;
        for (const std::uint32_t c : counted.exact) out.push_back(0xFF000000u | c);
        std::sort(out.begin(), out.end());
        if (out.empty()) out.push_back(0xFF000000u);
        return out;
    }
    const auto& count = counted.count;
    const auto& sum = counted.sum;
    std::vector<int> used;
    for (int b = 0; b < kBins; ++b)
        if (count[static_cast<std::size_t>(b)] > 0) used.push_back(b);
    std::vector<std::array<int, 3>> rgb;
    const auto add = [&](std::uint64_t n, std::uint64_t r, std::uint64_t g, std::uint64_t bl) {
        rgb.push_back({static_cast<int>(r / n), static_cast<int>(g / n), static_cast<int>(bl / n)});
    };
    // The palette: the colours that cover much of the picture (a window's background, text) each get an
    // entry of their own; the rest share the remaining entries by median cut, so gradients and photos get
    // colours spread over what they use.
    const auto ownMost = static_cast<std::size_t>(std::max(1, colours / 4));
    std::vector<int> rest;
    {
        std::vector<int> byCount = used;
        std::sort(byCount.begin(), byCount.end(),
                  [&](int x, int y) { return count[static_cast<std::size_t>(x)] > count[static_cast<std::size_t>(y)]; });
        for (int bin : byCount) {
            const auto ub = static_cast<std::size_t>(bin);
            if (rgb.size() < ownMost && count[ub] * 200 >= counted.pixels) // half a percent of the picture or more
                add(count[ub], sum[ub * 3], sum[ub * 3 + 1], sum[ub * 3 + 2]);
            else
                rest.push_back(bin);
        }
    }
    // Median cut over the other bins: split the box with the most pixels along its widest channel, at the
    // pixel-weighted median, until the palette is full.
    struct Box {
        std::size_t from;
        std::size_t to; // [from, to) in rest
        std::uint64_t pixels;
    };
    const auto channel = [](int bin, int c) { return (bin >> (10 - 5 * c)) & 31; }; // 0 red, 1 green, 2 blue
    std::vector<Box> boxes;
    if (!rest.empty()) {
        std::uint64_t n = 0;
        for (int bin : rest) n += count[static_cast<std::size_t>(bin)];
        boxes.push_back({0, rest.size(), n});
    }
    while (!boxes.empty() && rgb.size() + boxes.size() < static_cast<std::size_t>(colours)) {
        std::size_t pick = boxes.size();
        for (std::size_t i = 0; i < boxes.size(); ++i)
            if (boxes[i].to - boxes[i].from > 1 && (pick == boxes.size() || boxes[i].pixels > boxes[pick].pixels)) pick = i;
        if (pick == boxes.size()) break; // every box is one bin
        Box box = boxes[pick];
        int widest = 0;
        int widestRange = -1;
        for (int c = 0; c < 3; ++c) {
            int lo = 31;
            int hi = 0;
            for (std::size_t i = box.from; i < box.to; ++i) {
                lo = std::min(lo, channel(rest[i], c));
                hi = std::max(hi, channel(rest[i], c));
            }
            if (hi - lo > widestRange) {
                widestRange = hi - lo;
                widest = c;
            }
        }
        const auto first = rest.begin() + static_cast<std::ptrdiff_t>(box.from);
        const auto last = rest.begin() + static_cast<std::ptrdiff_t>(box.to);
        std::sort(first, last, [&](int x, int y) { return channel(x, widest) < channel(y, widest); });
        std::uint64_t half = 0;
        std::size_t cut = box.from + 1;
        for (std::size_t i = box.from; i + 1 < box.to; ++i) {
            half += count[static_cast<std::size_t>(rest[i])];
            cut = i + 1;
            if (half * 2 >= box.pixels) break;
        }
        boxes[pick] = {box.from, cut, half};
        boxes.push_back({cut, box.to, box.pixels - half});
    }
    for (const Box& box : boxes) {
        std::uint64_t n = 0;
        std::uint64_t r = 0;
        std::uint64_t g = 0;
        std::uint64_t bl = 0;
        for (std::size_t i = box.from; i < box.to; ++i) {
            const auto ub = static_cast<std::size_t>(rest[i]);
            n += count[ub];
            r += sum[ub * 3];
            g += sum[ub * 3 + 1];
            bl += sum[ub * 3 + 2];
        }
        if (n > 0) add(n, r, g, bl);
    }
    std::vector<std::uint32_t> out;
    for (const auto& c : rgb)
        out.push_back(0xFF000000u | (static_cast<std::uint32_t>(c[0]) << 16) | (static_cast<std::uint32_t>(c[1]) << 8) |
                      static_cast<std::uint32_t>(c[2]));
    if (out.empty()) out.push_back(0xFF000000u);
    return out;
}

std::vector<std::uint32_t> grayPalette(int colours)
{
    colours = std::clamp(colours, 2, 256);
    std::vector<std::uint32_t> out;
    for (int i = 0; i < colours; ++i) {
        const auto v = static_cast<std::uint32_t>((i * 255 + (colours - 1) / 2) / (colours - 1));
        out.push_back(0xFF000000u | (v << 16) | (v << 8) | v);
    }
    return out;
}

void mapToPalette(const std::uint8_t* bgra, int width, int height, int stride, const std::vector<std::uint32_t>& palette,
                  const std::string& dither, std::uint8_t* indices, const std::uint8_t* mask)
{
    Nearest nearest(palette);
    const Kernel* kernel = kernelFor(dither);
    const bool ordered = dither == "ordered";
    // Ordered dithering moves a colour by up to about half the gap between palette entries.
    const double spread = 128.0 / std::cbrt(static_cast<double>(std::max<std::size_t>(palette.size(), 2)));
    // Error diffusion: the error owed to this row and the next two, per channel, times the kernel's divisor.
    const std::size_t rowLength = (static_cast<std::size_t>(width) + 4) * 3;
    std::vector<int> errors(kernel != nullptr ? rowLength * 3 : 0, 0);
    const auto errorAt = [&](int dy, int x) -> int* {
        return errors.data() + static_cast<std::size_t>(dy) * rowLength + static_cast<std::size_t>(x + 2) * 3;
    };
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* row = bgra + static_cast<std::ptrdiff_t>(y) * stride;
        const std::uint8_t* m = mask != nullptr ? mask + static_cast<std::ptrdiff_t>(y) * width : nullptr;
        std::uint8_t* out = indices + static_cast<std::ptrdiff_t>(y) * width;
        for (int x = 0; x < width; ++x) {
            if (m != nullptr && m[x] == 0) continue;
            const std::uint8_t* p = row + x * 4;
            const int exact = nearest.exact(rgbAt(p));
            if (exact >= 0) { // colours the palette has stay exact, and pass on no error
                out[x] = static_cast<std::uint8_t>(exact);
                continue;
            }
            int r = p[2];
            int g = p[1];
            int b = p[0];
            if (ordered) {
                const auto offset = static_cast<int>(std::lround(((kBayer[y & 7][x & 7] + 0.5) / 64.0 - 0.5) * spread));
                r = std::clamp(r + offset, 0, 255);
                g = std::clamp(g + offset, 0, 255);
                b = std::clamp(b + offset, 0, 255);
            } else if (kernel != nullptr) {
                const int* e = errorAt(0, x);
                r = std::clamp(r + e[0] / kernel->divisor, 0, 255);
                g = std::clamp(g + e[1] / kernel->divisor, 0, 255);
                b = std::clamp(b + e[2] / kernel->divisor, 0, 255);
            }
            const int index = nearest.nearest(r, g, b);
            out[x] = static_cast<std::uint8_t>(index);
            if (kernel != nullptr) {
                const auto& got = nearest.rgb(index);
                const int er = r - got[0];
                const int eg = g - got[1];
                const int eb = b - got[2];
                for (const Spread& s : kernel->spreads) {
                    if (x + s.dx < 0 || x + s.dx >= width) continue;
                    int* e = errorAt(s.dy, x + s.dx);
                    e[0] += er * s.share;
                    e[1] += eg * s.share;
                    e[2] += eb * s.share;
                }
            }
        }
        if (kernel != nullptr) { // the next rows' error moves up
            std::copy(errors.begin() + static_cast<std::ptrdiff_t>(rowLength), errors.end(), errors.begin());
            std::fill(errors.end() - static_cast<std::ptrdiff_t>(rowLength), errors.end(), 0);
        }
    }
}

Paletted quantize(const std::uint8_t* bgra, int width, int height, int stride, int colours)
{
    ColourCount counted;
    counted.add(bgra, width, height, stride);
    const std::vector<std::uint32_t> palette = choosePalette(counted, colours);
    Paletted out;
    out.indices.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    std::copy(palette.begin(), palette.end(), out.palette.begin());
    out.colours = static_cast<int>(palette.size());
    mapToPalette(bgra, width, height, stride, palette, "none", out.indices.data());
    return out;
}

} // namespace canawesome::media
