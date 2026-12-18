// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/core/Crop.hpp"
#include "canawesome/core/Keyframes.hpp"
#include "canawesome/core/Transitions.hpp"
#include "canawesome/render/Compositor.hpp"

#include <QPointF>
#include <QSizeF>

#include <algorithm>
#include <cmath>
#include <array>
#include <cstddef>
#include <optional>
#include <string>

namespace canawesome::render {

// Where a track's frame sits on the canvas, until clips carry their own transforms: track 0 fills the
// frame, the others are picture-in-picture tiles a third of the width in the corners (solid and upright;
// keyframes move them). The preview and the export both use this, so an export looks like the preview.
inline Layer placeTrack(std::size_t index, QSizeF canvas, QPointF origin = {})
{
    Layer l;
    if (index == 0) {
        l.rect = QRectF(origin, canvas);
        return l;
    }
    const double w = canvas.width() / 3.0;
    const double h = canvas.height() / 3.0;
    const double m = canvas.width() / 40.0;
    static constexpr std::array<std::array<double, 2>, 3> corners = {{{1, 0}, {1, 1}, {0, 1}}};
    const auto& c = corners[(index - 1) % 3];
    l.rect = QRectF(origin.x() + (c[0] > 0 ? canvas.width() - w - m : m), origin.y() + (c[1] > 0 ? canvas.height() - h - m : m),
                    w, h);
    return l; // solid and upright: a logo or a webcam on a track above shows as it is

}

// `r` narrowed to `aspect` (width / height), centred in it: a picture that is not the shape of its place is
// letterboxed or pillarboxed rather than stretched.
inline QRectF fitAspect(const QRectF& r, double aspect)
{
    if (aspect <= 0 || r.width() <= 0 || r.height() <= 0) return r;
    const double own = r.width() / r.height();
    if (std::abs(own - aspect) < 1e-3 * aspect) return r;
    if (aspect > own) {
        const double h = r.width() / aspect;
        return QRectF(r.x(), r.y() + (r.height() - h) / 2, r.width(), h);
    }
    const double w = r.height() * aspect;
    return QRectF(r.x() + (r.width() - w) / 2, r.y(), w, r.height());
}

// The layer's stretch (from its motion) about its centre: after fitting, so the picture's own shape is
// what gets stretched.
inline void applyStretch(Layer& l)
{
    if (l.stretch[0] == 1 && l.stretch[1] == 1) return;
    const QPointF c = l.rect.center();
    const double w = l.rect.width() * l.stretch[0], h = l.rect.height() * l.stretch[1];
    l.rect = QRectF(c.x() - w / 2, c.y() - h / 2, w, h);
    l.stretch = {1, 1};
}

// A layer fitted to its frame's shape (fitAspect): a window recording, a phone video or a photo keeps its
// proportions inside its place. Before applyCrop and applyShape, which work on what is shown.
inline void fitToFrame(Layer& l)
{
    if (l.frame != nullptr && l.frame->width > 0 && l.frame->height > 0)
        l.rect = fitAspect(l.rect, static_cast<double>(l.frame->width) / l.frame->height);
    applyStretch(l);
}

// A layer cut down to its clip's crop: the part kept stays where it was in the whole picture, and only
// that part of the frame is sampled. After motion and transitions, which move and scale the whole picture
// about its centre; the crop goes along with it.
inline void applyCrop(Layer& l, const core::Crop& c)
{
    if (!c.none()) {
        const auto k = c.kept();
        l.rect = QRectF(l.rect.x() + k[0] * l.rect.width(), l.rect.y() + k[1] * l.rect.height(), k[2] * l.rect.width(), k[3] * l.rect.height());
        l.source = QRectF(k[0], k[1], k[2], k[3]);
    }
    // A flip reads what is kept from the other side: the shader samples source.xy + uv * source.wh, so a
    // negative width or height turns it over. applyShape keeps working on it as it is.
    if (c.flipH) l.source = QRectF(l.source.x() + l.source.width(), l.source.y(), -l.source.width(), l.source.height());
    if (c.flipV) l.source = QRectF(l.source.x(), l.source.y() + l.source.height(), l.source.width(), -l.source.height());
}

// A layer drawn in its clip's shape (core::shapeOf): rounded corners, or the middle square as a circle.
// After applyCrop, so a circle is cut from what the crop left.
inline void applyShape(Layer& l, const std::string& shape)
{
    const double w = l.rect.width(), h = l.rect.height();
    if (w <= 0 || h <= 0) return;
    if (shape == "rounded") {
        l.radius = static_cast<float>(std::min(w, h) * 0.08);
    } else if (shape == "circle") {
        const double side = std::min(w, h);
        const double fx = (w - side) / 2 / w, fy = (h - side) / 2 / h;
        l.source = QRectF(l.source.x() + fx * l.source.width(), l.source.y() + fy * l.source.height(),
                          l.source.width() * side / w, l.source.height() * side / h);
        l.rect = QRectF(l.rect.x() + (w - side) / 2, l.rect.y() + (h - side) / 2, side, side);
        l.radius = static_cast<float>(side / 2);
    }
}

// Where a recording's picture is inside a placed layer (moved by its motion): fitted to `aspect`, then
// stretched. For drawing its cursor on it (pass aspect 0 to appendCursorShapes with this).
inline QRectF pictureRect(Layer placed, double aspect)
{
    placed.rect = fitAspect(placed.rect, aspect);
    applyStretch(placed);
    return placed.rect;
}

// A layer's border (core::borderOf), sized from what is shown. After applyShape, so it follows the circle.
inline void applyBorder(Layer& l, const core::Border& b)
{
    if (b.none()) return;
    const double px = b.width * std::min(l.rect.width(), l.rect.height());
    if (px <= 0) return;
    l.border = {b.rgb[0], b.rgb[1], b.rgb[2], static_cast<float>(px)};
}

// A layer's colour key (core::keyOf).
inline void applyKey(Layer& l, const core::ChromaKey& k)
{
    if (k.none()) return;
    const auto c = k.chroma();
    l.chromaKey = {c[0], c[1], static_cast<float>(k.tolerance), static_cast<float>(k.softness)};
}

// A layer's colour adjustment (core::adjustOf).
inline void applyAdjust(Layer& l, const core::ColorAdjust& c)
{
    if (c.none()) return;
    l.adjust = {static_cast<float>(c.brightness * core::kBrightnessShift), static_cast<float>(c.contrast),
                static_cast<float>(c.saturation), 1.0f};
}

// A layer moved by its clip's keyframes at one moment. `unit` is output pixels per canvas pixel.
inline void applyMotion(Layer& l, const core::Motion& m, double unit)
{
    const QPointF centre = l.rect.center() + QPointF(m.x * unit, m.y * unit);
    const QSizeF size = l.rect.size() * m.scale;
    l.rect = QRectF(centre.x() - size.width() / 2, centre.y() - size.height() / 2, size.width(), size.height());
    l.opacity = static_cast<float>(l.opacity * std::clamp(m.opacity, 0.0, 1.0));
    l.rotationDeg = static_cast<float>(l.rotationDeg + m.rotation);
    l.stretch = {m.sx, m.sy};
    for (std::size_t i = 0; i < 8; ++i) l.warp[i] = static_cast<float>(m.corners[i]);
}

// A layer as a transition shows it at one moment: moved by whole canvases, scaled about its centre, faded.
inline void applyTransition(Layer& l, const core::TransitionLook& look, QSizeF canvas)
{
    const QPointF centre = l.rect.center() + QPointF(look.dx * canvas.width(), look.dy * canvas.height());
    const QSizeF size = l.rect.size() * look.scale;
    l.rect = QRectF(centre.x() - size.width() / 2, centre.y() - size.height() / 2, size.width(), size.height());
    l.opacity = static_cast<float>(l.opacity * look.opacity);
    l.rotationDeg += static_cast<float>(look.rotation);
    l.stretch[0] *= look.sx;
    l.stretch[1] *= look.sy;
    for (std::size_t i = 0; i < 8; ++i) l.warp[i] += static_cast<float>(look.warp[i]);
    if (look.wipe > 0) l.wipe = {static_cast<float>(look.wipe), static_cast<float>(look.wipeAt), 0.04f, 0};
}

// Where a point of a layer lands on the output: the layer's unit square (its own 0..1 across and down) onto
// its four corners, pulled by its warp and turned about its centre, in perspective (Heckbert's square-to-quad,
// as the compositor draws it).
struct LayerMap {
    double a = 1, b = 0, c = 0, d = 0, e = 1, f = 0, g = 0, h = 0;
    explicit LayerMap(const Layer& layer)
    {
        const double w = layer.rect.width(), ht = layer.rect.height();
        const QPointF mid = layer.rect.center();
        const double turn = layer.rotationDeg * 3.14159265358979323846 / 180.0;
        const double cs = std::cos(turn), sn = std::sin(turn);
        static constexpr double unit[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        double x[4], y[4];
        for (int i = 0; i < 4; ++i) {
            const double lx = (unit[i][0] - 0.5 + layer.warp[static_cast<std::size_t>(2 * i)]) * w;
            const double ly = (unit[i][1] - 0.5 + layer.warp[static_cast<std::size_t>(2 * i + 1)]) * ht;
            x[i] = mid.x() + lx * cs - ly * sn;
            y[i] = mid.y() + lx * sn + ly * cs;
        }
        const double dx1 = x[1] - x[2], dx2 = x[3] - x[2], dx3 = x[0] - x[1] + x[2] - x[3];
        const double dy1 = y[1] - y[2], dy2 = y[3] - y[2], dy3 = y[0] - y[1] + y[2] - y[3];
        const double den = dx1 * dy2 - dx2 * dy1;
        if (std::abs(den) > 1e-12 && (std::abs(dx3) > 1e-9 || std::abs(dy3) > 1e-9)) {
            g = (dx3 * dy2 - dx2 * dy3) / den;
            h = (dx1 * dy3 - dx3 * dy1) / den;
        }
        a = x[1] - x[0] + g * x[1];
        b = x[3] - x[0] + h * x[3];
        c = x[0];
        d = y[1] - y[0] + g * y[1];
        e = y[3] - y[0] + h * y[3];
        f = y[0];
    }
    [[nodiscard]] QPointF operator()(double u, double v) const
    {
        const double wv = g * u + h * v + 1;
        const double k = std::abs(wv) < 1e-12 ? 1.0 : 1.0 / wv;
        return {(a * u + b * v + c) * k, (d * u + e * v + f) * k};
    }
};

// The layer a picture is drawn as at one moment, without its frame: placed in its slot, moved by its motion
// (`motion`: its keyframes at that moment, if any), shown as its transition has it, fitted to the picture's shape
// (`aspect`: width / height), then cropped and shaped. As the preview and the export place video clips, so what
// is drawn over a picture (its recording's cursor) lands where the picture is, however it is moved or turned.
inline Layer placedPicture(std::size_t slot, const core::Motion* motion, const std::optional<core::TransitionLook>& look, double aspect,
                           const core::Crop& crop, const std::string& shape, QSizeF canvas, QPointF origin = {})
{
    Layer l = placeTrack(slot, canvas, origin);
    if (motion != nullptr) applyMotion(l, *motion, canvas.width() / core::kCanvasWidth);
    if (look) applyTransition(l, *look, canvas);
    l.rect = fitAspect(l.rect, aspect);
    applyStretch(l);
    applyCrop(l, crop);
    applyShape(l, shape);
    return l;
}

// A point of the picture (its own 0..1 across and down) on a placed layer, or nothing where the layer does not
// show it (cropped away, or cut off by a circle's corners).
inline std::optional<QPointF> pictureToLayer(const Layer& l, const LayerMap& map, double fx, double fy)
{
    if (l.source.width() == 0 || l.source.height() == 0) return std::nullopt;
    const double u = (fx - l.source.x()) / l.source.width();
    const double v = (fy - l.source.y()) / l.source.height();
    constexpr double kEdge = 1e-6;
    if (u < -kEdge || u > 1 + kEdge || v < -kEdge || v > 1 + kEdge) return std::nullopt;
    if (l.radius > 0 && l.rect.width() > 0 && l.rect.height() > 0) {
        // Rounded corners: outside the corner's arc is not shown.
        const double px = u * l.rect.width(), py = v * l.rect.height(), r = l.radius;
        const double cx = std::clamp(px, r, l.rect.width() - r), cy = std::clamp(py, r, l.rect.height() - r);
        if ((px - cx) * (px - cx) + (py - cy) * (py - cy) > r * r * (1 + 1e-6)) return std::nullopt;
    }
    return map(u, v);
}

} // namespace canawesome::render
