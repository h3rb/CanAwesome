// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Internal: the CPU half of every encoder's software path. Packed RGB pixels -> a planar YUV frame the encoder
// takes, scaled to fit the output with black bars, BT.709 limited range (what the GPU paths write too).
#pragma once

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libswscale/swscale.h>
}

#include "canawesome/capture/Capture.hpp"

#include <cstdint>
#include <memory>

namespace canawesome::media {

struct FrameDeleter {
    void operator()(AVFrame* f) const { av_frame_free(&f); }
};
using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;

// Where the crop lands inside the output: scaled to fit, centred, even coordinates.
struct Placement {
    int x, y, w, h;
};
Placement fit(const capture::Rect& crop, int outW, int outH);

// The CPU pixel format to feed `codec`: NV12 when it takes it (hardware encoders, x264, Media Foundation),
// else YUV420P (OpenH264 takes nothing else). AV_PIX_FMT_NONE when it takes neither.
AVPixelFormat cpuInputFormat(const AVCodecContext* ctx, const AVCodec* codec);

class FitScaler {
public:
    FitScaler() = default;
    ~FitScaler();
    FitScaler(const FitScaler&) = delete;
    FitScaler& operator=(const FitScaler&) = delete;

    // data: the whole source image, its first pixel at `data`, rows `stride` bytes apart; only `crop` is read.
    // dst: AV_PIX_FMT_NV12 or AV_PIX_FMT_YUV420P. Throws std::runtime_error.
    FramePtr convert(const std::uint8_t* data, int stride, AVPixelFormat src, const capture::Rect& crop, int outW,
                     int outH, AVPixelFormat dst);

private:
    struct Key {
        int sw = 0, sh = 0;
        AVPixelFormat src = AV_PIX_FMT_NONE;
        int dw = 0, dh = 0;
        AVPixelFormat dst = AV_PIX_FMT_NONE;
        bool operator==(const Key&) const = default;
    };
    SwsContext* sws_ = nullptr;
    Key key_;
};

} // namespace canawesome::media
