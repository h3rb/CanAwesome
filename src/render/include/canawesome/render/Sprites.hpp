// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/media/VideoDecoder.hpp"
#include "canawesome/plugins/CursorShapes.hpp"
#include "canawesome/render/Compositor.hpp"

#include <cmath>
#include <QPointF>

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace canawesome::render {

// Pictures drawn as layers over the video (a cursor or click picture, plugins::CursorSprite): each file
// decoded once, every frame of an animated GIF kept (up to kMaxFrames), and looped. A file that cannot be
// opened draws nothing. One per renderer thread.
class SpriteFrames {
public:
    static constexpr std::size_t kMaxFrames = 600;

    std::shared_ptr<const media::DecodedFrame> frameAt(const std::string& path, double seconds)
    {
        auto it = files_.find(path);
        if (it == files_.end()) it = files_.emplace(path, load(path)).first;
        const auto& frames = it->second;
        if (frames.empty()) return nullptr;
        if (frames.size() == 1) return frames.front();
        const std::int64_t loop = frames.back()->ptsNs + std::max<std::int64_t>(frames.back()->durationNs, 1) - frames.front()->ptsNs;
        std::int64_t t = static_cast<std::int64_t>(seconds * 1e9) % std::max<std::int64_t>(loop, 1);
        if (t < 0) t += loop;
        t += frames.front()->ptsNs;
        for (std::size_t i = frames.size(); i-- > 0;)
            if (frames[i]->ptsNs <= t) return frames[i];
        return frames.front();
    }

private:
    static std::vector<std::shared_ptr<const media::DecodedFrame>> load(const std::string& path)
    {
        std::vector<std::shared_ptr<const media::DecodedFrame>> out;
        try {
            media::DecoderOptions o;
            o.hardware = "none";
            auto decoder = media::VideoDecoder::open(path, o);
            std::int64_t first = -1;
            while (out.size() < kMaxFrames) {
                auto f = decoder->next();
                if (f == nullptr || f->holder == nullptr) break;
                if (first < 0) first = f->ptsNs;
                else if (f->ptsNs <= out.back()->ptsNs) break; // looped round
                out.push_back(std::move(f));
                // A still holds for a day; an animation shows every frame once (GIFs loop when decoded).
                if (out.back()->durationNs >= 3'600'000'000'000LL || out.back()->ptsNs - first > 60'000'000'000LL) break;
            }
        } catch (const std::exception&) {
            out.clear();
        }
        return out;
    }
    std::map<std::string, std::vector<std::shared_ptr<const media::DecodedFrame>>> files_;
};

// The sprites as layers: canvas pixels to output pixels by `origin + p * unit`.
inline void addSpriteLayers(std::vector<Layer>& layers, const std::vector<plugins::CursorSprite>& sprites, SpriteFrames& frames,
                            QPointF origin, double unit, int track)
{
    for (const auto& s : sprites) {
        auto f = frames.frameAt(s.path, s.seconds);
        if (f == nullptr || f->height <= 0) continue;
        const double h = s.h * unit, w = h * f->width / f->height;
        // Its centre: on the point, or half its size down and right of it, turned with it about the point.
        const double turn = s.rotation * 3.14159265358979323846 / 180.0;
        const double dx = s.centred ? 0 : w / 2, dy = s.centred ? 0 : h / 2;
        const double cx = origin.x() + s.x * unit + dx * std::cos(turn) - dy * std::sin(turn);
        const double cy = origin.y() + s.y * unit + dx * std::sin(turn) + dy * std::cos(turn);
        Layer l;
        l.frame = std::move(f);
        l.rect = QRectF(cx - w / 2, cy - h / 2, w, h);
        l.rotationDeg = s.rotation;
        l.opacity = s.opacity;
        l.track = track;
        layers.push_back(std::move(l));
    }
}

} // namespace canawesome::render
