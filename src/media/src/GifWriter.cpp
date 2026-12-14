// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Animated GIFs, written here rather than by FFmpeg so every frame can carry only what changed, with its own
// palette or one shared by all, dithered or not, and frames that change nothing merged into the one before.
#include "canawesome/media/GifWriter.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <system_error>

namespace canawesome::media {

namespace {

std::filesystem::path pathOf(const std::string& utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

// Bits needed for a colour table of `entries` (1 to 8); GIF tables hold 2^bits entries.
int tableBits(std::size_t entries)
{
    int bits = 1;
    while ((std::size_t{1} << bits) < entries) ++bits;
    return bits;
}

// GIF's LZW: variable-width codes up to 12 bits, packed low bit first into sub-blocks of 255 bytes or fewer.
class Lzw {
public:
    Lzw() : code_(4096 * 256, 0), stamp_(4096 * 256, 0) {}

    void encode(const std::uint8_t* indices, std::size_t n, int minCode, std::vector<std::uint8_t>& out)
    {
        out_ = &out;
        out.push_back(static_cast<std::uint8_t>(minCode));
        block_.clear();
        bits_ = 0;
        held_ = 0;
        const int clear = 1 << minCode;
        int width = minCode + 1;
        int last = clear + 1; // the highest code in use
        reset();
        put(clear, width);
        int current = -1;
        for (std::size_t i = 0; i < n; ++i) {
            const int pixel = indices[i];
            if (current < 0) {
                current = pixel;
                continue;
            }
            const std::size_t key = static_cast<std::size_t>(current) * 256 + static_cast<std::size_t>(pixel);
            if (stamp_[key] == generation_) {
                current = code_[key];
                continue;
            }
            put(current, width);
            ++last;
            code_[key] = static_cast<std::int16_t>(last);
            stamp_[key] = generation_;
            if (last >= (1 << width)) ++width;
            if (last == 4095) { // the table is full: start again
                put(clear, width);
                reset();
                width = minCode + 1;
                last = clear + 1;
            }
            current = pixel;
        }
        if (current >= 0) {
            put(current, width);
            // A decoder counts an entry for this code too, and widens its codes when that fills the width.
            if (++last >= (1 << width) && width < 12) ++width;
        }
        put(clear + 1, width); // end of information
        if (bits_ > 0) byte(static_cast<std::uint8_t>(held_ & 0xFF));
        flushBlock();
        out.push_back(0); // no more sub-blocks
    }

private:
    void reset()
    {
        if (++generation_ == 0) { // wrapped: forget every stamp
            std::fill(stamp_.begin(), stamp_.end(), 0);
            generation_ = 1;
        }
    }

    void put(int code, int width)
    {
        held_ |= static_cast<std::uint32_t>(code) << bits_;
        bits_ += width;
        while (bits_ >= 8) {
            byte(static_cast<std::uint8_t>(held_ & 0xFF));
            held_ >>= 8;
            bits_ -= 8;
        }
    }

    void byte(std::uint8_t b)
    {
        block_.push_back(b);
        if (block_.size() == 255) flushBlock();
    }

    void flushBlock()
    {
        if (block_.empty()) return;
        out_->push_back(static_cast<std::uint8_t>(block_.size()));
        out_->insert(out_->end(), block_.begin(), block_.end());
        block_.clear();
    }

    std::vector<std::int16_t> code_;
    std::vector<std::uint32_t> stamp_; // an entry of code_ is in the table when its stamp is the generation
    std::uint32_t generation_ = 0;
    std::vector<std::uint8_t>* out_ = nullptr;
    std::vector<std::uint8_t> block_;
    std::uint32_t held_ = 0;
    int bits_ = 0;
};

class GifFile final : public AnimationWriter {
public:
    GifFile(const std::string& path, int width, int height, int fps, const AnimationOptions& options)
        : path_(path), width_(width), height_(height), fps_(fps), options_(options)
    {
        if (width <= 0 || height <= 0 || fps <= 0) throw std::runtime_error("a GIF needs a size and a frame rate");
        if (width > 65535 || height > 65535) throw std::runtime_error("a GIF can be at most 65535 pixels across");
        options_.colours = std::clamp(options_.colours, 2, 256);
        options_.tolerance = std::clamp(options_.tolerance, 0, 255);
        options_.plays = std::clamp(options_.plays, 0, 65536);
        file_.open(pathOf(path), std::ios::binary | std::ios::trunc);
        if (!file_) throw std::runtime_error("cannot create the GIF file " + path);
        const auto pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        last_.resize(pixels * 3);
        mask_.resize(pixels);
        if (shared()) {
            spillPath_ = pathOf(path + ".frames.tmp");
            spill_.open(spillPath_, std::ios::binary | std::ios::trunc);
            if (!spill_) throw std::runtime_error("cannot create a temporary file beside " + path);
        }
    }

    ~GifFile() override
    {
        try {
            finish();
        } catch (...) {
        }
        removeSpill();
    }

    void write(const std::uint8_t* bgra, int stride) override
    {
        if (finished_) throw std::logic_error("the GIF is finished");
        if (shared()) { // counted now, written once every frame is in
            counted_.add(bgra, width_, height_, stride);
            for (int y = 0; y < height_; ++y)
                spill_.write(reinterpret_cast<const char*>(bgra + static_cast<std::ptrdiff_t>(y) * stride),
                             static_cast<std::streamsize>(width_) * 4);
            if (!spill_) throw std::runtime_error("cannot write the temporary file beside " + path_ + " (is the disk full?)");
            ++spilled_;
            return;
        }
        encode(bgra, stride);
    }

    void finish() override
    {
        if (finished_) return;
        finished_ = true;
        if (shared()) {
            spill_.close();
            palette_ = options_.palette == "gray" ? grayPalette(budget()) : choosePalette(counted_, budget());
            std::ifstream in(spillPath_, std::ios::binary);
            std::vector<std::uint8_t> frame(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_) * 4);
            for (std::int64_t i = 0; i < spilled_; ++i) {
                in.read(reinterpret_cast<char*>(frame.data()), static_cast<std::streamsize>(frame.size()));
                if (!in) throw std::runtime_error("cannot read back the temporary file beside " + path_);
                encode(frame.data(), width_ * 4);
            }
            in.close();
            removeSpill();
        }
        if (!headerWritten_) header(); // no frames: an empty animation still opens
        flush(frames_);
        file_.put(0x3B); // trailer
        file_.close();
        if (!file_) throw std::runtime_error("could not finish writing " + path_);
    }

private:
    // One palette for every frame, written once at the top: shared, or gray (the same shades every frame).
    bool shared() const { return options_.palette == "shared" || options_.palette == "gray"; }
    // Colours a frame's palette may hold, one kept back for see-through when unchanged pixels are left out.
    int budget() const { return options_.transparentUnchanged ? options_.colours - 1 : options_.colours; }

    // Time of frame `k` in hundredths of a second, which is all GIF can say.
    std::int64_t centiseconds(std::int64_t k) const { return static_cast<std::int64_t>(std::llround(static_cast<double>(k) * 100.0 / fps_)); }

    void removeSpill()
    {
        if (spillPath_.empty()) return;
        if (spill_.is_open()) spill_.close();
        std::error_code ignored;
        std::filesystem::remove(spillPath_, ignored);
        spillPath_.clear();
    }

    void put16(int v)
    {
        file_.put(static_cast<char>(v & 0xFF));
        file_.put(static_cast<char>((v >> 8) & 0xFF));
    }

    void table(const std::vector<std::uint32_t>& colours, int bits)
    {
        for (std::size_t i = 0; i < (std::size_t{1} << bits); ++i) {
            const std::uint32_t c = i < colours.size() ? colours[i] : 0;
            file_.put(static_cast<char>((c >> 16) & 0xFF));
            file_.put(static_cast<char>((c >> 8) & 0xFF));
            file_.put(static_cast<char>(c & 0xFF));
        }
    }

    void header()
    {
        headerWritten_ = true;
        file_.write("GIF89a", 6);
        put16(width_);
        put16(height_);
        if (shared()) {
            const int bits = tableBits(palette_.size() + (options_.transparentUnchanged ? 1 : 0));
            file_.put(static_cast<char>(0x80 | 0x70 | (bits - 1))); // a global table, 8 bits a channel
            file_.put(0);                                           // background: entry 0
            file_.put(0);                                           // square pixels
            table(palette_, bits);
        } else {
            file_.put(0x70);
            file_.put(0);
            file_.put(0);
        }
        if (options_.plays != 1) { // the NETSCAPE2.0 loop: 0 for ever, otherwise repeats after the first play
            const char app[] = {0x21, static_cast<char>(0xFF), 11, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 3, 1};
            file_.write(app, sizeof(app));
            put16(options_.plays == 0 ? 0 : std::min(options_.plays - 1, 65535));
            file_.put(0);
        }
    }

    // A frame waits until the next one changes something, so it knows how long it shows.
    struct Pending {
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
        std::vector<std::uint32_t> table; // its own palette; empty: the global one
        int tableBits = 0;
        int transparent = -1;
        std::vector<std::uint8_t> data; // LZW
        std::int64_t start = 0;         // frame number it starts at
        bool valid = false;
    };

    void flush(std::int64_t endFrame)
    {
        if (!pending_.valid) return;
        pending_.valid = false;
        const auto delay = static_cast<int>(std::clamp<std::int64_t>(centiseconds(endFrame) - centiseconds(pending_.start), 1, 65535));
        // Graphic control: leave this frame in place for the next one to draw over, how long it shows, and
        // which entry is see-through.
        file_.put(0x21);
        file_.put(static_cast<char>(0xF9));
        file_.put(4);
        file_.put(static_cast<char>((1 << 2) | (pending_.transparent >= 0 ? 1 : 0)));
        put16(delay);
        file_.put(static_cast<char>(pending_.transparent >= 0 ? pending_.transparent : 0));
        file_.put(0);
        file_.put(0x2C);
        put16(pending_.x);
        put16(pending_.y);
        put16(pending_.w);
        put16(pending_.h);
        if (!pending_.table.empty()) {
            file_.put(static_cast<char>(0x80 | (pending_.tableBits - 1)));
            table(pending_.table, pending_.tableBits);
        } else {
            file_.put(0);
        }
        file_.write(reinterpret_cast<const char*>(pending_.data.data()), static_cast<std::streamsize>(pending_.data.size()));
        if (!file_) throw std::runtime_error("cannot write " + path_ + " (is the disk full?)");
    }

    void encode(const std::uint8_t* bgra, int stride)
    {
        if (!headerWritten_) header();
        const std::int64_t k = frames_++;
        const int tolerance = options_.tolerance;
        // What changed since the pixels last drawn, and the rectangle around it.
        int x0 = width_;
        int y0 = height_;
        int x1 = -1;
        int y1 = -1;
        for (int y = 0; y < height_; ++y) {
            const std::uint8_t* row = bgra + static_cast<std::ptrdiff_t>(y) * stride;
            const std::uint8_t* before = last_.data() + static_cast<std::ptrdiff_t>(y) * width_ * 3;
            std::uint8_t* m = mask_.data() + static_cast<std::ptrdiff_t>(y) * width_;
            for (int x = 0; x < width_; ++x) {
                const std::uint8_t* p = row + x * 4;
                const std::uint8_t* q = before + x * 3;
                const bool changed = k == 0 || std::abs(p[2] - q[0]) > tolerance || std::abs(p[1] - q[1]) > tolerance ||
                                     std::abs(p[0] - q[2]) > tolerance;
                m[x] = changed ? 1 : 0;
                if (changed) {
                    x0 = std::min(x0, x);
                    x1 = std::max(x1, x);
                    y0 = std::min(y0, y);
                    y1 = std::max(y1, y);
                }
            }
        }
        if (x1 < 0) return; // nothing moved: the frame before shows longer
        flush(k);
        const int w = x1 - x0 + 1;
        const int h = y1 - y0 + 1;
        const bool see = options_.transparentUnchanged && k > 0;
        // The rectangle's own mask: what this frame draws.
        std::vector<std::uint8_t> drawn(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 1);
        if (see)
            for (int y = 0; y < h; ++y)
                std::copy_n(mask_.data() + static_cast<std::ptrdiff_t>(y0 + y) * width_ + x0, w, drawn.data() + static_cast<std::ptrdiff_t>(y) * w);
        const std::uint8_t* origin = bgra + static_cast<std::ptrdiff_t>(y0) * stride + static_cast<std::ptrdiff_t>(x0) * 4;
        Pending f;
        f.x = x0;
        f.y = y0;
        f.w = w;
        f.h = h;
        f.start = k;
        f.valid = true;
        std::vector<std::uint32_t> local;
        const std::vector<std::uint32_t>* palette = &palette_;
        if (!shared()) {
            ColourCount counted;
            counted.add(origin, w, h, stride, drawn.data());
            local = choosePalette(counted, budget());
            palette = &local;
        }
        int transparent = -1;
        if (see) transparent = static_cast<int>(palette->size());
        std::vector<std::uint8_t> indices(drawn.size(), static_cast<std::uint8_t>(std::max(transparent, 0)));
        mapToPalette(origin, w, h, stride, *palette, options_.dither, indices.data(), drawn.data());
        f.transparent = transparent;
        const int bits = tableBits(palette->size() + (options_.transparentUnchanged ? 1 : 0));
        if (!shared()) {
            f.table = local;
            f.tableBits = bits;
        }
        lzw_.encode(indices.data(), indices.size(), std::max(2, bits), f.data);
        // Remember what was drawn, as it was before quantizing, for the next frame's comparison.
        for (int y = 0; y < h; ++y) {
            const std::uint8_t* row = origin + static_cast<std::ptrdiff_t>(y) * stride;
            std::uint8_t* keep = last_.data() + (static_cast<std::ptrdiff_t>(y0 + y) * width_ + x0) * 3;
            const std::uint8_t* d = drawn.data() + static_cast<std::ptrdiff_t>(y) * w;
            for (int x = 0; x < w; ++x) {
                if (d[x] == 0) continue;
                keep[x * 3] = row[x * 4 + 2];
                keep[x * 3 + 1] = row[x * 4 + 1];
                keep[x * 3 + 2] = row[x * 4];
            }
        }
        pending_ = std::move(f);
    }

    std::string path_;
    int width_;
    int height_;
    int fps_;
    AnimationOptions options_;
    std::ofstream file_;
    bool headerWritten_ = false;
    bool finished_ = false;
    std::int64_t frames_ = 0; // frames given to encode
    std::vector<std::uint8_t> last_; // RGB of every pixel as last drawn
    std::vector<std::uint8_t> mask_;
    std::vector<std::uint32_t> palette_; // shared
    ColourCount counted_;                // shared: every frame's colours
    std::filesystem::path spillPath_;
    std::ofstream spill_;
    std::int64_t spilled_ = 0;
    Pending pending_;
    Lzw lzw_;
};

} // namespace

std::unique_ptr<AnimationWriter> AnimationWriter::open(const std::string& path, Format format, int width, int height, int fps,
                                                       const AnimationOptions& options)
{
    if (format == Format::Gif) return std::make_unique<GifFile>(path, width, height, fps, options);
    auto writer = openFfmpegAnimation(path, format, width, height, fps, options);
    if (writer == nullptr) throw std::runtime_error("this build has no FFmpeg, so it can only write GIF animations");
    return writer;
}

} // namespace canawesome::media
