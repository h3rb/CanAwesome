// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Builds without FFmpeg, or platforms without an encode path yet (Linux VA-API arrives with spike 3).
#include "canawesome/media/GifWriter.hpp"
#include "canawesome/media/Recording.hpp"
#include "canawesome/media/Repair.hpp"
#include "canawesome/media/VideoEncoder.hpp"

#include <stdexcept>

namespace canawesome::media {

std::unique_ptr<VideoEncoder> createHardwareEncoder() { return nullptr; }
std::unique_ptr<Recording> createRecording(const std::string&, const RecordingOptions&) { return nullptr; }

std::unique_ptr<AnimationWriter> openFfmpegAnimation(const std::string&, AnimationWriter::Format, int, int, int, const AnimationOptions&)
{
    return nullptr; // GIF needs no FFmpeg; animated PNG and WebP do
}

RepairReport repairRecording(const std::string&, const std::string&)
{
    throw std::runtime_error("this build has no FFmpeg, so it cannot read recordings");
}

std::vector<ExtraVideo> extraVideoTracks(const std::string&)
{
    return {};
}

SpeakersTrack speakersTrack(const std::string&)
{
    return {};
}

void extractTrack(const std::string&, int, const std::string&)
{
    throw std::runtime_error("this build has no FFmpeg, so it cannot read recordings");
}

std::string takeOf(const std::string&)
{
    return {};
}

} // namespace canawesome::media
