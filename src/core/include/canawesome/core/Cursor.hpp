// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/core/Formats.hpp"

#include "canawesome/core/AutoZoom.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace canawesome::core {

// The recorded cursor. Recordings leave the cursor out of the video (capture::CaptureOptions::drawCursor)
// and save its path in `<video>.input.jsonl` instead, so the editor draws it: smoothed, scaled, with a mark
// at each click and right click, or not at all. It is drawn from a mouse clip (Timeline.hpp, kMousePlugin) over
// the screen clip it was recorded with. The preview and the export both draw through cursorAt(), so they agree.

struct CursorSample {
    Micros t = 0;  // in the recording
    double x = 0;  // canvas units (1920 x 1080 over the captured area)
    double y = 0;
};

struct CursorPath {
    std::vector<CursorSample> samples; // every event's position, in time order
    std::vector<Click> clicks;         // left-button presses
    std::vector<Click> rightClicks;    // right-button presses
    double aspect = 16.0 / 9.0;        // the captured area's width / height: the recording's shape
    [[nodiscard]] bool empty() const { return samples.empty(); }
};

// How a mouse clip draws its recording's cursor: its params "cursor" (shown, default true), "cursorScale"
// (default 1), "cursorSmooth" (seconds averaged, default 0), "clickRings" (a mark at each click, default true),
// "cursorHighlight" (a soft disc behind the pointer, default false), "clickSound" (a tick in the sound at each
// click, default false), "cursorSpotlight" (the picture dimmed but round the pointer, default false),
// "rightClicks" (a mark at each right click, default true), the shapes "cursorShape", "clickShape" and
// "rightClickShape", and the colours "cursorColor", "clickColor" and "rightClickColor" (#rrggbb).
//
// Cursor shapes: arrow (the pointer), dot, ring, crosshair, hand (pointing). Click and right-click marks: ring (grows and fades),
// ripple (two rings), burst (rays), square, dot, mouse (a mouse with the button pressed lit up).
inline constexpr std::array<const char*, 5> kCursorShapes{"arrow", "dot", "ring", "crosshair", "hand"};
inline constexpr std::array<const char*, 6> kClickShapes{"ring", "ripple", "burst", "square", "dot", "mouse"};
// Every param a mouse clip's cursor is drawn by: what moves from a screen clip to its mouse clip.
inline constexpr std::array<const char*, 16> kCursorParams{
    "cursor", "cursorScale", "cursorSmooth", "clickRings", "cursorHighlight", "clickSound", "cursorSpotlight", "cursorColor",
    "clickColor", "cursorImage", "clickImage", "cursorShape", "clickShape", "rightClicks", "rightClickColor", "rightClickShape"};
[[nodiscard]] inline bool knownShape(const std::string& shape, bool click)
{
    if (click) return std::find(kClickShapes.begin(), kClickShapes.end(), shape) != kClickShapes.end();
    return std::find(kCursorShapes.begin(), kCursorShapes.end(), shape) != kCursorShapes.end();
}

struct CursorStyle {
    bool show = true;
    double scale = 1;
    double smooth = 0;
    bool rings = true;
    bool highlight = false;
    bool clickSound = false;
    bool spotlight = false;
    // The arrow's colour, and the click rings' and highlight's (red, green, blue, 0 to 1).
    std::array<float, 3> cursorRgb{1.0f, 1.0f, 1.0f};
    std::array<float, 3> clickRgb{1.0f, 0.78f, 0.2f};
    // Right clicks: shown, and their mark's colour (a blue apart from the clicks' yellow).
    bool rightClicks = true;
    std::array<float, 3> rightRgb{0.33f, 0.67f, 1.0f};
    // Shapes (kCursorShapes, kClickShapes): the pointer, the mark at each click, the mark at each right click.
    std::string cursorShape = "arrow";
    std::string clickShape = "ring";
    std::string rightShape = "mouse";
    // A picture (PNG, or an animated GIF) drawn in place of the arrow, its top-left on the pointer, or in place
    // of each click ring, centred on the click. Empty: the arrow, the rings.
    std::string cursorImage;
    std::string clickImage;
    // "#rrggbb" to 0..1 channels; anything else leaves `out` as it is.
    static bool parseHex(const std::string& hex, std::array<float, 3>& out)
    {
        if (hex.size() != 7 || hex[0] != '#') return false;
        std::array<float, 3> v{};
        for (int i = 0; i < 3; ++i) {
            int n = 0;
            for (int j = 1 + 2 * i; j < 3 + 2 * i; ++j) {
                const char ch = static_cast<char>(std::tolower(static_cast<unsigned char>(hex[static_cast<std::size_t>(j)])));
                const int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1;
                if (d < 0) return false;
                n = n * 16 + d;
            }
            v[static_cast<std::size_t>(i)] = static_cast<float>(n) / 255.0f;
        }
        out = v;
        return true;
    }
    static CursorStyle fromParams(const Json& p)
    {
        CursorStyle s;
        if (!p.is_object()) return s;
        if (p.contains("cursorColor") && p["cursorColor"].is_string()) parseHex(p["cursorColor"].get<std::string>(), s.cursorRgb);
        if (p.contains("clickColor") && p["clickColor"].is_string()) parseHex(p["clickColor"].get<std::string>(), s.clickRgb);
        if (p.contains("rightClickColor") && p["rightClickColor"].is_string()) parseHex(p["rightClickColor"].get<std::string>(), s.rightRgb);
        s.rightClicks = p.value("rightClicks", true);
        if (const std::string v = p.value("cursorShape", std::string()); knownShape(v, false)) s.cursorShape = v;
        if (const std::string v = p.value("clickShape", std::string()); knownShape(v, true)) s.clickShape = v;
        if (const std::string v = p.value("rightClickShape", std::string()); knownShape(v, true)) s.rightShape = v;
        s.cursorImage = p.value("cursorImage", std::string());
        s.clickImage = p.value("clickImage", std::string());
        s.show = p.value("cursor", true);
        s.scale = std::clamp(p.value("cursorScale", 1.0), 0.25, 8.0);
        s.smooth = std::clamp(p.value("cursorSmooth", 0.0), 0.0, 1.0);
        s.rings = p.value("clickRings", true);
        s.highlight = p.value("cursorHighlight", false);
        s.clickSound = p.value("clickSound", false);
        s.spotlight = p.value("cursorSpotlight", false);
        return s;
    }
};

// When a clip showing [in, in + duration × speed) of a recording, from `start` on the timeline, hears its
// clicks: the timeline time of each, in order.
inline std::vector<Micros> clickTimes(const CursorPath& path, Micros start, Micros in, Micros duration, double speed = 1.0)
{
    std::vector<Micros> out;
    if (speed <= 0) return out;
    const auto end = in + static_cast<Micros>(std::llround(static_cast<double>(duration) * speed));
    for (const Click& c : path.clicks) {
        if (c.t < in || c.t >= end) continue;
        out.push_back(start + static_cast<Micros>(std::llround(static_cast<double>(c.t - in) / speed)));
    }
    return out;
}

// The cursor positions and clicks of an input log. Throws std::invalid_argument for a file that is not one.
inline CursorPath parseCursorPath(const std::string& text)
{
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line)) throw std::invalid_argument("empty input log");
    const Json header = Json::parse(line, nullptr, false);
    if (header.is_discarded() || !canawesome::core::isInputLogFormat(header.value("format", std::string()))) {
        throw std::invalid_argument("not an canawesome-input/0 log");
    }
    const double ox = header.value("originX", 0.0);
    const double oy = header.value("originY", 0.0);
    const double w = header.value("width", 0.0);
    const double h = header.value("height", 0.0);
    if (w <= 0 || h <= 0) throw std::invalid_argument("the input log has no captured area");
    CursorPath out;
    out.aspect = w / h;
    while (std::getline(in, line)) {
        const Json e = Json::parse(line, nullptr, false);
        if (e.is_discarded() || !e.is_object() || !e.contains("x") || !e.contains("y")) continue;
        CursorSample s;
        s.t = e.value("t", Micros{0});
        // Off the captured area the cursor is drawn on its edge, as for clicks.
        s.x = std::clamp((e.value("x", 0.0) - ox) / w * kCanvasWidth, 0.0, kCanvasWidth);
        s.y = std::clamp((e.value("y", 0.0) - oy) / h * kCanvasHeight, 0.0, kCanvasHeight);
        out.samples.push_back(s);
        if (e.value("e", std::string()) == "down" && e.value("b", 1) == 1) out.clicks.push_back({s.t, s.x, s.y});
        if (e.value("e", std::string()) == "down" && e.value("b", 1) == 2) out.rightClicks.push_back({s.t, s.x, s.y});
    }
    std::stable_sort(out.samples.begin(), out.samples.end(), [](const CursorSample& a, const CursorSample& b) { return a.t < b.t; });
    return out;
}

struct CursorState {
    bool visible = false; // false before the first event of the recording
    double x = 0;
    double y = 0;
};

// Where the cursor is at `t` (recording time): the last recorded position, or with `smoothSeconds` > 0 the
// average over that long around `t`, which irons out jitter and turns jumps into glides.
inline CursorState cursorAt(const CursorPath& path, Micros t, double smoothSeconds = 0)
{
    const auto at = [&path](Micros when) -> const CursorSample* {
        const auto it = std::upper_bound(path.samples.begin(), path.samples.end(), when,
                                         [](Micros v, const CursorSample& s) { return v < s.t; });
        return it == path.samples.begin() ? nullptr : &*(it - 1);
    };
    CursorState st;
    const CursorSample* now = at(t);
    if (now == nullptr) return st;
    st.visible = true;
    if (smoothSeconds <= 0) {
        st.x = now->x;
        st.y = now->y;
        return st;
    }
    constexpr int kTaps = 15;
    const double span = smoothSeconds * 1e6;
    double sx = 0, sy = 0;
    int n = 0;
    for (int i = 0; i < kTaps; ++i) {
        const auto when = static_cast<Micros>(std::llround(static_cast<double>(t) - span / 2 + span * i / (kTaps - 1)));
        const CursorSample* s = at(when);
        if (s == nullptr) s = &path.samples.front(); // before the first event: where it first was
        sx += s->x;
        sy += s->y;
        ++n;
    }
    st.x = sx / n;
    st.y = sy / n;
    return st;
}

// A ring that grows and fades from each click for this long.
inline constexpr Micros kClickRing = 500'000;

struct ClickRing {
    double x = 0;
    double y = 0;
    double progress = 0; // 0 at the click, 1 when it has faded
};

inline std::vector<ClickRing> clickRingsAt(const CursorPath& path, Micros t, bool right = false)
{
    std::vector<ClickRing> out;
    for (const Click& c : right ? path.rightClicks : path.clicks) {
        if (t < c.t || t >= c.t + kClickRing) continue;
        out.push_back({c.x, c.y, static_cast<double>(t - c.t) / static_cast<double>(kClickRing)});
    }
    return out;
}

} // namespace canawesome::core
