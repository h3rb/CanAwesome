// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/media/Repair.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
}

#include "Muxer.hpp"

#include <algorithm>
#include <memory>
#include <stdexcept>

namespace canawesome::media {

namespace {

void check(int code, const std::string& what)
{
    if (code < 0) {
        char buf[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(code, buf, sizeof(buf));
        throw std::runtime_error(what + ": " + buf);
    }
}

struct InputCloser {
    void operator()(AVFormatContext* f) const { avformat_close_input(&f); }
};
struct OutputCloser {
    void operator()(AVFormatContext* f) const
    {
        if (f->pb != nullptr && (f->oformat->flags & AVFMT_NOFILE) == 0) avio_closep(&f->pb);
        avformat_free_context(f);
    }
};
struct PacketFree {
    void operator()(AVPacket* p) const { av_packet_free(&p); }
};

} // namespace

RepairReport repairRecording(const std::string& input, const std::string& output)
{
    AVFormatContext* rawIn = nullptr;
    check(avformat_open_input(&rawIn, input.c_str(), nullptr, nullptr), "open " + input);
    std::unique_ptr<AVFormatContext, InputCloser> in(rawIn);
    check(avformat_find_stream_info(in.get(), nullptr), "read " + input);

    RepairReport report;
    // A recording closed properly carries its duration in the header (Matroska) or index (MP4). The
    // value FFmpeg estimates from the bitrate when it is missing is flagged as an estimate.
    report.wasFinished = in->duration != AV_NOPTS_VALUE && in->duration > 0 &&
                         in->duration_estimation_method != AVFMT_DURATION_FROM_BITRATE;

    AVFormatContext* rawOut = nullptr;
    check(avformat_alloc_output_context2(&rawOut, nullptr, nullptr, output.c_str()), "output format");
    std::unique_ptr<AVFormatContext, OutputCloser> out(rawOut);

    std::vector<int> map(in->nb_streams, -1);
    for (unsigned i = 0; i < in->nb_streams; ++i) {
        const AVStream* s = in->streams[i];
        const auto type = s->codecpar->codec_type;
        if (type != AVMEDIA_TYPE_VIDEO && type != AVMEDIA_TYPE_AUDIO && type != AVMEDIA_TYPE_SUBTITLE) continue;
        AVStream* o = avformat_new_stream(out.get(), nullptr);
        check(avcodec_parameters_copy(o->codecpar, s->codecpar), "copy track");
        o->codecpar->codec_tag = 0;
        o->time_base = s->time_base;
        o->disposition = s->disposition;
        av_dict_copy(&o->metadata, s->metadata, 0);
        map[i] = o->index;

        RepairedTrack t;
        t.kind = type == AVMEDIA_TYPE_VIDEO ? "video" : type == AVMEDIA_TYPE_AUDIO ? "audio" : "other";
        if (const AVDictionaryEntry* e = av_dict_get(s->metadata, "title", nullptr, 0)) t.title = e->value;
        t.codec = avcodec_get_name(s->codecpar->codec_id);
        report.tracks.push_back(t);
    }
    av_dict_copy(&out->metadata, in->metadata, 0);
    if (out->nb_streams == 0) throw std::runtime_error(input + ": no audio or video tracks");

    if ((out->oformat->flags & AVFMT_NOFILE) == 0) check(avio_open(&out->pb, output.c_str(), AVIO_FLAG_WRITE), "open " + output);
    check(avformat_write_header(out.get(), nullptr), "write header");

    std::unique_ptr<AVPacket, PacketFree> pkt(av_packet_alloc());
    for (;;) {
        const int rc = av_read_frame(in.get(), pkt.get());
        if (rc < 0) break; // end of file, or the cut-off end of an unfinished one
        const int target = map[static_cast<std::size_t>(pkt->stream_index)];
        if (target < 0 || (pkt->flags & AV_PKT_FLAG_CORRUPT) != 0 || pkt->pts == AV_NOPTS_VALUE) {
            if (target >= 0) ++report.droppedPackets;
            av_packet_unref(pkt.get());
            continue;
        }
        const AVStream* s = in->streams[pkt->stream_index];
        auto& track = report.tracks[static_cast<std::size_t>(target)];
        ++track.packets;
        track.seconds = std::max(track.seconds, static_cast<double>(pkt->pts + pkt->duration) * av_q2d(s->time_base));
        AVStream* o = out->streams[target];
        av_packet_rescale_ts(pkt.get(), s->time_base, o->time_base);
        pkt->stream_index = target;
        pkt->pos = -1;
        check(av_interleaved_write_frame(out.get(), pkt.get()), "write");
    }
    check(av_write_trailer(out.get()), "finish " + output);
    return report;
}

std::vector<ExtraVideo> extraVideoTracks(const std::string& input)
{
    AVFormatContext* rawIn = nullptr;
    check(avformat_open_input(&rawIn, input.c_str(), nullptr, nullptr), "open " + input);
    std::unique_ptr<AVFormatContext, InputCloser> in(rawIn);
    check(avformat_find_stream_info(in.get(), nullptr), "read " + input);
    const int main = av_find_best_stream(in.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (main < 0) return {};
    const auto start = [&](const AVStream* s) {
        return s->start_time != AV_NOPTS_VALUE ? static_cast<double>(s->start_time) * av_q2d(s->time_base) : 0.0;
    };
    const double mainStart = start(in->streams[main]);
    std::vector<ExtraVideo> out;
    for (unsigned i = 0; i < in->nb_streams; ++i) {
        const AVStream* s = in->streams[i];
        if (static_cast<int>(i) == main || s->codecpar->codec_type != AVMEDIA_TYPE_VIDEO) continue;
        if ((s->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0) continue; // cover art, not a track
        ExtraVideo v;
        v.stream = static_cast<int>(i);
        if (const AVDictionaryEntry* e = av_dict_get(s->metadata, "title", nullptr, 0)) v.title = e->value;
        v.offset = start(s) - mainStart;
        if (s->duration != AV_NOPTS_VALUE) {
            v.seconds = static_cast<double>(s->duration) * av_q2d(s->time_base);
        } else if (in->duration != AV_NOPTS_VALUE) {
            v.seconds = static_cast<double>(in->duration) / AV_TIME_BASE - (start(s) - static_cast<double>(std::max<std::int64_t>(in->start_time, 0)) / AV_TIME_BASE);
        }
        out.push_back(v);
    }
    return out;
}

SpeakersTrack speakersTrack(const std::string& input)
{
    AVFormatContext* rawIn = nullptr;
    check(avformat_open_input(&rawIn, input.c_str(), nullptr, nullptr), "open " + input);
    std::unique_ptr<AVFormatContext, InputCloser> in(rawIn);
    check(avformat_find_stream_info(in.get(), nullptr), "read " + input);
    SpeakersTrack out;
    for (unsigned i = 0; i < in->nb_streams; ++i) {
        const AVStream* s = in->streams[i];
        if (!isSpeakersStream(s)) continue;
        out.stream = static_cast<int>(i);
        // From the file's start, where the reader that mixes every stream puts time 0.
        const double fileStart = in->start_time != AV_NOPTS_VALUE ? static_cast<double>(in->start_time) / AV_TIME_BASE : 0.0;
        const double start = s->start_time != AV_NOPTS_VALUE ? static_cast<double>(s->start_time) * av_q2d(s->time_base) : fileStart;
        out.offset = start - fileStart;
        if (s->duration != AV_NOPTS_VALUE) out.seconds = static_cast<double>(s->duration) * av_q2d(s->time_base);
        else if (in->duration != AV_NOPTS_VALUE) out.seconds = static_cast<double>(in->duration) / AV_TIME_BASE - out.offset;
        break;
    }
    // A file with nothing else (a speakers file copied out before) is its own track already.
    bool others = false;
    for (unsigned i = 0; i < in->nb_streams; ++i) {
        const AVStream* s = in->streams[i];
        if (static_cast<int>(i) == out.stream || (s->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0) continue;
        if (s->codecpar->codec_type == AVMEDIA_TYPE_VIDEO || s->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) others = true;
    }
    if (!others) out = {};
    return out;
}

void extractTrack(const std::string& input, int stream, const std::string& output)
{
    AVFormatContext* rawIn = nullptr;
    check(avformat_open_input(&rawIn, input.c_str(), nullptr, nullptr), "open " + input);
    std::unique_ptr<AVFormatContext, InputCloser> in(rawIn);
    check(avformat_find_stream_info(in.get(), nullptr), "read " + input);
    if (stream < 0 || static_cast<unsigned>(stream) >= in->nb_streams) throw std::runtime_error(input + " has no track " + std::to_string(stream));
    const AVStream* s = in->streams[stream];

    AVFormatContext* rawOut = nullptr;
    check(avformat_alloc_output_context2(&rawOut, nullptr, nullptr, output.c_str()), "output format");
    std::unique_ptr<AVFormatContext, OutputCloser> out(rawOut);
    AVStream* o = avformat_new_stream(out.get(), nullptr);
    check(avcodec_parameters_copy(o->codecpar, s->codecpar), "copy track");
    o->codecpar->codec_tag = 0;
    o->time_base = s->time_base;
    av_dict_copy(&o->metadata, s->metadata, 0);
    // Which recording this part of a take came from: its file name, the folder being the same.
    const auto slash = input.find_last_of("/\\");
    av_dict_set(&out->metadata, kTakeTag, (slash == std::string::npos ? input : input.substr(slash + 1)).c_str(), 0);
    if ((out->oformat->flags & AVFMT_NOFILE) == 0) check(avio_open(&out->pb, output.c_str(), AVIO_FLAG_WRITE), "open " + output);
    check(avformat_write_header(out.get(), nullptr), "write header");

    std::unique_ptr<AVPacket, PacketFree> pkt(av_packet_alloc());
    std::int64_t first = AV_NOPTS_VALUE;
    while (av_read_frame(in.get(), pkt.get()) >= 0) {
        if (pkt->stream_index != stream || pkt->pts == AV_NOPTS_VALUE || (pkt->flags & AV_PKT_FLAG_CORRUPT) != 0) {
            av_packet_unref(pkt.get());
            continue;
        }
        // From 0, so the new file's length is the track's own.
        if (first == AV_NOPTS_VALUE) first = s->start_time != AV_NOPTS_VALUE ? s->start_time : pkt->pts;
        pkt->pts -= first;
        if (pkt->dts != AV_NOPTS_VALUE) pkt->dts -= first;
        av_packet_rescale_ts(pkt.get(), s->time_base, o->time_base);
        pkt->stream_index = 0;
        pkt->pos = -1;
        check(av_interleaved_write_frame(out.get(), pkt.get()), "write");
    }
    check(av_write_trailer(out.get()), "finish " + output);
}

std::string takeOf(const std::string& input)
{
    AVFormatContext* rawIn = nullptr;
    if (avformat_open_input(&rawIn, input.c_str(), nullptr, nullptr) < 0) return {};
    std::unique_ptr<AVFormatContext, InputCloser> in(rawIn);
    const AVDictionaryEntry* e = av_dict_get(in->metadata, kTakeTag, nullptr, 0);
    return e != nullptr ? std::string(e->value) : std::string();
}

} // namespace canawesome::media
