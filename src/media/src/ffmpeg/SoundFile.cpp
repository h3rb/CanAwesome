// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Whole sound files in and out through FFmpeg, for the audio editor.
#include "canawesome/media/SoundFile.hpp"

#include "canawesome/media/AudioReader.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <type_traits>

namespace canawesome::media {

namespace {

std::string errorText(int err)
{
    char buf[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(err, buf, sizeof(buf));
    return buf;
}

void check(int r, const std::string& what)
{
    if (r < 0) throw std::runtime_error(what + ": " + errorText(r));
}

struct Spec {
    const char* id;
    const char* name;
    const char* extension;
    const char* muxer;
    std::vector<const char*> encoders; // tried in order
    bool lossless;
    std::vector<int> bits;
    std::vector<int> bitrates;
    int defaultBitrate;
};

const std::vector<Spec>& specs()
{
    static const std::vector<Spec> s = {
        {"wav", "WAV (uncompressed)", "wav", "wav", {}, true, {16, 24, 32}, {}, 0},
        {"flac", "FLAC (lossless, smaller)", "flac", "flac", {"flac"}, true, {16, 24}, {}, 0},
        {"mp3", "MP3", "mp3", "mp3", {"libmp3lame"}, false, {}, {96, 128, 160, 192, 256, 320}, 192},
        {"ogg", "Ogg Vorbis", "ogg", "ogg", {"libvorbis", "vorbis"}, false, {}, {96, 128, 160, 192, 256, 320}, 192},
        {"opus", "Opus", "opus", "opus", {"libopus", "opus"}, false, {}, {48, 64, 96, 128, 160, 192, 256}, 128},
        {"m4a", "M4A (AAC)", "m4a", "ipod", {"aac"}, false, {}, {96, 128, 160, 192, 256, 320}, 256},
        {"alac", "M4A (Apple Lossless)", "m4a", "ipod", {"alac"}, true, {16, 24}, {}, 0},
        {"aiff", "AIFF (uncompressed)", "aiff", "aiff", {"pcm_s16be"}, true, {16, 24}, {}, 0},
    };
    return s;
}

const AVCodec* findEncoder(const Spec& spec, int bits)
{
    if (std::string(spec.id) == "aiff") return avcodec_find_encoder_by_name(bits == 24 ? "pcm_s24be" : "pcm_s16be");
    for (const char* name : spec.encoders)
        if (const AVCodec* c = avcodec_find_encoder_by_name(name)) return c;
    return nullptr;
}

template <typename T>
std::vector<T> supported(const AVCodecContext* ctx, const AVCodec* codec, int which)
{
    std::vector<T> out;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void* list = nullptr;
    int count = 0;
    if (avcodec_get_supported_config(ctx, codec, static_cast<AVCodecConfig>(which), 0, &list, &count) >= 0 && list != nullptr) {
        const auto* l = static_cast<const T*>(list);
        out.assign(l, l + count);
    }
#else // FFmpeg 6 (Ubuntu 24.04, Debian 12)
    (void)ctx;
    if (which == AV_CODEC_CONFIG_SAMPLE_FORMAT) {
        if constexpr (std::is_same_v<T, AVSampleFormat>)
            for (const AVSampleFormat* f = codec->sample_fmts; f != nullptr && *f != AV_SAMPLE_FMT_NONE; ++f) out.push_back(*f);
    } else if (which == AV_CODEC_CONFIG_SAMPLE_RATE) {
        if constexpr (std::is_same_v<T, int>)
            for (const int* r = codec->supported_samplerates; r != nullptr && *r != 0; ++r) out.push_back(*r);
    }
#endif
    return out;
}

struct Closer {
    AVFormatContext* in = nullptr;
    AVFormatContext* out = nullptr;
    AVCodecContext* codec = nullptr;
    SwrContext* swr = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* packet = nullptr;
    ~Closer()
    {
        av_packet_free(&packet);
        av_frame_free(&frame);
        swr_free(&swr);
        avcodec_free_context(&codec);
        if (in != nullptr) avformat_close_input(&in);
        if (out != nullptr) {
            if (out->pb != nullptr && !(out->oformat->flags & AVFMT_NOFILE)) avio_closep(&out->pb);
            avformat_free_context(out);
        }
    }
};

} // namespace

std::vector<SoundFormat> soundFormats()
{
    std::vector<SoundFormat> out;
    for (const Spec& s : specs()) {
        SoundFormat f;
        f.id = s.id;
        f.name = s.name;
        f.extension = s.extension;
        f.lossless = s.lossless;
        f.bits = s.bits;
        f.bitrates = s.bitrates;
        f.defaultBitrate = s.defaultBitrate;
        f.available = std::string(s.id) == "wav" || (findEncoder(s, 16) != nullptr && av_guess_format(s.muxer, nullptr, nullptr) != nullptr);
        out.push_back(std::move(f));
    }
    return out;
}

SoundBuffer readSoundFile(const std::string& path, int maxChannels)
{
    if (soundFormatForPath(path) == "wav") {
        try {
            SoundBuffer b = readWav(path);
            return b.channels > maxChannels ? convertChannels(b, maxChannels) : b;
        } catch (const std::exception&) {
            // A WAV this reader does not know (ADPCM, A-law...): FFmpeg may.
        }
    }
    Closer c;
    check(avformat_open_input(&c.in, path.c_str(), nullptr, nullptr), "cannot open " + path);
    check(avformat_find_stream_info(c.in, nullptr), "cannot read " + path);
    int audioStreams = 0, rate = 0, channels = 0;
    for (unsigned i = 0; i < c.in->nb_streams; ++i) {
        const AVCodecParameters* p = c.in->streams[i]->codecpar;
        if (p->codec_type != AVMEDIA_TYPE_AUDIO) continue;
        ++audioStreams;
        rate = (std::max)(rate, p->sample_rate);
        channels = (std::max)(channels, p->ch_layout.nb_channels);
    }
    if (audioStreams == 0) throw std::runtime_error(path + " has no sound");
    channels = std::clamp(channels, 1, maxChannels);
    if (rate <= 0) rate = 48000;

    if (audioStreams > 1) {
        // A recording with a track per microphone: every track mixed, as the timeline plays it.
        const std::int64_t ns = c.in->duration > 0 ? c.in->duration * (1'000'000'000 / AV_TIME_BASE) : 0;
        auto reader = AudioReader::open(path, rate, channels);
        const auto frames = static_cast<std::size_t>(ns * rate / 1'000'000'000);
        SoundBuffer out(rate, channels, frames);
        reader->read(out.samples.data(), static_cast<int>(frames));
        return out;
    }

    const int index = av_find_best_stream(c.in, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    check(index, path + ": no sound stream");
    AVStream* st = c.in->streams[index];
    const AVCodec* dec = avcodec_find_decoder(st->codecpar->codec_id);
    if (dec == nullptr) throw std::runtime_error(path + ": this FFmpeg build cannot decode its sound");
    c.codec = avcodec_alloc_context3(dec);
    check(avcodec_parameters_to_context(c.codec, st->codecpar), "decoder parameters");
    c.codec->pkt_timebase = st->time_base;
    check(avcodec_open2(c.codec, dec, nullptr), "open decoder");
    AVChannelLayout outLayout{};
    av_channel_layout_default(&outLayout, channels);
    check(swr_alloc_set_opts2(&c.swr, &outLayout, AV_SAMPLE_FMT_FLT, rate, &c.codec->ch_layout, c.codec->sample_fmt,
                              c.codec->sample_rate, 0, nullptr),
          "resampler");
    av_channel_layout_uninit(&outLayout);
    check(swr_init(c.swr), "resampler");
    c.packet = av_packet_alloc();
    c.frame = av_frame_alloc();
    SoundBuffer out(rate, channels);
    if (c.in->duration > 0) out.samples.reserve(static_cast<std::size_t>(c.in->duration / AV_TIME_BASE + 1) * static_cast<std::size_t>(rate * channels));
    std::vector<float> tmp;
    auto drain = [&]() {
        while (avcodec_receive_frame(c.codec, c.frame) >= 0) {
            const int maxOut = swr_get_out_samples(c.swr, c.frame->nb_samples);
            tmp.resize(static_cast<std::size_t>(maxOut) * static_cast<std::size_t>(channels));
            auto* dst = reinterpret_cast<std::uint8_t*>(tmp.data());
            const int got = swr_convert(c.swr, &dst, maxOut, const_cast<const std::uint8_t**>(c.frame->extended_data), c.frame->nb_samples);
            if (got > 0) out.samples.insert(out.samples.end(), tmp.begin(), tmp.begin() + static_cast<std::ptrdiff_t>(got) * channels);
            av_frame_unref(c.frame);
        }
    };
    while (av_read_frame(c.in, c.packet) >= 0) {
        if (c.packet->stream_index == index && avcodec_send_packet(c.codec, c.packet) >= 0) drain();
        av_packet_unref(c.packet);
    }
    avcodec_send_packet(c.codec, nullptr);
    drain();
    // What the resampler still holds.
    const int rest = swr_get_out_samples(c.swr, 0);
    if (rest > 0) {
        tmp.resize(static_cast<std::size_t>(rest) * static_cast<std::size_t>(channels));
        auto* dst = reinterpret_cast<std::uint8_t*>(tmp.data());
        const int got = swr_convert(c.swr, &dst, rest, nullptr, 0);
        if (got > 0) out.samples.insert(out.samples.end(), tmp.begin(), tmp.begin() + static_cast<std::ptrdiff_t>(got) * channels);
    }
    return out;
}

void writeSoundFile(const std::string& path, const SoundBuffer& sound, const SoundWriteOptions& options)
{
    const std::string id = options.format.empty() ? soundFormatForPath(path) : options.format;
    const auto& all = specs();
    const auto it = std::find_if(all.begin(), all.end(), [&](const Spec& s) { return id == s.id; });
    if (it == all.end()) throw std::runtime_error("unknown sound format for " + path);
    const Spec& spec = *it;
    if (id == "wav") {
        writeWav(path, options.rate > 0 && options.rate != sound.rate ? resample(sound, options.rate) : sound, options.bits);
        return;
    }
    const AVCodec* enc = findEncoder(spec, options.bits);
    if (enc == nullptr) throw std::runtime_error(std::string("this build of FFmpeg cannot write ") + spec.name);

    Closer c;
    check(avformat_alloc_output_context2(&c.out, nullptr, spec.muxer, path.c_str()), "output format");
    AVStream* st = avformat_new_stream(c.out, nullptr);
    if (st == nullptr) throw std::runtime_error("cannot add a sound stream");
    c.codec = avcodec_alloc_context3(enc);
    av_channel_layout_default(&c.codec->ch_layout, sound.channels);

    // The rate: as asked, else the sound's own; snapped to one the encoder takes (Opus: 48 kHz only).
    int rate = options.rate > 0 ? options.rate : sound.rate;
    if (const auto rates = supported<int>(c.codec, enc, AV_CODEC_CONFIG_SAMPLE_RATE); !rates.empty() &&
        std::find(rates.begin(), rates.end(), rate) == rates.end()) {
        int best = rates.front();
        for (int r : rates)
            if (r >= rate && (best < rate || r < best)) best = r;
        if (best < rate) best = *std::max_element(rates.begin(), rates.end());
        rate = best;
    }
    c.codec->sample_rate = rate;
    c.codec->time_base = AVRational{1, rate};

    // The sample format: for lossless, one that keeps the bit depth; for lossy, the encoder's favourite.
    const auto fmts = supported<AVSampleFormat>(c.codec, enc, AV_CODEC_CONFIG_SAMPLE_FORMAT);
    AVSampleFormat fmt = fmts.empty() ? AV_SAMPLE_FMT_FLTP : fmts.front();
    if (spec.lossless) {
        const bool deep = options.bits > 16;
        for (AVSampleFormat f : fmts) {
            const AVSampleFormat packed = av_get_packed_sample_fmt(f);
            if ((deep && packed == AV_SAMPLE_FMT_S32) || (!deep && packed == AV_SAMPLE_FMT_S16)) {
                fmt = f;
                break;
            }
        }
        if (deep) c.codec->bits_per_raw_sample = 24;
    }
    c.codec->sample_fmt = fmt;
    if (!spec.lossless) {
        const int kbps = options.bitrateKbps > 0 ? options.bitrateKbps : spec.defaultBitrate;
        c.codec->bit_rate = static_cast<std::int64_t>(kbps) * 1000;
    }
    if (enc->capabilities & AV_CODEC_CAP_EXPERIMENTAL) c.codec->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    if (c.out->oformat->flags & AVFMT_GLOBALHEADER) c.codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    check(avcodec_open2(c.codec, enc, nullptr), std::string("open the ") + spec.name + " encoder");
    check(avcodec_parameters_from_context(st->codecpar, c.codec), "stream parameters");
    st->time_base = c.codec->time_base;

    AVChannelLayout inLayout{};
    av_channel_layout_default(&inLayout, sound.channels);
    check(swr_alloc_set_opts2(&c.swr, &c.codec->ch_layout, c.codec->sample_fmt, rate, &inLayout, AV_SAMPLE_FMT_FLT, sound.rate, 0, nullptr),
          "resampler");
    av_channel_layout_uninit(&inLayout);
    // 16-bit output gets triangular dither.
    if (av_get_packed_sample_fmt(c.codec->sample_fmt) == AV_SAMPLE_FMT_S16) av_opt_set_int(c.swr, "dither_method", SWR_DITHER_TRIANGULAR, 0);
    check(swr_init(c.swr), "resampler");

    if (!(c.out->oformat->flags & AVFMT_NOFILE)) check(avio_open(&c.out->pb, path.c_str(), AVIO_FLAG_WRITE), "cannot write " + path);
    check(avformat_write_header(c.out, nullptr), "write header");

    c.frame = av_frame_alloc();
    c.packet = av_packet_alloc();
    const bool variable = (enc->capabilities & AV_CODEC_CAP_VARIABLE_FRAME_SIZE) != 0;
    const int frameSize = (c.codec->frame_size > 0 && !variable) ? c.codec->frame_size : 4096;
    std::int64_t pts = 0;

    auto writePackets = [&]() {
        for (;;) {
            const int r = avcodec_receive_packet(c.codec, c.packet);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return;
            check(r, "encode");
            av_packet_rescale_ts(c.packet, c.codec->time_base, st->time_base);
            c.packet->stream_index = st->index;
            check(av_interleaved_write_frame(c.out, c.packet), "write");
        }
    };
    auto sendFrame = [&](int samples, bool flushOnly) {
        av_frame_unref(c.frame);
        c.frame->nb_samples = samples;
        c.frame->format = c.codec->sample_fmt;
        c.frame->sample_rate = rate;
        check(av_channel_layout_copy(&c.frame->ch_layout, &c.codec->ch_layout), "frame layout");
        check(av_frame_get_buffer(c.frame, 0), "frame buffer");
        const int got = swr_convert(c.swr, c.frame->extended_data, samples, nullptr, 0);
        if (got <= 0 && flushOnly) return false;
        c.frame->nb_samples = (std::max)(got, 0);
        if (c.frame->nb_samples == 0) return false;
        c.frame->pts = pts;
        pts += c.frame->nb_samples;
        check(avcodec_send_frame(c.codec, c.frame), "encode");
        writePackets();
        return true;
    };

    // Feed the resampler in pieces, taking out whole encoder frames as they are ready.
    const std::size_t total = sound.frames();
    const std::size_t piece = 16384;
    for (std::size_t at = 0; at < total; at += piece) {
        const auto n = static_cast<int>((std::min)(piece, total - at));
        const auto* src = reinterpret_cast<const std::uint8_t*>(sound.frame(at));
        check(swr_convert(c.swr, nullptr, 0, &src, n), "resample");
        while (swr_get_out_samples(c.swr, 0) >= frameSize) sendFrame(frameSize, false);
    }
    // The rest, then the encoder's own tail.
    while (sendFrame(frameSize, true)) {
    }
    check(avcodec_send_frame(c.codec, nullptr), "encode");
    writePackets();
    check(av_write_trailer(c.out), "finish " + path);
}

} // namespace canawesome::media
