// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Listens to audio devices without recording them, for level meters shown before a recording starts. Qt-free.
#pragma once

#include "canawesome/capture/Audio.hpp"

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace canawesome::capture {

// Devices open, close and are retried on a thread of their own, because opening one can take a good part of a
// second. Every call here returns at once, except the destructor, which waits for the devices to close.
class AudioLevels {
public:
    using Opener = std::function<std::unique_ptr<AudioCapture>(const std::string& id)>;

    struct Level {
        std::string id;
        double db = -120;    // the peak now, dBFS, falling 20 dB a second as a recording's own meter does
        std::string problem; // why the device could not be opened; empty while it is heard
    };

    // retryAfter: how long a device may fail to open, or send nothing, before it is opened again. That finds
    // one plugged back in, let go by another app, or replaced as the system's default. System audio sends
    // nothing while nothing plays, so it is opened again too, which does no harm.
    explicit AudioLevels(Opener open = createAudioCapture,
                         std::chrono::milliseconds retryAfter = std::chrono::milliseconds(2000));
    ~AudioLevels();
    AudioLevels(const AudioLevels&) = delete;
    AudioLevels& operator=(const AudioLevels&) = delete;

    // The devices to listen to, by the ids createAudioCapture takes; the others are let go. Empty: none.
    void listen(std::vector<std::string> ids);
    // One for each device asked for, in that order.
    [[nodiscard]] std::vector<Level> levels() const;

private:
    struct Source;
    void run();

    Opener open_;
    std::chrono::milliseconds retryAfter_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<std::shared_ptr<Source>> wanted_; // under mutex_
    bool changed_ = false;                        // under mutex_
    bool stopping_ = false;                       // under mutex_
    std::thread worker_;                          // last: it uses the rest
};

} // namespace canawesome::capture
