// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Builds without FFmpeg: the audio editor reads and writes WAV only.
#include "canawesome/media/SoundFile.hpp"

#include <stdexcept>
#include <tuple>

namespace canawesome::media {

std::vector<SoundFormat> soundFormats()
{
    std::vector<SoundFormat> out;
    out.push_back({"wav", "WAV (uncompressed)", "wav", true, true, {16, 24, 32}, {}, 0});
    for (const auto& [id, name, ext, lossless] : {std::tuple{"flac", "FLAC (lossless, smaller)", "flac", true}, std::tuple{"mp3", "MP3", "mp3", false},
                                                  std::tuple{"ogg", "Ogg Vorbis", "ogg", false}, std::tuple{"opus", "Opus", "opus", false},
                                                  std::tuple{"m4a", "M4A (AAC)", "m4a", false}, std::tuple{"alac", "M4A (Apple Lossless)", "m4a", true},
                                                  std::tuple{"aiff", "AIFF (uncompressed)", "aiff", true}}) {
        out.push_back({id, name, ext, lossless, false, {}, {}, 0});
    }
    return out;
}

SoundBuffer readSoundFile(const std::string& path, int maxChannels)
{
    if (soundFormatForPath(path) != "wav") throw std::runtime_error("this build reads WAV files only (no FFmpeg)");
    SoundBuffer b = readWav(path);
    return b.channels > maxChannels ? convertChannels(b, maxChannels) : b;
}

void writeSoundFile(const std::string& path, const SoundBuffer& sound, const SoundWriteOptions& options)
{
    const std::string id = options.format.empty() ? soundFormatForPath(path) : options.format;
    if (id != "wav") throw std::runtime_error("this build writes WAV files only (no FFmpeg)");
    writeWav(path, options.rate > 0 && options.rate != sound.rate ? resample(sound, options.rate) : sound, options.bits);
}

} // namespace canawesome::media
