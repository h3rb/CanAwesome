// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The audio editor's effects and generators: what each is called, its parameters, and the code that runs it on
// a stretch of sound. A registry, so more can be added at run time (plugins) next to the built-in ones.
// Qt-free and unit-tested.
#pragma once

#include "canawesome/media/SoundBuffer.hpp"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace canawesome::media {

struct FxParam {
    std::string id;
    std::string name;
    std::string unit;    // "dB", "Hz", "ms", "%", "s", "" ...
    double min = 0;
    double max = 1;
    double value = 0;    // the default
    double step = 0;     // 0: continuous
    std::vector<std::string> choices; // not empty: a choice, value is the index
    bool log = false;    // a slider for it moves on a log scale (frequencies)
};

struct FxInfo {
    std::string id;
    std::string name;
    std::string group;   // Volume, Time and pitch, Delay and space, Modulation, EQ and filters, Character, Stereo, Repair, Generate
    std::string tip;
    std::vector<FxParam> params;
    bool generator = false; // makes sound: inserted at the cursor, or in place of the selection
    bool changesLength = false;
    std::string source = "built-in"; // or the plugin's name
};

using FxParams = std::map<std::string, double>;
// Takes the selected frames (for a generator: an empty buffer in the document's format, or the selection it
// replaces) and returns what goes in their place.
using FxFunc = std::function<SoundBuffer(const SoundBuffer& in, const FxParams& params)>;

class SoundFx {
public:
    // Every effect and generator, built-ins first, in menu order.
    static const std::vector<FxInfo>& list();
    static const FxInfo* find(const std::string& id);
    // Adds or replaces an effect. Returns false if `info.id` is empty.
    static bool add(FxInfo info, FxFunc fn);
    static bool remove(const std::string& id);
    // Runs effect `id` on `in`. Parameters left out take their defaults. Throws std::invalid_argument for an
    // unknown id.
    static SoundBuffer run(const std::string& id, const SoundBuffer& in, const FxParams& params = {});
};

} // namespace canawesome::media
