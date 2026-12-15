// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Finds the beat of music (and the hits of any sound): onsets from spectral flux, the tempo from how the onset
// strength repeats, and beat times by dynamic programming that follows both (D. Ellis, "Beat Tracking by
// Dynamic Programming", 2007). Qt-free and unit-tested.
#pragma once

#include "canawesome/media/SoundBuffer.hpp"

#include <vector>

namespace canawesome::media {

struct BeatOptions {
    double minBpm = 60;
    double maxBpm = 200;
    // 0 to 1: how readily a change counts as an onset (hits). Higher finds more, quieter ones.
    double sensitivity = 0.5;
    // How hard beats keep to the tempo against following the onsets, as in Ellis's alpha.
    double tightness = 100;
};

struct BeatResult {
    double bpm = 0;                 // 0 when no steady beat was found
    std::vector<double> beats;      // seconds from the start of the sound
    std::vector<double> onsets;     // every hit, seconds
    std::vector<double> strengths;  // each onset's strength, 0 to 1
};

BeatResult detectBeats(const SoundBuffer& sound, const BeatOptions& options = {});

} // namespace canawesome::media
