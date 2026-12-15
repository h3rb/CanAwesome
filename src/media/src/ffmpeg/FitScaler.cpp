// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "FitScaler.hpp"

extern "C" {
#include <libavutil/opt.h>
}

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

namespace canawesome::media {

Placement fit(const capture::Rect& crop, int outW, int outH)
{
    const double scale = std::min(static_cast<double>(outW) / crop.width, static_cast<double>(outH) / crop.height);
    const int w = std::max(2, static_cast<int>(crop.width * scale) & ~1);
    const int h = std::max(2, static_cast<int>(crop.height * scale) & ~1);
    return {((outW - w) / 2) & ~1, ((outH - h) / 2) & ~1, w, h};
}

AVPixelFormat cpuInputFormat(const AVCodecContext* ctx, const AVCodec* codec)
{
    const AVPixelFormat* formats = nullptr;
    int count = 0;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100) // FFmpeg 7.1
    const void* list = nullptr;
    if (avcodec_get_supported_config(ctx, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &list, &count) < 0) return AV_PIX_FMT_NONE;
    formats = static_cast<const AVPixelFormat*>(list);
#else // the distributions' FFmpeg 6
    (void)ctx;
    formats = codec->pix_fmts;
    while (formats != nullptr && formats[count] != AV_PIX_FMT_NONE) ++count;
#endif
    if (formats == nullptr) return AV_PIX_FMT_NV12; // the encoder does not say: anything goes
    const auto* end = formats + count;
    if (std::find(formats, end, AV_PIX_FMT_NV12) != end) return AV_PIX_FMT_NV12;
    if (std::find(formats, end, AV_PIX_FMT_YUV420P) != end) return AV_PIX_FMT_YUV420P;
    return AV_PIX_FMT_NONE;
}

FitScaler::~FitScaler() { sws_freeContext(sws_); }

FramePtr FitScaler::convert(const std::uint8_t* data, int stride, AVPixelFormat src, const capture::Rect& crop, int outW,
                            int outH, AVPixelFormat dst)
{
    if (dst != AV_PIX_FMT_NV12 && dst != AV_PIX_FMT_YUV420P) throw std::runtime_error("FitScaler: unsupported output format");
    const Placement p = fit(crop, outW, outH);
    const Key key{crop.width, crop.height, src, p.w, p.h, dst};
    if (!sws_ || !(key_ == key)) {
        sws_freeContext(sws_);
        sws_ = sws_alloc_context();
        av_opt_set_int(sws_, "srcw", crop.width, 0);
        av_opt_set_int(sws_, "srch", crop.height, 0);
        av_opt_set_int(sws_, "src_format", src, 0);
        av_opt_set_int(sws_, "dstw", p.w, 0);
        av_opt_set_int(sws_, "dsth", p.h, 0);
        av_opt_set_int(sws_, "dst_format", dst, 0);
        av_opt_set_int(sws_, "sws_flags", SWS_BILINEAR, 0);
        av_opt_set_int(sws_, "threads", 4, 0);
        const int rc = sws_init_context(sws_, nullptr, nullptr);
        if (rc < 0) {
            sws_freeContext(sws_);
            sws_ = nullptr;
            throw std::runtime_error("swscale: cannot convert to the encoder's format");
        }
        // Full-range RGB in, BT.709 limited range out.
        sws_setColorspaceDetails(sws_, sws_getCoefficients(SWS_CS_DEFAULT), 1, sws_getCoefficients(SWS_CS_ITU709), 0, 0,
                                 1 << 16, 1 << 16);
        key_ = key;
    }

    FramePtr out(av_frame_alloc());
    out->format = dst;
    out->width = outW;
    out->height = outH;
    if (av_frame_get_buffer(out.get(), 0) < 0) throw std::runtime_error("out of memory for a video frame");

    // Black in limited range: Y 16, Cb/Cr 128. NV12 interleaves Cb and Cr in one half-height plane of full
    // width; YUV420P keeps them in two planes of half width.
    const auto fill = [](std::uint8_t* plane, int linesize, int rows, int bytes, int value) {
        for (int y = 0; y < rows; ++y) std::memset(plane + static_cast<std::ptrdiff_t>(y) * linesize, value, static_cast<std::size_t>(bytes));
    };
    fill(out->data[0], out->linesize[0], outH, outW, 16);
    std::uint8_t* planes[3] = {out->data[0] + p.y * out->linesize[0] + p.x, nullptr, nullptr};
    if (dst == AV_PIX_FMT_NV12) {
        fill(out->data[1], out->linesize[1], outH / 2, outW, 128);
        planes[1] = out->data[1] + (p.y / 2) * out->linesize[1] + p.x;
    } else {
        fill(out->data[1], out->linesize[1], outH / 2, outW / 2, 128);
        fill(out->data[2], out->linesize[2], outH / 2, outW / 2, 128);
        planes[1] = out->data[1] + (p.y / 2) * out->linesize[1] + p.x / 2;
        planes[2] = out->data[2] + (p.y / 2) * out->linesize[2] + p.x / 2;
    }
    const std::uint8_t* in[1] = {data + static_cast<std::ptrdiff_t>(crop.y) * stride + static_cast<std::ptrdiff_t>(crop.x) * 4};
    const int inStride[1] = {stride};
    sws_scale(sws_, in, inStride, 0, crop.height, planes, out->linesize);
    return out;
}

} // namespace canawesome::media
