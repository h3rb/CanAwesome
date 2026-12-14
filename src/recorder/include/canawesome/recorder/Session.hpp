// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/capture/Audio.hpp"
#include "canawesome/capture/Camera.hpp"
#include "canawesome/capture/Capture.hpp"
#include "canawesome/capture/FrameStats.hpp"
#include "canawesome/media/Recording.hpp"
#include "canawesome/media/VideoEncoder.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace canawesome::recorder {

// One webcam to record, on a video track of its own.
struct WebcamOptions {
    std::string id;                   // from capture::listCameras()
    int width = 1920;                 // wanted size and rate: the closest mode the camera offers is used
    int height = 1080;
    double fps = 30;
};

struct SessionOptions {
    std::string path;                 // output file; .mkv recommended (crash-safe, keeps track names).
                                      // Empty: measure only, no file and no encoders (no audio then)
    bool screen = true;               // false: audio and webcams only
    capture::TargetKind target = capture::TargetKind::Display;
    int display = 0;
    std::uintptr_t window = 0;
    capture::Rect region;             // inside the display or window; empty = all of it. Target Desktop: the
                                      // area in virtual-desktop pixels, on one display or across several
    int fps = 60;
    std::string codec = "h264";
    std::string encoder = "auto";
    std::vector<std::string> mics;    // audio device ids, one track each
    bool systemAudio = false;
    std::string systemDevice = "default-system";
    // Any number of webcams, each on its own track in this order. One that cannot be opened (in use by
    // another app, no USB bandwidth left, unplugged) is left out and named in SessionStatus::warnings; the
    // recording goes on with the rest. start() throws only when that leaves nothing to record.
    std::vector<WebcamOptions> webcams;
    bool recordInput = true;          // cursor and clicks to <path>.input.jsonl, for auto-zoom later
    // > 0: replay mode. Nothing is written to `path` (it only names the format) and no cursor file is kept;
    // the last replaySeconds stay in memory and saveReplay() writes them to a file of their own.
    double replaySeconds = 0;

    // Finer control, mostly for canawesome-cli capture. Defaults suit the app.
    int width = 0;                    // screen track size; 0 = the captured area's
    int height = 0;
    std::int64_t bitrate = 0;         // bits per second; 0 = picked from size and fps
    std::string convert = "auto";     // Linux VA-API colour conversion: auto or cpu
    std::string audioCodec = "flac";
    bool driftCorrection = true;
    bool drawCursor = false;
    std::string captureSession = "portal"; // Linux: portal or mutter (see capture::CaptureOptions)
    bool allowDmaBuf = false;

    std::string inputPath;            // cursor data file; empty = <path>.input.jsonl
    double sourceHz = 0;              // the screen source's rate for pacing; 0 = the display's refresh
    // Where screen frames come from; empty = capture::createScreenCapture(). For synthetic test sources.
    std::function<std::unique_ptr<capture::ScreenCapture>()> screenSource;
    // Where webcams come from; empty = capture::createCameraCapture(). For fake cameras in tests.
    std::function<std::unique_ptr<capture::CameraCapture>()> cameraSource;

    // Observers, called on capture threads; keep them short. For measurements and logs.
    std::function<void(std::int64_t timestampNs, bool kept)> onScreenFrame; // every delivered frame; kept = paced in
    std::function<void(std::size_t track, const capture::AudioPacket&)> onAudioPacket;
};

// What a finished session did, in detail: for measurements (canawesome-cli capture) and logs.
struct SessionReport {
    capture::Rect area;               // what the screen track shows
    double refreshHz = 0;             // the display's
    capture::FrameStats::Summary screen;
    media::EncoderStats screenEncoder;
    double submitMsAverage = 0;       // time the screen encoder took to accept a frame
    struct Camera {
        std::string name;             // the track's title
        capture::CameraMode mode;
        capture::CameraStats stats;
        std::uint64_t frames = 0;
        std::uint64_t dropped = 0;
        std::int64_t firstNs = -1;
        std::int64_t lastNs = -1;
        media::EncoderStats encoder;
    };
    std::vector<Camera> cameras;      // the webcams that recorded, in track order
    std::vector<std::string> warnings; // webcams left out or stopped early, and why
    std::vector<media::AudioTrackStats> audio;
    std::int64_t originNs = 0;
    std::int64_t endNs = 0;
};

struct TrackStatus {
    std::string title;
    std::string kind; // screen, webcam, mic, system
    std::uint64_t frames = 0;   // video frames encoded, or audio packets
    std::uint64_t dropped = 0;  // video frames the encoder refused because it was behind
    double peakDb = -120;       // audio: loudest sample so far
    std::string problem;        // webcam: why it stopped sending pictures mid-recording (the rest goes on)
    bool on = true;             // false: switched off with Session::setTrackOn
    double volume = 1;          // audio: the gain set with Session::setTrackVolume (1 as captured)
    double levelDb = -120;      // audio: live meter, the latest peaks falling 20 dB a second
};

struct SessionStatus {
    bool recording = false;
    bool paused = false;
    double seconds = 0;         // recorded so far, pauses left out
    std::vector<TrackStatus> tracks;
    std::string error; // the recording stopped by itself, and why
    // Webcams left out at the start or stopped since, and why; the recording goes on without them.
    std::vector<std::string> warnings;
};

// One recording: the screen (display, window or region), any number of microphones and system audio,
// and any number of webcams, in one crash-safe file, all timed from one origin. The same pipeline as
// `canawesome-cli capture`, without its measurements. While it runs, <path>.recording marks the file as
// unfinished; a marker left behind means the app stopped mid-recording (see findUnfinished).
class Session {
public:
    Session();
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Throws std::runtime_error (no such display or device, file not writable, no encoder).
    void start(const SessionOptions& options);
    // Drains every encoder and closes the file. Safe to call twice.
    void stop();
    // Replay mode: writes the last replaySeconds to `path` while recording goes on; returns the seconds
    // written. Callable from any thread. Throws std::logic_error when not recording in replay mode,
    // std::runtime_error when the file cannot be written.
    double saveReplay(const std::string& path);
    // Holds the recording still: nothing captured until resume() goes in the file, which plays straight
    // through the pause; the cursor file and status().seconds leave it out too. Not in replay mode, which
    // ignores it. Callable from any thread; pausing twice does nothing.
    void pause();
    void resume();
    // Switches one source off or on again mid-recording, by its place in status().tracks. Off, a microphone
    // or system audio records silence and a screen or webcam records black (Windows; elsewhere its track
    // holds the last picture), so every track keeps time. False when there is no such track.
    bool setTrackOn(std::size_t index, bool on);
    // Sets an audio track's volume from now on: 0 silent, 1 as captured, up to 2 (twice as loud). The index is
    // as for setTrackOn. False when it is not an audio track or nothing is recording.
    bool setTrackVolume(std::size_t index, double volume);
    [[nodiscard]] SessionStatus status() const;
    // Valid after stop().
    [[nodiscard]] SessionReport report() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

// Recordings in `folder` whose writer stopped without closing them (a .recording marker remains).
[[nodiscard]] std::vector<std::filesystem::path> findUnfinished(const std::filesystem::path& folder);
// Repairs an unfinished recording in place: rewrites it closed (media::repairRecording), keeps the cut-off
// original as <name>.cut-off<ext> and removes the marker. Throws std::runtime_error.
void recoverUnfinished(const std::filesystem::path& recording);

} // namespace canawesome::recorder
