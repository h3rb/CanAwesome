// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Sound held in memory for the audio editor: interleaved 32-bit float frames at one rate and channel count.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace canawesome::media {

struct SoundBuffer {
    int rate = 48000;
    int channels = 2;
    std::vector<float> samples; // interleaved, frames() * channels

    SoundBuffer() = default;
    SoundBuffer(int r, int ch, std::size_t frames = 0)
        : rate(r)
        , channels(ch)
        , samples(frames * static_cast<std::size_t>(ch), 0.0f)
    {
    }

    [[nodiscard]] std::size_t frames() const
    {
        return channels > 0 ? samples.size() / static_cast<std::size_t>(channels) : 0;
    }
    [[nodiscard]] bool empty() const { return samples.empty(); }
    [[nodiscard]] double seconds() const { return rate > 0 ? static_cast<double>(frames()) / rate : 0.0; }
    [[nodiscard]] float* frame(std::size_t f) { return samples.data() + f * static_cast<std::size_t>(channels); }
    [[nodiscard]] const float* frame(std::size_t f) const
    {
        return samples.data() + f * static_cast<std::size_t>(channels);
    }
    void resize(std::size_t frames) { samples.resize(frames * static_cast<std::size_t>(channels), 0.0f); }

    // Frames [from, to) as a buffer of their own (clamped to the buffer).
    [[nodiscard]] SoundBuffer slice(std::size_t from, std::size_t to) const
    {
        to = (std::min)(to, frames());
        from = (std::min)(from, to);
        SoundBuffer out(rate, channels);
        out.samples.assign(samples.begin() + static_cast<std::ptrdiff_t>(from * static_cast<std::size_t>(channels)),
                           samples.begin() + static_cast<std::ptrdiff_t>(to * static_cast<std::size_t>(channels)));
        return out;
    }
};

// The same sound with `channels` channels: mono is copied to every channel; more channels than wanted are
// averaged down (stereo to mono), or the first ones kept when going from, say, 6 to 2 would lose the centre
// (it is folded in at -3 dB).
SoundBuffer convertChannels(const SoundBuffer& in, int channels);

// The same sound at `rate`, through a windowed-sinc resampler (Kaiser window, 32 taps a side): flat to about
// 0.9 of the lower Nyquist frequency, aliasing under -90 dB.
SoundBuffer resample(const SoundBuffer& in, int rate);

// `in` in the layout and rate of `like`.
SoundBuffer conform(const SoundBuffer& in, int rate, int channels);

// Streams one channel layout's frames from one rate to another, for recording: feed device packets as they
// come, take out what is ready. Same filter as resample().
class StreamResampler {
public:
    StreamResampler(int fromRate, int toRate, int channels);
    // Appends the resampled frames of `frames` interleaved input frames to `out`.
    void process(const float* in, std::size_t frames, std::vector<float>& out);
    [[nodiscard]] int channels() const { return channels_; }
    // How far the filter reaches each side, in input frames: feed this much silence after the end to flush it.
    [[nodiscard]] std::size_t spanFrames() const { return static_cast<std::size_t>(span_); }

private:
    double step_;  // input frames per output frame
    double fc_;    // cutoff, as a fraction of the input's Nyquist frequency
    int span_;     // filter half-length in input frames
    double pos_;   // next output frame's position in history_ (frames)
    int channels_;
    bool same_;
    std::vector<float> history_; // interleaved input not yet fully used, with span_ frames of past
};

} // namespace canawesome::media
