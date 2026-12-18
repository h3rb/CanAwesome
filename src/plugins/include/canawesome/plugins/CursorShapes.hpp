// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/core/Cursor.hpp"
#include "canawesome/plugins/Shape.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace canawesome::plugins {

// The cursor spotlight: a clear circle this many canvas units across the middle of its soft edge, and the
// edge's width, in steps of rings; each step's dim together make about 60% black outside.
constexpr float kSpotlightRadius = 170;
constexpr float kSpotlightSoftness = 60;
constexpr int kSpotlightSteps = 16;
constexpr float kSpotlightStepAlpha = 0.0556f;

// Where a recording's mouse actions land on the canvas: on the picture of the screen clip they were recorded
// with, wherever that is placed, moved, scaled, turned or cropped.
struct CursorPlacement {
    // A point of the recording (canvas units, 1920 x 1080 over the captured area) to canvas units; false where
    // the picture does not show that point (cropped away), so nothing is drawn there.
    std::function<bool(double x, double y, float& cx, float& cy)> map;
    float unit = 1;     // canvas units per unit of the cursor's own drawing: the picture's size against the canvas
    float turn = 0;     // degrees the picture is turned, clockwise: the cursor and its marks turn with it
    float opacity = 1;  // the picture's own (keyframes, fades, transitions)
};

// The placement for a recording drawn upright in a layer at x, y, w, h (canvas units), centred in it at its
// own shape (`aspect`, width / height; 0: filling it).
inline CursorPlacement placementInRect(float layerX, float layerY, float layerW, float layerH, double aspect)
{
    CursorPlacement out;
    out.unit = static_cast<float>(std::max(layerW / core::kCanvasWidth, layerH / core::kCanvasHeight));
    if (aspect > 0 && layerW > 0 && layerH > 0) {
        const double own = static_cast<double>(layerW) / layerH;
        if (aspect > own) {
            const auto h = static_cast<float>(layerW / aspect);
            layerY += (layerH - h) / 2;
            layerH = h;
        } else if (aspect < own) {
            const auto w = static_cast<float>(layerH * aspect);
            layerX += (layerW - w) / 2;
            layerW = w;
        }
    }
    out.map = [=](double x, double y, float& cx, float& cy) {
        cx = static_cast<float>(layerX + x / core::kCanvasWidth * layerW);
        cy = static_cast<float>(layerY + y / core::kCanvasHeight * layerH);
        return true;
    };
    return out;
}

namespace detail {

// Drawing in the cursor's own units about an anchor on the canvas: `k` canvas units each, turned `turn` degrees.
struct Pen {
    float ox = 0, oy = 0, k = 1, turn = 0, opacity = 1;
    float cs = 1, sn = 0;
    Pen(float x, float y, float scale, float degrees, float alpha) : ox(x), oy(y), k(scale), turn(degrees), opacity(alpha)
    {
        const double r = degrees * 3.14159265358979323846 / 180.0;
        cs = static_cast<float>(std::cos(r));
        sn = static_cast<float>(std::sin(r));
    }
    [[nodiscard]] float px(float lx, float ly) const { return ox + (lx * cs - ly * sn) * k; }
    [[nodiscard]] float py(float lx, float ly) const { return oy + (lx * sn + ly * cs) * k; }
    // A rectangle given by its top-left and size in the pen's units, turned `degrees` more about its centre.
    [[nodiscard]] Shape rect(float lx, float ly, float lw, float lh, float radius = 0, float degrees = 0) const
    {
        Shape s;
        s.kind = ShapeKind::Rect;
        const float cx = px(lx + lw / 2, ly + lh / 2), cy = py(lx + lw / 2, ly + lh / 2);
        s.w = lw * k;
        s.h = lh * k;
        s.x = cx - s.w / 2;
        s.y = cy - s.h / 2;
        s.radius = radius * k;
        s.rotation = turn + degrees;
        s.opacity = opacity;
        return s;
    }
    [[nodiscard]] Shape disc(float lx, float ly, float r) const
    {
        Shape s;
        s.kind = ShapeKind::Ellipse;
        s.x = px(lx, ly) - r * k;
        s.y = py(lx, ly) - r * k;
        s.w = s.h = 2 * r * k;
        s.opacity = opacity;
        return s;
    }
    [[nodiscard]] Shape line(float x1, float y1, float x2, float y2, float width) const
    {
        Shape s;
        s.kind = ShapeKind::Line;
        s.x = px(x1, y1);
        s.y = py(x1, y1);
        s.x2 = px(x2, y2);
        s.y2 = py(x2, y2);
        s.strokeWidth = width * k;
        s.opacity = opacity;
        return s;
    }
    [[nodiscard]] Shape triangle(float x1, float y1, float x2, float y2, float x3, float y3) const
    {
        Shape s;
        s.kind = ShapeKind::Triangle;
        s.x = px(x1, y1);
        s.y = py(x1, y1);
        s.x2 = px(x2, y2);
        s.y2 = py(x2, y2);
        s.x3 = px(x3, y3);
        s.y3 = py(x3, y3);
        s.opacity = opacity;
        return s;
    }
};

inline Color rgb(const std::array<float, 3>& c, float a = 1)
{
    return {c[0], c[1], c[2], a};
}

// The outline round a pointer of colour `c`: dark round a light one, light round a dark one.
inline Color outlineFor(const Color& c)
{
    const float luma = 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
    return luma > 0.35f ? Color{0.08f, 0.08f, 0.1f, 1} : Color{0.95f, 0.95f, 0.95f, 1};
}

// A mark where a button was pressed, `progress` 0 at the press to 1 when gone. `right`: the right button (for
// the mouse shape, which lights the button pressed).
inline void appendClickMark(std::vector<Shape>& out, const Pen& at, const std::string& shape, const std::array<float, 3>& colour,
                            float progress, bool right)
{
    const float p = std::clamp(progress, 0.0f, 1.0f);
    const float fade = 1 - p * p;
    if (shape == "ripple") {
        // Two rings, the second a beat behind the first.
        for (int i = 0; i < 2; ++i) {
            const float q = std::clamp((p - 0.22f * static_cast<float>(i)) / (1 - 0.22f * static_cast<float>(i)), 0.0f, 1.0f);
            if (q <= 0) continue;
            Shape s = at.disc(0, 0, 8 + 34 * q);
            s.fill = rgb(colour, i == 0 ? 0.18f : 0.0f);
            s.stroke = rgb(colour);
            s.strokeWidth = (3.5f - 1.2f * static_cast<float>(i)) * at.k;
            s.opacity *= 1 - q * q;
            out.push_back(s);
        }
    } else if (shape == "burst") {
        // Eight rays flying out, round a dot.
        for (int i = 0; i < 8; ++i) {
            const float a = static_cast<float>(i) * 3.14159265f / 4;
            const float c = std::cos(a), sn = std::sin(a);
            const float from = 9 + 14 * p, to = 15 + 26 * p;
            Shape s = at.line(c * from, sn * from, c * to, sn * to, 3.5f);
            s.stroke = rgb(colour);
            s.opacity *= fade;
            out.push_back(s);
        }
        Shape dot = at.disc(0, 0, 5 * (1 - p) + 1);
        dot.fill = rgb(colour);
        dot.opacity *= fade;
        out.push_back(dot);
    } else if (shape == "square") {
        const float half = 10 + 26 * p;
        Shape s = at.rect(-half, -half, 2 * half, 2 * half, 3, 45 * p);
        s.fill = rgb(colour, 0.2f);
        s.stroke = rgb(colour);
        s.strokeWidth = 3.5f * at.k;
        s.opacity *= fade;
        out.push_back(s);
    } else if (shape == "dot") {
        Shape s = at.disc(0, 0, 16 - 6 * p);
        s.fill = rgb(colour, 0.85f);
        s.stroke = outlineFor(rgb(colour));
        s.strokeWidth = 1.5f * at.k;
        s.opacity *= fade;
        out.push_back(s);
    } else if (shape == "mouse") {
        // A small mouse beside the pointer with the pressed button lit; it pops in and fades out at the end.
        const float pop = 1 + 0.18f * std::max(0.0f, 1 - p * 5);
        Pen m(at.px(20, 16), at.py(20, 16), at.k * pop, at.turn, at.opacity * (p < 0.6f ? 1 : 1 - (p - 0.6f) / 0.4f));
        const Color body{0.1f, 0.1f, 0.12f, 0.88f};
        const Color edge{0.96f, 0.96f, 0.96f, 1};
        Shape shell = m.rect(0, 0, 24, 34, 11);
        shell.fill = body;
        shell.stroke = edge;
        shell.strokeWidth = 1.8f * m.k;
        out.push_back(shell);
        Shape lit = m.rect(right ? 12.8f : 1.6f, 1.6f, 9.6f, 11.8f, 3.5f);
        lit.fill = rgb(colour);
        out.push_back(lit);
        Shape split = m.line(12, 1, 12, 13.5f, 1.4f);
        split.stroke = edge;
        out.push_back(split);
        Shape waist = m.line(1, 13.5f, 23, 13.5f, 1.4f);
        waist.stroke = edge;
        out.push_back(waist);
    } else {
        // ring: grows and fades.
        Shape s = at.disc(0, 0, 10 + 30 * p);
        s.fill = rgb(colour, 0.25f);
        s.stroke = rgb(colour);
        s.strokeWidth = 4 * at.k;
        s.opacity *= fade;
        out.push_back(s);
    }
}

// The pointer, its hot spot on the pen's anchor.
inline void appendPointer(std::vector<Shape>& out, const Pen& at, const std::string& shape, const std::array<float, 3>& colour)
{
    const Color fill = rgb(colour);
    const Color dark = outlineFor(fill);
    if (shape == "dot") {
        Shape s = at.disc(0, 0, 9);
        s.fill = fill;
        s.stroke = dark;
        s.strokeWidth = 2.5f * at.k;
        out.push_back(s);
        return;
    }
    if (shape == "ring") {
        Shape back = at.disc(0, 0, 13);
        back.stroke = dark;
        back.strokeWidth = 6.5f * at.k;
        out.push_back(back);
        Shape ring = at.disc(0, 0, 13);
        ring.stroke = fill;
        ring.strokeWidth = 3.5f * at.k;
        out.push_back(ring);
        Shape dot = at.disc(0, 0, 2);
        dot.fill = fill;
        dot.stroke = dark;
        dot.strokeWidth = 1 * at.k;
        out.push_back(dot);
        return;
    }
    if (shape == "crosshair") {
        static constexpr std::array<std::array<float, 4>, 4> arms{{{0, -18, 0, -5}, {0, 5, 0, 18}, {-18, 0, -5, 0}, {5, 0, 18, 0}}};
        for (int pass = 0; pass < 2; ++pass) {
            const bool outline = pass == 0;
            for (const auto& arm : arms) {
                Shape s = at.line(arm[0], arm[1], arm[2], arm[3], outline ? 5.5f : 2.5f);
                s.stroke = outline ? dark : fill;
                out.push_back(s);
            }
        }
        Shape dot = at.disc(0, 0, 2.2f);
        dot.fill = fill;
        dot.stroke = dark;
        dot.strokeWidth = 1.2f * at.k;
        out.push_back(dot);
        return;
    }
    if (shape == "hand") {
        // A pointing hand, the tip of its finger on the point: the finger, three folded fingers, the palm and
        // the thumb, drawn twice (a thick outline, then filled).
        struct Part {
            float x, y, w, h, r, turn;
        };
        static constexpr Part parts[] = {
            {-3.4f, 0, 6.8f, 17, 3.4f, 0},       // pointing finger
            {2.6f, 9.2f, 5.6f, 9, 2.8f, 0},      // folded fingers
            {7.4f, 10.4f, 5.4f, 8.6f, 2.7f, 0},
            {11.8f, 11.8f, 5, 8, 2.5f, 0},
            {-3.4f, 13, 20.2f, 13, 5, 0},        // palm
            {-9.4f, 12.6f, 5.4f, 10.4f, 2.7f, -38}, // thumb
        };
        for (int pass = 0; pass < 2; ++pass) {
            const bool outline = pass == 0;
            for (const Part& part : parts) {
                Shape s = at.rect(part.x, part.y, part.w, part.h, part.r, part.turn);
                s.fill = outline ? dark : fill;
                if (outline) {
                    s.stroke = dark;
                    s.strokeWidth = 3 * at.k;
                }
                out.push_back(s);
            }
        }
        // The creases between the folded fingers.
        for (const float x : {7.7f, 12.1f}) {
            Shape crease = at.line(x, 13, x, 17.5f, 1.1f);
            crease.stroke = dark;
            out.push_back(crease);
        }
        return;
    }
    // arrow: 26 units tall with its tip on the point, a head and a tail, drawn twice, first in a thick dark
    // stroke for the outline, then filled over it.
    constexpr float kTailAngle = 67.6f; // degrees, from the notch down and to the right
    const float tailCx = 8.6f, tailCy = 19.6f, tailLen = 9.5f, tailW = 3.6f;
    for (int pass = 0; pass < 2; ++pass) {
        const bool outline = pass == 0;
        Shape head = at.triangle(0, 0, 0, 21, 15, 15.5f);
        head.fill = outline ? dark : fill;
        if (outline) {
            head.stroke = dark;
            head.strokeWidth = 3 * at.k;
        }
        Shape tail = at.rect(tailCx - tailLen / 2, tailCy - tailW / 2, tailLen, tailW, 0, kTailAngle);
        tail.fill = head.fill;
        if (outline) {
            tail.stroke = dark;
            tail.strokeWidth = 3 * at.k;
        }
        out.push_back(head);
        out.push_back(tail);
    }
}

} // namespace detail

// The recorded mouse actions as shapes: an optional spotlight (everything dimmed but a circle round the
// pointer), an optional highlight disc, the marks of clicks (`rings`) and right clicks (`rightRings`), then the
// pointer in its shape and colour. Positions are canvas units of the recording, placed on the canvas by
// `place`, so the cursor stays on its picture however that is moved, scaled, turned or cropped.
inline void appendCursorShapes(std::vector<Shape>& out, const core::CursorState& cursor, const std::vector<core::ClickRing>& rings,
                               const std::vector<core::ClickRing>& rightRings, const core::CursorStyle& style, const CursorPlacement& place)
{
    const float k = place.unit * static_cast<float>(style.scale);
    float ox = 0, oy = 0;
    const bool shown = cursor.visible && place.map && place.map(cursor.x, cursor.y, ox, oy);
    const std::size_t first = out.size();

    if (style.spotlight && shown) {
        // Rings whose inside edges step outward and whose outside edges reach past any canvas: together a dim
        // everywhere but round the pointer, with a soft edge (each ring adds a little more of the dim).
        const float unit = place.unit;
        const float reach = 4 * static_cast<float>(core::kCanvasWidth + core::kCanvasHeight) * std::max(unit, 1.0f);
        for (int i = 0; i < kSpotlightSteps; ++i) {
            const float inner = (kSpotlightRadius + kSpotlightSoftness * (static_cast<float>(i) / (kSpotlightSteps - 1) - 0.5f)) * unit;
            Shape s;
            s.kind = ShapeKind::Ellipse;
            const float mid = inner + reach / 2;
            s.x = ox - mid;
            s.y = oy - mid;
            s.w = s.h = 2 * mid;
            s.stroke = {0, 0, 0, kSpotlightStepAlpha};
            s.strokeWidth = reach;
            out.push_back(s);
        }
    }
    const detail::Pen pen(ox, oy, k, place.turn, 1);
    if (style.highlight && shown) {
        // Centred a little below and right of the tip, so the arrow sits in the middle of it.
        Shape s = pen.disc(6, 9, 34);
        s.fill = detail::rgb(style.clickRgb, 0.38f);
        s.stroke = detail::rgb(style.clickRgb, 0.6f);
        s.strokeWidth = 2 * k;
        out.push_back(s);
    }
    const auto marks = [&](const std::vector<core::ClickRing>& list, const std::string& shape, const std::array<float, 3>& colour, bool right) {
        for (const core::ClickRing& r : list) {
            float cx = 0, cy = 0;
            if (!place.map || !place.map(r.x, r.y, cx, cy)) continue;
            detail::appendClickMark(out, detail::Pen(cx, cy, k, place.turn, 1), shape, colour, static_cast<float>(r.progress), right);
        }
    };
    if (style.rings && style.clickImage.empty()) marks(rings, style.clickShape, style.clickRgb, false);
    if (style.rightClicks) marks(rightRings, style.rightShape, style.rightRgb, true);
    if (shown && style.cursorImage.empty()) detail::appendPointer(out, pen, style.cursorShape, style.cursorRgb);
    if (place.opacity < 1)
        for (std::size_t i = first; i < out.size(); ++i) out[i].opacity *= std::max(0.0f, place.opacity);
}

// As above, for a recording drawn upright in a layer at layerX/Y/W/H (canvas units) at its own shape (`aspect`).
inline void appendCursorShapes(std::vector<Shape>& out, const core::CursorState& cursor, const std::vector<core::ClickRing>& rings,
                               const core::CursorStyle& style, float layerX = 0, float layerY = 0, float layerW = 1920, float layerH = 1080,
                               double aspect = 16.0 / 9.0)
{
    appendCursorShapes(out, cursor, rings, {}, style, placementInRect(layerX, layerY, layerW, layerH, aspect));
}

// A picture drawn for the cursor (CursorStyle::cursorImage, clickImage): in canvas pixels, `h` tall (its
// width from the picture's shape), top-left at x, y, or centred there, turned `rotation` degrees about that
// point; `seconds` into an animated picture.
struct CursorSprite {
    std::string path;
    float x = 0, y = 0, h = 0;
    bool centred = false;
    float opacity = 1;
    double seconds = 0;
    float rotation = 0;
};

// The pictures in place of the pointer and click marks, placed as appendCursorShapes places those. `seconds`:
// how long the clip has played (an animated cursor runs on it).
inline void appendCursorSprites(std::vector<CursorSprite>& out, const core::CursorState& cursor, const std::vector<core::ClickRing>& rings,
                                const core::CursorStyle& style, double seconds, const CursorPlacement& place)
{
    if (style.cursorImage.empty() && style.clickImage.empty()) return;
    if (!place.map) return;
    const float k = place.unit * static_cast<float>(style.scale);
    const float alpha = std::max(0.0f, place.opacity);
    if (style.rings && !style.clickImage.empty()) {
        for (const core::ClickRing& r : rings) {
            float cx = 0, cy = 0;
            if (!place.map(r.x, r.y, cx, cy)) continue;
            const auto p = static_cast<float>(r.progress);
            out.push_back({style.clickImage, cx, cy, (36 + 28 * p) * k, true, (1 - p * p) * alpha, r.progress * 0.6, place.turn});
        }
    }
    float ox = 0, oy = 0;
    if (cursor.visible && !style.cursorImage.empty() && place.map(cursor.x, cursor.y, ox, oy))
        out.push_back({style.cursorImage, ox, oy, 32 * k, false, alpha, seconds, place.turn});
}

inline void appendCursorSprites(std::vector<CursorSprite>& out, const core::CursorState& cursor, const std::vector<core::ClickRing>& rings,
                                const core::CursorStyle& style, double seconds, float layerX = 0, float layerY = 0, float layerW = 1920,
                                float layerH = 1080, double aspect = 16.0 / 9.0)
{
    appendCursorSprites(out, cursor, rings, style, seconds, placementInRect(layerX, layerY, layerW, layerH, aspect));
}

} // namespace canawesome::plugins
