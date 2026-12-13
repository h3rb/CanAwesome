// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/media/Recording.hpp"

#include "AudioTrack.hpp"
#include "Muxer.hpp"

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace canawesome::media {

namespace {

class FfmpegRecording final : public Recording {
public:
    FfmpegRecording(const std::string& path, const RecordingOptions& options) : muxer_(std::make_shared<Muxer>(path, options)) {}

    ~FfmpegRecording() override
    {
        try {
            finish(capture::monotonicNowNs());
        } catch (...) {
        }
    }

    VideoEncoder& addVideo(const EncoderOptions& options, void* device) override
    {
        auto encoder = createPlatformEncoder(muxer_, &origin_);
        encoder->open(options, device);
        video_.push_back(std::move(encoder));
        return *video_.back();
    }

    AudioTrackEncoder& addAudio(const AudioTrackOptions& options, const capture::AudioFormat& format,
                                bool system) override
    {
        audio_.push_back(createAudioTrack(muxer_, &origin_, options, format, system));
        return *audio_.back();
    }

    void start(std::int64_t originNs) override
    {
        muxer_->start();
        origin_ = originNs;
    }

    // Tracks drop anything while the shared origin is negative (as before start()), so a pause parks it there
    // and resume() puts it back, later by the length of the pause.
    void pause(std::int64_t nowNs) override
    {
        if (finished_ || pausedAtNs_ >= 0 || origin_.load() < 0) return;
        pausedAtNs_ = nowNs;
        heldOrigin_ = origin_.exchange(-1);
    }

    void resume(std::int64_t nowNs) override
    {
        if (pausedAtNs_ < 0) return;
        origin_ = heldOrigin_ + std::max<std::int64_t>(0, nowNs - pausedAtNs_);
        pausedAtNs_ = -1;
    }

    void finish(std::int64_t endNs) override
    {
        if (finished_) return;
        // Paused: moving the origin on by the pause makes the audio padding end where the pause began.
        resume(endNs);
        finished_ = true;
        for (auto& v : video_) v->finish();
        for (auto& a : audio_) finishAudioTrack(*a, endNs);
        muxer_->finish();
    }

    double saveReplay(const std::string& path) override { return muxer_->saveReplay(path); }

private:
    std::shared_ptr<Muxer> muxer_;
    Origin origin_{-1};
    std::int64_t pausedAtNs_ = -1; // capture clock; -1 when not paused
    std::int64_t heldOrigin_ = -1; // the origin during a pause
    std::vector<std::unique_ptr<VideoEncoder>> video_;
    std::vector<std::unique_ptr<AudioTrackEncoder>> audio_;
    bool finished_ = false;
};

} // namespace

std::unique_ptr<Recording> createRecording(const std::string& path, const RecordingOptions& options)
{
    return std::make_unique<FfmpegRecording>(path, options);
}

} // namespace canawesome::media
