// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Builds without FFmpeg (CANAWESOME_WITH_FFMPEG=OFF) cannot decode video.
#include "canawesome/media/VideoDecoder.hpp"

#include <stdexcept>

namespace canawesome::media {

std::unique_ptr<VideoDecoder> VideoDecoder::open(const std::string& path, const DecoderOptions&)
{
    throw std::runtime_error("cannot open " + path + ": this build has no FFmpeg (CANAWESOME_WITH_FFMPEG=OFF)");
}

} // namespace canawesome::media

#include "canawesome/media/AudioReader.hpp"

namespace canawesome::media {

std::unique_ptr<AudioReader> AudioReader::open(const std::string& path, int, int, bool)
{
    throw std::runtime_error("cannot open " + path + ": this build has no FFmpeg (CANAWESOME_WITH_FFMPEG=OFF)");
}

} // namespace canawesome::media
