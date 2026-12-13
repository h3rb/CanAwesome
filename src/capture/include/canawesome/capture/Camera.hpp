// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/capture/Capture.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace canawesome::capture {

struct CameraInfo {
    std::string id;   // stable across runs (Windows: the device's symbolic link)
    std::string name; // shown to people and stored as the track title
};

struct CameraOptions {
    std::string id;     // from listCameras()
    int width = 1920;   // wanted size and rate: the closest mode the camera offers is used
    int height = 1080;
    double fps = 30;
};

// The mode the camera was opened in.
struct CameraMode {
    int width = 0;
    int height = 0;
    double fps = 0;
    std::string format; // what the camera sends: NV12, YUY2, MJPG, ...
};

struct CameraStats {
    std::uint64_t frames = 0;        // delivered to the callback
    std::uint64_t gaps = 0;          // the camera reported a discontinuity (dropped frames on its side)
    std::uint64_t readErrors = 0;
    // Where frame times come from: "device" (the driver's capture time), "sample" (the reader's sample
    // time; both on the capture clock), or "arrival" (when the frame reached us, late by the camera's latency).
    std::string clock;
    double lagMs = 0; // last frame: how long before its arrival it was captured (0 with the arrival clock)
    std::string error; // set when the camera stopped sending pictures by itself (unplugged, taken over)
};

// A webcam. Frames are BGRA textures on the camera's own native device (ID3D11Device* on Windows), timed
// on the capture clock (monotonicNowNs), so a camera track lines up with the screen and audio tracks.
class CameraCapture {
public:
    virtual ~CameraCapture() = default;
    // Throws std::runtime_error when the camera cannot be opened (missing, in use, no usable mode, no USB
    // bandwidth left), with a message fit to show people. Starts the camera streaming and waits for its first
    // picture, so a camera that cannot stream fails here rather than after the recording started.
    virtual CameraMode open(const CameraOptions& options) = 0;
    [[nodiscard]] virtual void* device() const = 0;
    // Frames arrive on a backend thread until stop().
    virtual void start(FrameCallback onFrame) = 0;
    virtual void stop() = 0;
    [[nodiscard]] virtual CameraStats stats() const = 0;
};

[[nodiscard]] std::vector<CameraInfo> listCameras();
// nullptr when the platform has no camera backend yet.
[[nodiscard]] std::unique_ptr<CameraCapture> createCameraCapture();

} // namespace canawesome::capture
