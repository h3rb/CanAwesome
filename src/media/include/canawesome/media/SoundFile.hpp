// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Reading and writing whole sound files for the audio editor. WAV is read and written here directly; every
// other format goes through FFmpeg (LGPL shared build), when the app is built with it.
#pragma once

#include "canawesome/media/SoundBuffer.hpp"

#include <string>
#include <vector>

namespace canawesome::media {

struct SoundFormat {
    std::string id;        // "wav", "flac", "ogg", "opus", "mp3", "m4a", "alac", "aiff"
    std::string name;      // "FLAC (lossless)"
    std::string extension; // without the dot
    bool lossless = false;
    bool available = false; // this build can write it (FFmpeg has the encoder)
    std::vector<int> bits;  // choices of bit depth (lossless); 32 in WAV means 32-bit float
    std::vector<int> bitrates; // choices in kbit/s (lossy)
    int defaultBitrate = 0;
};

struct SoundWriteOptions {
    std::string format = "wav"; // a SoundFormat id; empty: from the file's extension
    int bits = 24;              // WAV, AIFF, FLAC, ALAC
    int bitrateKbps = 0;        // lossy formats; 0: the format's default
    int rate = 0;               // 0: the sound's own rate (Opus always writes 48 kHz)
};

// Every format the editor offers, in menu order, with whether this build can write it.
std::vector<SoundFormat> soundFormats();
// The format id for a file name's extension ("" when none fits).
std::string soundFormatForPath(const std::string& path);

// The first audio stream of a file (or every stream mixed, for a recording that keeps each microphone on its
// own track), decoded at its own rate. Throws std::runtime_error with the reason. `maxChannels`: more are
// folded down (surround to stereo).
SoundBuffer readSoundFile(const std::string& path, int maxChannels = 2);

// Writes `sound` to `path`. Throws std::runtime_error with the reason.
void writeSoundFile(const std::string& path, const SoundBuffer& sound, const SoundWriteOptions& options = {});

// The WAV parts, also used without FFmpeg. readWav throws std::runtime_error for a file it cannot read (not
// RIFF/RF64 WAVE, or a compressed WAV such as ADPCM).
SoundBuffer readWav(const std::string& path);
void writeWav(const std::string& path, const SoundBuffer& sound, int bits);

} // namespace canawesome::media
