// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/render/MouseActions.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace canawesome;
using Catch::Approx;

namespace {

render::MouseHost screenAt(std::int64_t startNs, std::int64_t durationNs)
{
    render::MouseHost h;
    h.id = "c1";
    h.startNs = startNs;
    h.durationNs = durationNs;
    return h;
}

bool at(const plugins::CursorPlacement& p, double x, double y, float& cx, float& cy)
{
    return p.map && p.map(x, y, cx, cy);
}

} // namespace

TEST_CASE("mouse actions follow their screen clip's place, scale, turn and crop", "[render][mouse]")
{
    float cx = 0, cy = 0;
    // Full screen, untouched: the recording's canvas is the canvas.
    render::MouseHost h = screenAt(0, 10'000'000'000);
    plugins::CursorPlacement p = render::placeMouse({&h}, 1'000'000'000, 16.0 / 9.0);
    REQUIRE(at(p, 480, 270, cx, cy));
    CHECK(cx == Approx(480));
    CHECK(cy == Approx(270));
    CHECK(p.unit == Approx(1));
    CHECK(p.turn == Approx(0));

    // Scaled to half and moved right by 200 with keyframes, turned a quarter: the cursor goes with the picture.
    std::vector<core::Keyframe> keys(1);
    keys[0].motion.scale = 0.5;
    keys[0].motion.x = 200;
    keys[0].motion.rotation = 90;
    h.keyframes = &keys;
    p = render::placeMouse({&h}, 1'000'000'000, 16.0 / 9.0);
    REQUIRE(at(p, 960, 540, cx, cy)); // the middle stays the middle, moved
    CHECK(cx == Approx(1160));
    CHECK(cy == Approx(540));
    REQUIRE(at(p, 1920, 540, cx, cy)); // the right edge, a quarter turn clockwise, is below the middle
    CHECK(cx == Approx(1160).margin(1e-3));
    CHECK(cy == Approx(540 + 480));
    CHECK(p.unit == Approx(0.5));
    CHECK(p.turn == Approx(90));

    // Cropped: the left half is cut away, so a cursor there is not drawn; the right half stays where it was.
    h.keyframes = nullptr;
    h.crop.left = 0.5;
    p = render::placeMouse({&h}, 1'000'000'000, 16.0 / 9.0);
    CHECK_FALSE(at(p, 400, 540, cx, cy));
    REQUIRE(at(p, 1500, 300, cx, cy));
    CHECK(cx == Approx(1500));
    CHECK(cy == Approx(300));
    // Turned over: what was on the right is on the left.
    h.crop = {};
    h.crop.flipH = true;
    p = render::placeMouse({&h}, 1'000'000'000, 16.0 / 9.0);
    REQUIRE(at(p, 1500, 300, cx, cy));
    CHECK(cx == Approx(420));

    // A picture-in-picture slot: placed where that slot's tile is, a third the size.
    h.crop = {};
    h.slot = 1;
    p = render::placeMouse({&h}, 1'000'000'000, 16.0 / 9.0);
    REQUIRE(at(p, 0, 0, cx, cy));
    CHECK(cx == Approx(1920 - 640 - 48));
    CHECK(cy == Approx(48));
    CHECK(p.unit == Approx(1.0 / 3));

    // A 4:3 window recording: pillarboxed in its place, so its left edge is 240 in.
    h.slot = 0;
    p = render::placeMouse({&h}, 1'000'000'000, 4.0 / 3.0);
    REQUIRE(at(p, 0, 0, cx, cy));
    CHECK(cx == Approx(240));
}

TEST_CASE("unlinked mouse actions moved off their screen clip are drawn where it is nearest", "[render][mouse]")
{
    float cx = 0, cy = 0;
    render::MouseHost first = screenAt(0, 2'000'000'000);
    first.id = "a";
    first.slot = 1;
    render::MouseHost second = screenAt(5'000'000'000, 2'000'000'000);
    second.id = "b";
    // At 6 s the second screen clip is on screen: drawn on it (full canvas).
    plugins::CursorPlacement p = render::placeMouse({&first, &second}, 6'000'000'000, 16.0 / 9.0);
    REQUIRE(at(p, 960, 540, cx, cy));
    CHECK(cx == Approx(960));
    // At 10 s neither is: drawn on the first, its best match (a picture-in-picture tile).
    p = render::placeMouse({&first, &second}, 10'000'000'000, 16.0 / 9.0);
    REQUIRE(at(p, 0, 0, cx, cy));
    CHECK(cx == Approx(1920 - 640 - 48));
    // With no screen clip at all: over the whole canvas.
    p = render::placeMouse({}, 0, 16.0 / 9.0);
    REQUIRE(at(p, 100, 200, cx, cy));
    CHECK(cx == Approx(100));
}
