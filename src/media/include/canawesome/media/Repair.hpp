// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace canawesome::media {

struct RepairedTrack {
    std::string kind;   // video, audio, other
    std::string title;
    std::string codec;
    std::uint64_t packets = 0;
    double seconds = 0; // end of the last packet kept
};

struct RepairReport {
    // False when the file was never closed (the app or the computer stopped mid-recording): it has no
    // duration in its header. Such a file plays, but seeks badly and shows no length.
    bool wasFinished = true;
    std::vector<RepairedTrack> tracks;
    std::uint64_t droppedPackets = 0; // cut short or damaged at the end of the file
};

// Copies every track of `input` into a new, properly closed file at `output` without re-encoding: the
// result has its duration and seek index. Reads up to the last whole packet, so it works on a recording
// whose writer was killed. The container follows `output`'s extension. Throws std::runtime_error when the
// input cannot be read at all.
RepairReport repairRecording(const std::string& input, const std::string& output);

// A video track of a file besides the one the editor shows (VideoDecoder::open picks that one): the webcam a
// recording saves next to the screen, in the same file.
struct ExtraVideo {
    int stream = -1;     // the file's track number
    std::string title;   // the camera's name, as the recorder wrote it
    double offset = 0;   // seconds its first frame comes after the main track's (negative: before)
    double seconds = 0;  // how long it is
};
[[nodiscard]] std::vector<ExtraVideo> extraVideoTracks(const std::string& input);

// The speakers (system audio) track a recording keeps next to its screen and microphones, marked by the
// recorder. None (stream -1) in a file that has no other picture or sound track.
struct SpeakersTrack {
    int stream = -1;     // the file's track number; -1: none
    double offset = 0;   // seconds its first sample comes after the file's start (negative: before)
    double seconds = 0;  // how long it is
};
[[nodiscard]] SpeakersTrack speakersTrack(const std::string& input);

// Copies track `stream` of `input`, alone, into a new file at `output` without re-encoding. The new file is
// marked with the name of the recording it came from (takeOf), so it can be found again with it.
void extractTrack(const std::string& input, int stream, const std::string& output);

// The file name (no folder) of the recording a file was copied out of by extractTrack (its speakers file, a
// webcam): "" for a file not marked so, or one FFmpeg cannot read.
[[nodiscard]] std::string takeOf(const std::string& input);

} // namespace canawesome::media
