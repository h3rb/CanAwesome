// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Audio for export: demux every audio stream of a file, decode, resample to one format and sum.
#include "canawesome/media/AudioReader.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include "Muxer.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

namespace canawesome::media {

namespace {

std::string errorText(int err)
{
    char buf[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(err, buf, sizeof(buf));
    return buf;
}

class FfmpegAudioReader final : public AudioReader {
public:
    FfmpegAudioReader(const std::string& path, int rate, int channels, bool skipSpeakers) : rate_(rate), channels_(channels)
    {
        if (int r = avformat_open_input(&format_, path.c_str(), nullptr, nullptr); r < 0) {
            throw std::runtime_error("cannot open " + path + ": " + errorText(r));
        }
        if (int r = avformat_find_stream_info(format_, nullptr); r < 0) {
            throw std::runtime_error("cannot read " + path + ": " + errorText(r));
        }
        AVChannelLayout outLayout{};
        av_channel_layout_default(&outLayout, channels_);
        for (unsigned i = 0; i < format_->nb_streams; ++i) {
            AVStream* s = format_->streams[i];
            if (s->codecpar->codec_type != AVMEDIA_TYPE_AUDIO || (skipSpeakers && isSpeakersStream(s))) {
                s->discard = AVDISCARD_ALL;
                continue;
            }
            const AVCodec* codec = avcodec_find_decoder(s->codecpar->codec_id);
            if (codec == nullptr) {
                s->discard = AVDISCARD_ALL;
                continue;
            }
            Stream st;
            st.index = static_cast<int>(i);
            st.stream = s;
            st.ctx = avcodec_alloc_context3(codec);
            avcodec_parameters_to_context(st.ctx, s->codecpar);
            st.ctx->pkt_timebase = s->time_base;
            if (avcodec_open2(st.ctx, codec, nullptr) < 0) {
                avcodec_free_context(&st.ctx);
                s->discard = AVDISCARD_ALL;
                continue;
            }
            if (swr_alloc_set_opts2(&st.swr, &outLayout, AV_SAMPLE_FMT_FLT, rate_, &st.ctx->ch_layout, st.ctx->sample_fmt,
                                    st.ctx->sample_rate, 0, nullptr) < 0 ||
                swr_init(st.swr) < 0) {
                swr_free(&st.swr);
                avcodec_free_context(&st.ctx);
                s->discard = AVDISCARD_ALL;
                continue;
            }
            streams_.push_back(st);
        }
        av_channel_layout_uninit(&outLayout);
        packet_ = av_packet_alloc();
        frame_ = av_frame_alloc();
        startTime_ = format_->start_time != AV_NOPTS_VALUE ? format_->start_time : 0;
    }

    ~FfmpegAudioReader() override
    {
        for (auto& s : streams_) {
            swr_free(&s.swr);
            avcodec_free_context(&s.ctx);
        }
        av_frame_free(&frame_);
        av_packet_free(&packet_);
        avformat_close_input(&format_);
    }

    FfmpegAudioReader(const FfmpegAudioReader&) = delete;
    FfmpegAudioReader& operator=(const FfmpegAudioReader&) = delete;

    [[nodiscard]] int streams() const override { return static_cast<int>(streams_.size()); }
    [[nodiscard]] std::int64_t durationNs() const override
    {
        return format_->duration > 0 ? format_->duration * (1'000'000'000 / AV_TIME_BASE) : 0;
    }

    void seek(std::int64_t ns) override
    {
        position_ = ns * rate_ / 1'000'000'000;
        demuxEnded_ = false;
        if (streams_.empty()) return;
        // A little before, so the decoder has warmed up (codec priming) by the wanted sample.
        const std::int64_t ts = startTime_ + std::max<std::int64_t>(0, ns / 1000 - 100'000);
        av_seek_frame(format_, -1, ts, AVSEEK_FLAG_BACKWARD);
        for (auto& s : streams_) {
            avcodec_flush_buffers(s.ctx);
            swr_close(s.swr);
            swr_init(s.swr);
            s.samples.clear();
            s.next = -1;
            s.ended = false;
        }
    }

    void read(float* out, int frames) override
    {
        const std::size_t n = static_cast<std::size_t>(frames) * static_cast<std::size_t>(channels_);
        std::fill(out, out + n, 0.0f);
        if (streams_.empty()) {
            position_ += frames;
            return;
        }
        // Decode until every stream holds the wanted span or has ended.
        const std::int64_t want = position_ + frames;
        while (!demuxEnded_ && std::any_of(streams_.begin(), streams_.end(), [&](const Stream& s) {
                   return !s.ended && (s.next < 0 || s.next < want);
               })) {
            demuxOne();
        }
        for (auto& s : streams_) {
            if (s.next < 0) continue;
            const std::int64_t first = s.next - static_cast<std::int64_t>(s.samples.size() / static_cast<std::size_t>(channels_));
            // Drop what lies before the wanted span (seek pre-roll, or a stream that started early).
            if (first < position_) {
                const auto drop = std::min<std::size_t>(s.samples.size(), static_cast<std::size_t>(position_ - first) *
                                                                                static_cast<std::size_t>(channels_));
                s.samples.erase(s.samples.begin(), s.samples.begin() + static_cast<std::ptrdiff_t>(drop));
            }
            const std::int64_t have = s.next - static_cast<std::int64_t>(s.samples.size() / static_cast<std::size_t>(channels_));
            // A stream that starts later than the span leaves silence in front.
            const std::int64_t lead = std::clamp<std::int64_t>(have - position_, 0, frames);
            const std::size_t offset = static_cast<std::size_t>(lead) * static_cast<std::size_t>(channels_);
            const std::size_t take = std::min(s.samples.size(), n - offset);
            for (std::size_t i = 0; i < take; ++i) out[offset + i] += s.samples[i];
            s.samples.erase(s.samples.begin(), s.samples.begin() + static_cast<std::ptrdiff_t>(take));
        }
        position_ += frames;
    }

private:
    struct Stream {
        int index = -1;
        AVStream* stream = nullptr;
        AVCodecContext* ctx = nullptr;
        SwrContext* swr = nullptr;
        std::vector<float> samples; // decoded, resampled, not yet read; the last one is sample `next - 1`
        std::int64_t next = -1;     // output sample index just past `samples`; -1 until the first frame after a seek
        bool ended = false;
    };

    void demuxOne()
    {
        const int r = av_read_frame(format_, packet_);
        if (r < 0) {
            demuxEnded_ = true;
            for (auto& s : streams_) {
                avcodec_send_packet(s.ctx, nullptr);
                receive(s);
                s.ended = true;
            }
            return;
        }
        for (auto& s : streams_) {
            if (s.index != packet_->stream_index) continue;
            if (avcodec_send_packet(s.ctx, packet_) >= 0) receive(s);
            break;
        }
        av_packet_unref(packet_);
    }

    void receive(Stream& s)
    {
        while (avcodec_receive_frame(s.ctx, frame_) >= 0) {
            if (s.next < 0) {
                // The first frame after a seek fixes where this stream's samples sit on the output clock.
                std::int64_t pts = frame_->best_effort_timestamp;
                if (pts == AV_NOPTS_VALUE) pts = 0;
                const std::int64_t us = av_rescale_q(pts, s.stream->time_base, AVRational{1, 1'000'000}) - startTime_;
                s.next = us * rate_ / 1'000'000;
            }
            const int maxOut = swr_get_out_samples(s.swr, frame_->nb_samples);
            const std::size_t old = s.samples.size();
            s.samples.resize(old + static_cast<std::size_t>(std::max(maxOut, 0)) * static_cast<std::size_t>(channels_));
            auto* dst = reinterpret_cast<std::uint8_t*>(s.samples.data() + old);
            const int got = swr_convert(s.swr, &dst, maxOut, const_cast<const std::uint8_t**>(frame_->extended_data),
                                        frame_->nb_samples);
            s.samples.resize(old + static_cast<std::size_t>(std::max(got, 0)) * static_cast<std::size_t>(channels_));
            s.next += std::max(got, 0);
            av_frame_unref(frame_);
        }
    }

    int rate_;
    int channels_;
    AVFormatContext* format_ = nullptr;
    AVPacket* packet_ = nullptr;
    AVFrame* frame_ = nullptr;
    std::vector<Stream> streams_;
    std::int64_t startTime_ = 0; // microseconds
    std::int64_t position_ = 0;  // output sample index of the next read
    bool demuxEnded_ = false;
};

} // namespace

std::unique_ptr<AudioReader> AudioReader::open(const std::string& path, int sampleRate, int channels, bool skipSpeakers)
{
    return std::make_unique<FfmpegAudioReader>(path, sampleRate, channels, skipSpeakers);
}

} // namespace canawesome::media
