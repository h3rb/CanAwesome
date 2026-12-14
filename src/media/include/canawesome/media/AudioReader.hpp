// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace canawesome::media {

// Reads a file's sound for export: every audio stream (a recording keeps each microphone and the system
// audio on its own track) decoded, resampled to one rate and channel count, and summed into one stream of
// interleaved float samples.
//
// A recording marks its speakers (system audio) stream (see isSpeakersStream in the FFmpeg code); with
// `skipSpeakers`, that stream is left out: its sound plays from a file of its own on a track of its own.
class AudioReader {
public:
    virtual ~AudioReader() = default;

    // Throws std::runtime_error if the file cannot be opened. A file with no audio opens and reads silence.
    static std::unique_ptr<AudioReader> open(const std::string& path, int sampleRate = 48000, int channels = 2,
                                             bool skipSpeakers = false);

    // Audio streams found in the file.
    [[nodiscard]] virtual int streams() const = 0;
    // How long the file is, from its header (0: it does not say).
    [[nodiscard]] virtual std::int64_t durationNs() const { return 0; }
    // The next read starts at this time from the start of the file (sample-accurate).
    virtual void seek(std::int64_t ns) = 0;
    // Fills `frames` samples per channel, interleaved. Past the end of the file (or of a shorter stream),
    // the missing part is silence.
    virtual void read(float* out, int frames) = 0;
};

} // namespace canawesome::media
