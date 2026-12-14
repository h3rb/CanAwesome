// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// One recording file with a track per source: the screen, each microphone, system audio. Every track is
// timed from the same origin on the capture clock, so the editor can line them up without guessing. Qt-free.
#pragma once

#include "canawesome/capture/Audio.hpp"
#include "canawesome/media/AudioSync.hpp"
#include "canawesome/media/VideoEncoder.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace canawesome::media {

struct AudioTrackOptions {
    std::string title;            // track name stored in the file, e.g. the device's name
    std::string codec = "flac";   // flac (lossless, the default for editing), aac, opus
    int sampleRate = 48000;
    int channels = 0;             // 0: a mono source stays mono, anything else becomes stereo
    bool driftCorrection = true;  // off: only gaps are filled, the device clock is trusted
    // Samples come from a render (export), not a device: submit() waits for room instead of dropping, and
    // no silence is filled in from the wall clock.
    bool offline = false;
};

struct AudioTrackStats {
    std::string title;
    std::string codec;
    bool system = false;
    int inputRate = 0;
    int inputChannels = 0;
    std::uint64_t packets = 0;          // packets written (after the origin)
    std::uint64_t discontinuities = 0;  // the device reported lost data
    std::uint64_t queueDrops = 0;       // packets dropped because the writer fell 10 s behind
    std::uint64_t silenceFills = 0;     // silence written while the device sent nothing (quiet system audio)
    std::int64_t samplesOut = 0;
    double durationS = 0;
    double peakDb = -120;               // loudest sample, dBFS: shows the device really captured sound
    double rmsDb = -120;
    double levelDb = -120;              // live meter: the latest peaks, falling 20 dB a second (dBFS)
    double deviceDriftPpm = 0;          // device clock against the capture clock, from device timestamps
    double arrivalDriftPpm = 0;         // the same from packet arrival times: a cross-check on the timestamps
    double driftSpanS = 0;              // 0: not measured (lost data, or system audio went quiet)
    AudioSyncStats sync;
    std::string error;                  // set when the track stopped early (encoder failure)
};

class AudioTrackEncoder {
public:
    virtual ~AudioTrackEncoder() = default;
    // Called on the capture thread. Copies the samples and returns at once.
    virtual void submit(const capture::AudioPacket& packet) = 0;
    [[nodiscard]] virtual AudioTrackStats stats() const = 0;
};

class Recording {
public:
    virtual ~Recording() = default;
    // Add every track before start(). options.path is ignored; the recording's path is used.
    virtual VideoEncoder& addVideo(const EncoderOptions& options, void* device) = 0;
    virtual AudioTrackEncoder& addAudio(const AudioTrackOptions& options, const capture::AudioFormat& format,
                                        bool system) = 0;
    // Writes the file header. originNs (capture clock) is time zero for every track; anything captured
    // earlier is dropped.
    virtual void start(std::int64_t originNs) = 0;
    // Holds every track still from nowNs: whatever is captured until resume() is dropped, audio tracks stop
    // filling quiet gaps, and on resume() time zero moves on by the pause so the file plays straight through
    // it. Pausing twice, or resuming when not paused, does nothing. finish() while paused ends at the pause.
    virtual void pause(std::int64_t nowNs) = 0;
    virtual void resume(std::int64_t nowNs) = 0;
    // Drains every encoder, pads audio tracks to endNs and closes the file.
    virtual void finish(std::int64_t endNs) = 0;
    // Replay recordings (RecordingOptions::replaySeconds): writes the last replaySeconds to `path`, from the
    // screen's keyframe just before that span (so up to a second or so more), timed from 0; the recording
    // goes on. Returns the seconds written.
    // Throws std::logic_error for an ordinary recording, std::runtime_error when nothing is kept yet or the
    // file cannot be written.
    virtual double saveReplay(const std::string& path) = 0;
};

// A named part of the file, from startNs to endNs (file time), shown by players as a chapter.
struct Chapter {
    std::int64_t startNs = 0;
    std::int64_t endNs = 0;
    std::string title;
};

struct RecordingOptions {
    // Recordings: written so that whatever is on disk when the app dies plays (MP4 in one-second fragments,
    // Matroska clusters closed every second). Exports turn it off: a plain MP4 with its index at the front
    // (faststart), which every player and editor reads and which seeks at once on the web.
    bool crashSafe = true;
    std::vector<Chapter> chapters; // written into the file (MP4 and Matroska)
    // > 0: a replay recording. Nothing goes to the path (it only names the format); the encoded packets of
    // the last replaySeconds, plus up to two seconds so a keyframe is always among them, stay in memory
    // until saveReplay() writes them out.
    double replaySeconds = 0;
};

// nullptr when this build has no FFmpeg.
[[nodiscard]] std::unique_ptr<Recording> createRecording(const std::string& path, const RecordingOptions& options = {});

} // namespace canawesome::media
