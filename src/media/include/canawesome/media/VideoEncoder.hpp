// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Video encoder fed straight from capture textures: hardware where there is one, else a software fallback. Qt-free.
#pragma once

#include "canawesome/capture/Capture.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace canawesome::media {

struct EncoderOptions {
    std::string path;            // container from the extension; .mkv survives a crash mid-recording
    int width = 0;               // output size; frames are scaled to fit and letterboxed
    int height = 0;
    int fps = 120;               // nominal rate for rate control; timestamps stay variable
    std::string codec = "h264";  // h264 or hevc
    std::string encoder = "auto"; // Windows: auto, nvenc, amf, mf, software. Linux: auto, vaapi, nvenc, software.
                                  // auto tries the hardware encoders, then software (stats name ends "(software)").
    std::string convert = "auto"; // Linux VA-API: "auto" converts to NV12 on the GPU when it can, "cpu" forces swscale
    std::int64_t bitrate = 0;    // bits per second, 0 = picked from size and fps
    std::string title = "Screen"; // track name stored in the file
    // Frames come from a render (export), not a live source: submit() waits for room in the queue
    // instead of dropping the frame.
    bool offline = false;
};

// The presentation time to encode a frame with, in microseconds from the recording's start, or -1 to
// skip the frame. Matroska stores whole milliseconds, so two frames less than a millisecond apart would
// share a timestamp in the file, and players drop or stutter on such pairs. Windows delivers frames that
// close together when the cursor moves fast. Such a frame (or one whose clock went backwards) is skipped:
// the next frame shows the same screen a moment later. lastPts is the last value returned (-1 at first).
[[nodiscard]] constexpr std::int64_t framePts(std::int64_t sinceStartNs, std::int64_t lastPts)
{
    const std::int64_t pts = sinceStartNs / 1000;
    const auto millisecond = [](std::int64_t us) { return (us + 500) / 1000; }; // as the muxer rounds
    if (lastPts >= 0 && millisecond(pts) <= millisecond(lastPts)) return -1;
    return pts;
}

struct EncoderStats {
    std::string encoderName;
    std::uint64_t submitted = 0;      // frames accepted for encoding
    std::uint64_t droppedBusy = 0;    // rejected because the encoder fell behind
    std::uint64_t coalesced = 0;      // skipped: same millisecond as the frame before (see framePts)
    std::uint64_t packets = 0;
    std::uint64_t bytes = 0;
};

class VideoEncoder {
public:
    virtual ~VideoEncoder() = default;
    // device: the capture backend's native device (ID3D11Device*; unused on Linux). Throws std::runtime_error.
    virtual void open(const EncoderOptions& options, void* device) = 0;
    // Called on the capture thread. Converts on the GPU (or queues a GPU copy for the software path) and
    // queues; never waits for the encoder unless options.offline.
    // Returns false when the frame was dropped because the encoder is behind.
    virtual bool submit(const capture::VideoFrame& frame) = 0;
    // Drains the encoder and closes the file.
    virtual void finish() = 0;
    [[nodiscard]] virtual EncoderStats stats() const = 0;
};

// nullptr when this build has no encode path (no FFmpeg).
[[nodiscard]] std::unique_ptr<VideoEncoder> createHardwareEncoder();

} // namespace canawesome::media
