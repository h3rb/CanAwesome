// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Animated PNG and animated WebP through FFmpeg's encoders and muxers. GIF is written by GifWriter.cpp.
#include "canawesome/media/GifWriter.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <libavutil/frame.h>
}

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>

namespace canawesome::media {

namespace {

void check(int code, const char* what)
{
    if (code < 0) {
        char buf[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(code, buf, sizeof(buf));
        throw std::runtime_error(std::string(what) + ": " + buf);
    }
}

class FfmpegAnimation final : public AnimationWriter {
public:
    FfmpegAnimation(const std::string& path, Format format, int width, int height, int fps, const AnimationOptions& options)
        : width_(width), height_(height), png_(format == Format::Png)
    {
        if (width <= 0 || height <= 0 || fps <= 0) throw std::runtime_error("an animation needs a size and a frame rate");
        const char* name = png_ ? "animated PNG" : "animated WebP";
        const AVCodec* codec = png_ ? avcodec_find_encoder(AV_CODEC_ID_APNG) : avcodec_find_encoder_by_name("libwebp_anim");
        if (codec == nullptr) throw std::runtime_error(std::string("this FFmpeg has no ") + name + " encoder");
        check(avformat_alloc_output_context2(&format_, nullptr, png_ ? "apng" : "webp", path.c_str()), name);
        codec_ = avcodec_alloc_context3(codec);
        if (codec_ == nullptr) throw std::runtime_error("out of memory");
        codec_->width = width;
        codec_->height = height;
        // APNG takes RGB; WebP takes BGRA as the compositor makes it.
        codec_->pix_fmt = png_ ? AV_PIX_FMT_RGB24 : AV_PIX_FMT_BGRA;
        codec_->time_base = AVRational{1, fps};
        codec_->framerate = AVRational{fps, 1};
        AVDictionary* encoderOptions = nullptr;
        if (!png_) {
            av_dict_set_int(&encoderOptions, "lossless", options.lossless ? 1 : 0, 0);
            av_dict_set_int(&encoderOptions, "quality", std::clamp(options.quality, 0, 100), 0);
        }
        const int opened = avcodec_open2(codec_, codec, &encoderOptions);
        av_dict_free(&encoderOptions);
        check(opened, name);
        stream_ = avformat_new_stream(format_, nullptr);
        if (stream_ == nullptr) throw std::runtime_error("out of memory");
        check(avcodec_parameters_from_context(stream_->codecpar, codec_), name);
        stream_->time_base = codec_->time_base;
        check(avio_open(&format_->pb, path.c_str(), AVIO_FLAG_WRITE), "cannot create the file");
        AVDictionary* muxerOptions = nullptr;
        // APNG counts plays (0 for ever); WebP counts loops the same way.
        av_dict_set_int(&muxerOptions, png_ ? "plays" : "loop", std::clamp(options.plays, 0, 65535), 0);
        const int written = avformat_write_header(format_, &muxerOptions);
        av_dict_free(&muxerOptions);
        check(written, name);
        frame_ = av_frame_alloc();
        packet_ = av_packet_alloc();
        if (frame_ == nullptr || packet_ == nullptr) throw std::runtime_error("out of memory");
        frame_->format = codec_->pix_fmt;
        frame_->width = width;
        frame_->height = height;
        check(av_frame_get_buffer(frame_, 0), "frame");
    }

    ~FfmpegAnimation() override
    {
        try {
            finish();
        } catch (...) {
        }
        av_packet_free(&packet_);
        av_frame_free(&frame_);
        avcodec_free_context(&codec_);
        if (format_ != nullptr) {
            if (format_->pb != nullptr) avio_closep(&format_->pb);
            avformat_free_context(format_);
        }
    }

    void write(const std::uint8_t* bgra, int stride) override
    {
        if (finished_) throw std::logic_error("the animation is finished");
        check(av_frame_make_writable(frame_), "frame");
        for (int y = 0; y < height_; ++y) {
            const std::uint8_t* src = bgra + static_cast<std::ptrdiff_t>(y) * stride;
            std::uint8_t* dst = frame_->data[0] + static_cast<std::ptrdiff_t>(y) * frame_->linesize[0];
            if (png_) {
                for (int x = 0; x < width_; ++x) {
                    dst[x * 3] = src[x * 4 + 2];
                    dst[x * 3 + 1] = src[x * 4 + 1];
                    dst[x * 3 + 2] = src[x * 4];
                }
            } else {
                std::memcpy(dst, src, static_cast<std::size_t>(width_) * 4);
                for (int x = 0; x < width_; ++x) dst[x * 4 + 3] = 255; // opaque
            }
        }
        frame_->pts = next_++;
        frame_->duration = 1;
        check(avcodec_send_frame(codec_, frame_), "encode");
        drain();
    }

    void finish() override
    {
        if (finished_) return;
        finished_ = true;
        check(avcodec_send_frame(codec_, nullptr), "encode");
        drain();
        check(av_write_trailer(format_), "trailer");
        avio_closep(&format_->pb);
    }

private:
    void drain()
    {
        for (;;) {
            const int r = avcodec_receive_packet(codec_, packet_);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return;
            check(r, "encode");
            if (packet_->duration <= 0) packet_->duration = 1;
            packet_->stream_index = stream_->index;
            av_packet_rescale_ts(packet_, codec_->time_base, stream_->time_base);
            check(av_interleaved_write_frame(format_, packet_), "write");
        }
    }

    int width_;
    int height_;
    bool png_;
    AVFormatContext* format_ = nullptr;
    AVCodecContext* codec_ = nullptr;
    AVStream* stream_ = nullptr;
    AVFrame* frame_ = nullptr;
    AVPacket* packet_ = nullptr;
    std::int64_t next_ = 0;
    bool finished_ = false;
};

} // namespace

std::unique_ptr<AnimationWriter> openFfmpegAnimation(const std::string& path, AnimationWriter::Format format, int width, int height,
                                                     int fps, const AnimationOptions& options)
{
    return std::make_unique<FfmpegAnimation>(path, format, width, height, fps, options);
}

} // namespace canawesome::media
