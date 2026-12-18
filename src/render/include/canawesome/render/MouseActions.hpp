// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/core/Crop.hpp"
#include "canawesome/core/Keyframes.hpp"
#include "canawesome/core/Transitions.hpp"
#include "canawesome/plugins/CursorShapes.hpp"
#include "canawesome/render/Layout.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace canawesome::render {

// A screen clip a mouse clip can be drawn over (core::mouseHosts), as the preview or the export knows it.
// Times in nanoseconds on the timeline; keyframes timed in its file.
struct MouseHost {
    std::string id;
    std::size_t slot = 0; // where its picture is placed (placeTrack)
    std::int64_t startNs = 0;
    std::int64_t inNs = 0;
    std::int64_t durationNs = 0;
    double speed = 1.0;
    std::string transitionIn;
    std::int64_t transitionInNs = 0;
    std::int64_t extendNs = 0;
    std::string transitionOut;
    std::string exitType;
    std::int64_t exitNs = 0;
    const std::vector<core::Keyframe>* keyframes = nullptr;
    core::Crop crop{};
    std::string shape = "rect";
    [[nodiscard]] bool covers(std::int64_t t) const { return t >= startNs && t < startNs + durationNs + extendNs; }
};

// Where a mouse clip's cursor and marks go at timeline time `t`: on the first of `hosts` (its screen clips, best
// first, as core::mouseHosts lists them) on screen then, as that picture is placed, moved, scaled, turned,
// faded and cropped; when none is on screen, on the first as it is placed at its nearest moment; with no
// screen clip at all, over the whole canvas. `aspect` is the recording's shape (width / height). Canvas units.
// A placement with no map draws nothing: its picture is between transitions, out of sight.
inline plugins::CursorPlacement placeMouse(const std::vector<const MouseHost*>& hosts, std::int64_t t, double aspect)
{
    const MouseHost* host = nullptr;
    for (const MouseHost* h : hosts)
        if (h != nullptr && h->covers(t)) {
            host = h;
            break;
        }
    const bool onScreen = host != nullptr;
    if (!onScreen)
        for (const MouseHost* h : hosts)
            if (h != nullptr) {
                host = h;
                break;
            }
    if (host == nullptr) return plugins::placementInRect(0, 0, static_cast<float>(core::kCanvasWidth), static_cast<float>(core::kCanvasHeight), aspect);
    const std::int64_t at = onScreen ? t : std::clamp(t, host->startNs, host->startNs + std::max<std::int64_t>(host->durationNs - 1, 0));
    const std::int64_t into = std::clamp(at - host->startNs, std::int64_t{0}, std::max<std::int64_t>(host->durationNs + host->extendNs - 1, 0));
    const std::int64_t source = host->inNs + static_cast<std::int64_t>(static_cast<double>(into) * host->speed);
    std::optional<core::Motion> motion;
    if (host->keyframes != nullptr && !host->keyframes->empty()) motion = core::motionAt(*host->keyframes, source / 1000);
    std::optional<core::TransitionLook> look = core::clipLookAt(host->startNs, host->durationNs, host->transitionIn, host->transitionInNs,
                                                                host->extendNs, host->transitionOut, at, host->exitType, host->exitNs);
    if (!look) {
        if (onScreen) return {}; // its picture is not drawn at this moment
        look = core::TransitionLook{};
    }
    const QSizeF canvas(core::kCanvasWidth, core::kCanvasHeight);
    // The picture as a whole, for the size of what is drawn over it; then cropped and shaped, for where.
    const Layer whole = placedPicture(host->slot, motion ? &*motion : nullptr, look, aspect, core::Crop{}, "rect", canvas);
    const Layer shown = placedPicture(host->slot, motion ? &*motion : nullptr, look, aspect, host->crop, host->shape, canvas);
    plugins::CursorPlacement out;
    out.unit = static_cast<float>(std::max(whole.rect.width() / core::kCanvasWidth, whole.rect.height() / core::kCanvasHeight));
    out.turn = shown.rotationDeg;
    out.opacity = shown.opacity;
    const LayerMap map(shown);
    out.map = [shown, map](double x, double y, float& cx, float& cy) {
        const auto q = pictureToLayer(shown, map, x / core::kCanvasWidth, y / core::kCanvasHeight);
        if (!q) return false;
        cx = static_cast<float>(q->x());
        cy = static_cast<float>(q->y());
        return true;
    };
    return out;
}

// The recording time a mouse clip shows at timeline time t (its in, speed and freeze, as a media clip's).
inline std::int64_t mouseSourceNs(std::int64_t startNs, std::int64_t inNs, double speed, std::int64_t t)
{
    return inNs + static_cast<std::int64_t>(static_cast<double>(t - startNs) * speed);
}

} // namespace canawesome::render
