// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// One audio track of a recording: device packets -> swresample (rate, layout, format, drift stretch)
// -> encoder (FLAC by default) -> shared muxer. Runs on its own thread so a slow disk never blocks the
// capture thread. AudioSync decides when to stretch, pad or trim; this file only carries it out.
#include "AudioTrack.hpp"

extern "C" {
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace canawesome::media {

namespace {

constexpr double kMaxQueuedS = 10.0;   // packets waiting for the writer before new ones are dropped
constexpr double kFillAfterS = 0.3;    // no packet for this long: write silence (system audio goes quiet)
constexpr double kFillLagS = 0.2;      // ...up to this far behind now, so a late real packet still fits

void check(int code, const char* what)
{
    if (code < 0) {
        char buf[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(code, buf, sizeof(buf));
        throw std::runtime_error(std::string(what) + ": " + buf);
    }
}

double toDb(double v)
{
    return v > 1e-6 ? 20.0 * std::log10(v) : -120.0;
}

struct Queued {
    std::vector<float> samples;
    int frames = 0;
    std::int64_t timestampNs = 0;
    std::int64_t arrivalNs = 0;
    std::uint64_t devicePosition = 0;
    bool discontinuity = false;
};

class FfmpegAudioTrack final : public AudioTrackEncoder {
public:
    FfmpegAudioTrack(std::shared_ptr<Muxer> muxer, const Origin* origin, const AudioTrackOptions& options,
                     const capture::AudioFormat& format, bool system)
        : muxer_(std::move(muxer)), origin_(origin), options_(options), in_(format)
    {
        stats_.title = options.title;
        stats_.codec = options.codec;
        stats_.system = system;
        stats_.inputRate = format.sampleRate;
        stats_.inputChannels = format.channels;
        AudioSyncOptions so;
        so.sampleRate = options.sampleRate;
        sync_ = AudioSync(so);
        openCodec();
        openResampler();
        stream_ = muxer_->addStream(codec_, options.title);
        if (system) markSpeakersStream(stream_);
        fifo_ = av_audio_fifo_alloc(codec_->sample_fmt, codec_->ch_layout.nb_channels, frameSize_ * 4);
        worker_ = std::thread([this] { loop(); });
    }

    ~FfmpegAudioTrack() override
    {
        stopWorker();
        av_audio_fifo_free(fifo_);
        swr_free(&swr_);
        avcodec_free_context(&codec_);
    }

    void submit(const capture::AudioPacket& p) override
    {
        Queued q;
        q.frames = p.frames;
        q.timestampNs = p.timestampNs;
        q.arrivalNs = p.arrivalNs;
        q.devicePosition = p.devicePosition;
        q.discontinuity = p.discontinuity;
        q.samples.assign(p.samples, p.samples + static_cast<std::size_t>(p.frames) * static_cast<std::size_t>(in_.channels));
        {
            std::unique_lock lock(mutex_);
            if (options_.offline) {
                space_.wait(lock, [&] { return queuedFrames_ <= kMaxQueuedS * in_.sampleRate || stopping_ || failed_; });
            }
            if (queuedFrames_ > kMaxQueuedS * in_.sampleRate) {
                ++stats_.queueDrops;
                return;
            }
            queuedFrames_ += p.frames;
            queue_.push_back(std::move(q));
        }
        wake_.notify_one();
    }

    AudioTrackStats stats() const override
    {
        std::lock_guard lock(mutex_);
        AudioTrackStats s = stats_;
        s.levelDb = toDb(levelNow(std::chrono::steady_clock::now()));
        return s;
    }

    // Called by the recording after capture stopped: write what is queued, pad to endNs, flush.
    void finish(std::int64_t endNs)
    {
        stopWorker();
        const std::int64_t origin = origin_->load();
        if (origin < 0 || finished_ || failed_) return;
        finished_ = true;
        const double target = static_cast<double>(endNs - origin) / 1e9 * options_.sampleRate;
        const double short_ = target - position();
        if (short_ > 0) injectSilence(short_);
        // Drain the resampler, then the fifo (last frame padded if the codec needs full frames), then the codec.
        drainResampler();
        encodeFifo(true);
        check(avcodec_send_frame(codec_, nullptr), "flush audio encoder");
        writePackets();
        std::lock_guard lock(mutex_);
        stats_.samplesOut = nextPts_;
        stats_.durationS = static_cast<double>(nextPts_) / options_.sampleRate;
        stats_.sync = sync_.stats();
        const bool measurable = !driftBroken_ && sync_.stats().gapsFilled == 0 && stats_.silenceFills == 0;
        stats_.deviceDriftPpm = deviceDrift_.ppm();
        stats_.arrivalDriftPpm = arrivalDrift_.ppm();
        stats_.driftSpanS = measurable ? deviceDrift_.spanS() : 0;
        stats_.peakDb = toDb(peak_);
        stats_.rmsDb = sumSquaresCount_ > 0 ? toDb(std::sqrt(sumSquares_ / sumSquaresCount_)) : -120.0;
    }

private:
    void openCodec()
    {
        const AVCodec* codec = avcodec_find_encoder_by_name(options_.codec == "opus" ? "libopus" : options_.codec.c_str());
        if (codec == nullptr) throw std::runtime_error("audio codec " + options_.codec + " is not in this FFmpeg build");
        codec_ = avcodec_alloc_context3(codec);
        codec_->sample_rate = options_.sampleRate;
        const int channels = options_.channels > 0 ? options_.channels : (in_.channels == 1 ? 1 : 2);
        av_channel_layout_default(&codec_->ch_layout, channels);
        codec_->time_base = AVRational{1, options_.sampleRate};

        // FLAC: 24-bit in 32-bit samples. Otherwise the codec's first supported format.
        int count = 0;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
        const void* formats = nullptr;
        avcodec_get_supported_config(codec_, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &formats, &count);
        const auto* list = static_cast<const AVSampleFormat*>(formats);
#else // FFmpeg 6 (Ubuntu 24.04, Debian 12)
        const AVSampleFormat* list = codec->sample_fmts;
        while (list != nullptr && list[count] != AV_SAMPLE_FMT_NONE) ++count;
#endif
        codec_->sample_fmt = count > 0 ? list[0] : AV_SAMPLE_FMT_FLTP;
        for (int i = 0; i < count; ++i) {
            if (options_.codec == "flac" && list[i] == AV_SAMPLE_FMT_S32) {
                codec_->sample_fmt = AV_SAMPLE_FMT_S32;
                codec_->bits_per_raw_sample = 24;
            }
        }
        if (options_.codec == "aac") codec_->bit_rate = 256'000;
        if (options_.codec == "opus") codec_->bit_rate = 160'000;
        if (muxer_->needsGlobalHeader()) codec_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        check(avcodec_open2(codec_, codec, nullptr), "open audio encoder");
        variableFrames_ = (codec->capabilities & AV_CODEC_CAP_VARIABLE_FRAME_SIZE) != 0;
        smallLastFrame_ = (codec->capabilities & AV_CODEC_CAP_SMALL_LAST_FRAME) != 0;
        frameSize_ = codec_->frame_size > 0 ? codec_->frame_size : 1024;
    }

    void openResampler()
    {
        AVChannelLayout inLayout{};
        av_channel_layout_default(&inLayout, in_.channels);
        check(swr_alloc_set_opts2(&swr_, &codec_->ch_layout, codec_->sample_fmt, options_.sampleRate, &inLayout,
                                  AV_SAMPLE_FMT_FLT, in_.sampleRate, 0, nullptr),
              "resampler options");
        av_channel_layout_uninit(&inLayout);
        // Keep the resampler engaged even at equal rates: drift correction stretches through it.
        av_opt_set_int(swr_, "flags", SWR_FLAG_RESAMPLE, 0);
        check(swr_init(swr_), "resampler init");
    }

    // Output sample the next input sample will land on.
    double position() const
    {
        return static_cast<double>(nextPts_ + av_audio_fifo_size(fifo_) + swr_get_delay(swr_, options_.sampleRate));
    }

    void loop()
    {
        std::int64_t lastPacketNs = -1;
        for (;;) {
            Queued q;
            {
                std::unique_lock lock(mutex_);
                wake_.wait_for(lock, std::chrono::milliseconds(100), [&] { return stopping_ || !queue_.empty(); });
                if (queue_.empty()) {
                    if (stopping_) break;
                    lock.unlock();
                    try {
                        fillQuietGap(lastPacketNs);
                    } catch (const std::exception& e) {
                        fail(e.what());
                        break;
                    }
                    continue;
                }
                q = std::move(queue_.front());
                queue_.pop_front();
                queuedFrames_ -= q.frames;
            }
            space_.notify_all();
            lastPacketNs = q.arrivalNs;
            try {
                process(q);
            } catch (const std::exception& e) {
                fail(e.what());
                break;
            }
        }
    }

    // An encoder error ends this track; the recording and the other tracks go on.
    void fail(const char* what)
    {
        std::lock_guard lock(mutex_);
        failed_ = true;
        stats_.error = what;
        queue_.clear();
        queuedFrames_ = 0;
        space_.notify_all(); // an offline submit() waiting for room
    }

    // While the device sends nothing, keep the track growing with silence so the file stays playable and
    // interleaves without buffering video.
    void fillQuietGap(std::int64_t lastPacketNs)
    {
        const std::int64_t origin = origin_->load();
        if (origin < 0 || failed_ || options_.offline) return;
        const std::int64_t now = capture::monotonicNowNs();
        if (lastPacketNs >= 0 && static_cast<double>(now - lastPacketNs) / 1e9 < kFillAfterS) return;
        const double target = (static_cast<double>(now - origin) / 1e9 - kFillLagS) * options_.sampleRate;
        const double short_ = target - position();
        if (short_ > 0) {
            injectSilence(short_);
            encodeFifo(false);
            sync_.resync();
            std::lock_guard lock(mutex_);
            ++stats_.silenceFills;
        }
    }

    void process(Queued& q)
    {
        const std::int64_t origin = origin_->load();
        if (origin < 0) return; // before the recording started
        const double inRate = in_.sampleRate;
        const double outRate = options_.sampleRate;
        // The device clock, as the frames it delivered. (devicePosition is not used: some devices count it in
        // their native rate, before the engine converts.) Lost data or quiet system audio breaks the count;
        // stats() reports no figure then.
        deviceDrift_.add(framesReceived_ / inRate, static_cast<double>(q.timestampNs) / 1e9);
        framesReceived_ += q.frames;
        arrivalDrift_.add(framesReceived_ / inRate, static_cast<double>(q.arrivalNs) / 1e9);
        if (q.discontinuity && stats_.packets > 0) driftBroken_ = true;

        const float* data = q.samples.data();
        int frames = q.frames;
        double t = static_cast<double>(q.timestampNs - origin) / 1e9;
        if (t < 0) { // straddles the origin: keep only what came after it
            const int skip = static_cast<int>(std::ceil(-t * inRate));
            if (skip >= frames) return;
            data += static_cast<std::ptrdiff_t>(skip) * in_.channels;
            frames -= skip;
            t += skip / inRate;
        }
        const AudioSyncAction a = sync_.onPacket(t, position());
        if (a.insertSilence > 0) injectSilence(static_cast<double>(a.insertSilence));
        if (a.dropSamples > 0) {
            const int drop = static_cast<int>(std::llround(static_cast<double>(a.dropSamples) * inRate / outRate));
            if (drop >= frames) return;
            data += static_cast<std::ptrdiff_t>(drop) * in_.channels;
            frames -= drop;
        }
        if (a.compensate && options_.driftCorrection) {
            check(swr_set_compensation(swr_, static_cast<int>(a.compensationDelta),
                                       static_cast<int>(a.compensationDistance)),
                  "drift compensation");
        }

        double packetPeak = 0;
        for (int i = 0; i < frames * in_.channels; ++i) {
            const double v = data[i];
            packetPeak = std::max(packetPeak, std::abs(v));
            sumSquares_ += v * v;
        }
        peak_ = std::max(peak_, packetPeak);
        sumSquaresCount_ += static_cast<double>(frames) * in_.channels;

        const auto* in = reinterpret_cast<const std::uint8_t*>(data);
        convert(&in, frames);
        encodeFifo(false);
        std::lock_guard lock(mutex_);
        const auto now = std::chrono::steady_clock::now();
        level_ = std::max(levelNow(now), packetPeak);
        levelAt_ = now;
        ++stats_.packets;
        // Live, so a level meter can show the device is hearing something while it records.
        stats_.peakDb = toDb(peak_);
        if (q.discontinuity) ++stats_.discontinuities;
    }

    void injectSilence(double outputSamples)
    {
        const int in = static_cast<int>(std::llround(outputSamples * in_.sampleRate / options_.sampleRate));
        if (in <= 0) return;
        // The silence is buffered as input; push it through without ending the stream. A non-null input
        // of zero frames processes what is buffered, a null one would flush the filter.
        check(swr_inject_silence(swr_, in), "inject silence");
        const float none = 0;
        const auto* empty = reinterpret_cast<const std::uint8_t*>(&none);
        convert(&empty, 0);
    }

    // Runs input through the resampler into the fifo. in == nullptr flushes (end of the track).
    void convert(const std::uint8_t** in, int frames)
    {
        for (;;) {
            const int capacity = swr_get_out_samples(swr_, frames) + 4096;
            std::vector<std::uint8_t*> planes(static_cast<std::size_t>(codec_->ch_layout.nb_channels));
            check(av_samples_alloc(planes.data(), nullptr, codec_->ch_layout.nb_channels, capacity, codec_->sample_fmt, 0),
                  "resample buffer");
            const int got = swr_convert(swr_, planes.data(), capacity, in, frames);
            if (got > 0) av_audio_fifo_write(fifo_, reinterpret_cast<void**>(planes.data()), got);
            av_freep(&planes[0]);
            check(got, "resample");
            if (got < capacity) return; // everything that was ready is out
            frames = 0;                 // output was full: collect the rest
            if (in != nullptr) {
                static const float none = 0;
                static const auto* empty = reinterpret_cast<const std::uint8_t*>(&none);
                in = &empty;
            }
        }
    }

    void drainResampler() { convert(nullptr, 0); }

    void encodeFifo(bool final)
    {
        for (;;) {
            const int available = av_audio_fifo_size(fifo_);
            if (available == 0 || (available < frameSize_ && !final)) return;
            int n = std::min(available, frameSize_);
            AVFrame* frame = av_frame_alloc();
            frame->nb_samples = (n < frameSize_ && !variableFrames_ && !smallLastFrame_) ? frameSize_ : n;
            frame->format = codec_->sample_fmt;
            check(av_channel_layout_copy(&frame->ch_layout, &codec_->ch_layout), "frame layout");
            frame->sample_rate = options_.sampleRate;
            check(av_frame_get_buffer(frame, 0), "audio frame");
            av_samples_set_silence(frame->extended_data, 0, frame->nb_samples, codec_->ch_layout.nb_channels, codec_->sample_fmt);
            av_audio_fifo_read(fifo_, reinterpret_cast<void**>(frame->extended_data), n);
            frame->pts = nextPts_;
            nextPts_ += n;
            const int rc = avcodec_send_frame(codec_, frame);
            av_frame_free(&frame);
            check(rc, "encode audio");
            writePackets();
        }
    }

    void writePackets()
    {
        AVPacket* packet = av_packet_alloc();
        while (avcodec_receive_packet(codec_, packet) == 0) {
            muxer_->write(packet, codec_->time_base, stream_);
        }
        av_packet_free(&packet);
    }

    void stopWorker()
    {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_one();
        if (worker_.joinable()) worker_.join();
    }

    std::shared_ptr<Muxer> muxer_;
    const Origin* origin_;
    AudioTrackOptions options_;
    capture::AudioFormat in_;
    AVCodecContext* codec_ = nullptr;
    SwrContext* swr_ = nullptr;
    AVAudioFifo* fifo_ = nullptr;
    AVStream* stream_ = nullptr;
    int frameSize_ = 1024;
    bool variableFrames_ = false;
    bool smallLastFrame_ = false;
    std::int64_t nextPts_ = 0;
    AudioSync sync_;
    ClockDriftEstimator deviceDrift_;
    ClockDriftEstimator arrivalDrift_;
    double framesReceived_ = 0;
    bool driftBroken_ = false;
    double peak_ = 0;
    // The live meter (under mutex_): the last peak, falling 20 dB a second from when it was set.
    double level_ = 0;
    std::chrono::steady_clock::time_point levelAt_{};
    double levelNow(std::chrono::steady_clock::time_point now) const
    {
        const double s = std::chrono::duration<double>(now - levelAt_).count();
        return s <= 0 ? level_ : level_ * std::pow(10.0, -s); // -20 dB per second
    }
    double sumSquares_ = 0;
    double sumSquaresCount_ = 0;
    bool finished_ = false;
    std::atomic<bool> failed_{false};

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable space_; // offline: the queue has room again
    std::deque<Queued> queue_;
    double queuedFrames_ = 0;
    bool stopping_ = false;
    AudioTrackStats stats_;
    std::thread worker_;
};

} // namespace

std::unique_ptr<AudioTrackEncoder> createAudioTrack(std::shared_ptr<Muxer> muxer, const Origin* origin,
                                                    const AudioTrackOptions& options,
                                                    const capture::AudioFormat& format, bool system)
{
    return std::make_unique<FfmpegAudioTrack>(std::move(muxer), origin, options, format, system);
}

void finishAudioTrack(AudioTrackEncoder& track, std::int64_t endNs)
{
    static_cast<FfmpegAudioTrack&>(track).finish(endNs);
}

} // namespace canawesome::media
