// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/plugins/Plugin.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>

using namespace canawesome::plugins;
using Catch::Matchers::ContainsSubstring;

namespace {

const std::string kManifest = R"({"name": "Test", "version": "1.0", "params": {"n": {"default": 2}, "label": "hi"}})";

std::unique_ptr<Plugin> make(const std::string& script, const PluginLimits& limits = {})
{
    return Plugin::fromSource(kManifest, script, limits);
}

// Loads a built-in plugin to check what it draws. Its speed is not under test here (the time budget has its
// own tests), so it gets a budget that a debug build under the sanitizers also meets.
std::unique_ptr<Plugin> builtin(const std::filesystem::path& folder)
{
    PluginLimits limits;
    limits.callBudgetMs = 1000;
    return Plugin::loadFolder(folder, limits);
}

// Runs render() once and returns the error text, or "" if it succeeded.
std::string failure(Plugin& p)
{
    std::vector<Shape> shapes;
    const int id = p.addInstance();
    return p.render(id, 0, shapes) ? std::string() : p.lastError();
}

} // namespace

TEST_CASE("colours parse in the three hex forms")
{
    Color c;
    REQUIRE(parseColor("#fff", c));
    CHECK(c.r == 1.0f);
    REQUIRE(parseColor("#00ff0080", c));
    CHECK(c.g == 1.0f);
    CHECK(c.a > 0.49f);
    CHECK(c.a < 0.51f);
    CHECK_FALSE(parseColor("red", c));
    CHECK_FALSE(parseColor("#12345", c));
}

TEST_CASE("the built-in callout draws its box, arrow and text")
{
    auto p = builtin(std::filesystem::path(CANAWESOME_BUILTIN_PLUGINS) / "callout");
    CHECK(p->name() == "Callout");
    const int id = p->addInstance(R"({"text": "Save", "x": 500, "y": 200})");
    std::vector<Shape> shapes;
    REQUIRE(p->render(id, 1.0, shapes));
    REQUIRE(shapes.size() == 5);
    CHECK(shapes[1].kind == ShapeKind::Line);
    CHECK(shapes[2].kind == ShapeKind::Triangle);
    CHECK(shapes[4].kind == ShapeKind::Text);
    CHECK(shapes[4].text == "Save");
    CHECK(shapes[3].fill.a == 1.0f);
    // Before it starts, nothing.
    shapes.clear();
    REQUIRE(p->render(id, -1.0, shapes));
    CHECK(shapes.empty());
}

TEST_CASE("instance parameters override the manifest's defaults")
{
    auto p = make(R"(function render(t, p) { return [{ type: "rect", w: p.n, h: p.label.length }]; })");
    std::vector<Shape> shapes;
    REQUIRE(p->render(p->addInstance(), 0, shapes));
    REQUIRE(p->render(p->addInstance(R"({"n": 7})"), 0, shapes));
    REQUIRE(shapes.size() == 2);
    CHECK(shapes[0].w == 2);
    CHECK(shapes[0].h == 2);
    CHECK(shapes[1].w == 7);
}

TEST_CASE("a plugin cannot reach files, the network or other modules")
{
    // Nothing that reads or writes outside the sandbox exists in the plugin's world.
    auto p = make(R"(
        function render(t, p) {
            const found = [];
            for (const name of ["std", "os", "require", "process", "fetch", "XMLHttpRequest", "WebSocket",
                                "Deno", "Bun", "importScripts", "scriptArgs", "print", "setTimeout"]) {
                if (typeof globalThis[name] !== "undefined") found.push(name);
            }
            if (found.length) throw new Error("reachable: " + found.join(", "));
            return [];
        })");
    CHECK(failure(*p).empty());

    // import() has no module loader to answer it.
    auto imports = make(R"(
        let result = "pending";
        import("os").then(() => { result = "loaded"; }, (e) => { result = "refused"; });
        function render(t, p) { if (result === "loaded") throw new Error("os module loaded"); return []; })");
    CHECK(failure(*imports).empty());

    // A static import is a syntax error in a plain script, so such a plugin does not load at all.
    CHECK_THROWS(make(R"(import * as std from "std"; function render() { return []; })"));
}

TEST_CASE("a plugin that asks for permissions is refused")
{
    CHECK_THROWS_WITH(Plugin::fromSource(R"({"name": "Greedy", "permissions": ["files"]})", "function render() { return []; }"),
                      ContainsSubstring("files"));
}

TEST_CASE("a plugin names the API it was written for, and a newer one is refused")
{
    const std::string script = "function render() { return []; }";
    CHECK(Plugin::fromSource(R"({"name": "Old"})", script)->api() == 1);
    CHECK(Plugin::fromSource(R"({"name": "Now", "api": 1})", script)->api() == kPluginApi);
    CHECK_THROWS_WITH(Plugin::fromSource(R"({"name": "Future", "api": 99})", script),
                      ContainsSubstring("needs plugin API 99"));
    CHECK_THROWS_WITH(Plugin::fromSource(R"({"name": "Odd", "api": "one"})", script), ContainsSubstring("whole number"));
    CHECK_THROWS_WITH(Plugin::fromSource(R"({"name": "Half", "api": 1.5})", script), ContainsSubstring("whole number"));
}

TEST_CASE("an endless loop is stopped at the time budget")
{
    PluginLimits limits;
    limits.callBudgetMs = 20;
    auto p = make("function render() { for (;;) {} }", limits);
    const auto start = std::chrono::steady_clock::now();
    const std::string err = failure(*p);
    const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    CHECK_THAT(err, ContainsSubstring("time budget"));
    CHECK(ms < 1000);
    // The plugin still works afterwards for calls that behave.
    CHECK(p->stats().failures == 1);
}

TEST_CASE("a plugin cannot take more memory than its limit")
{
    PluginLimits limits;
    limits.memoryBytes = 8u << 20;
    auto p = make("function render() { const a = []; for (;;) a.push(new Array(100000).fill(1)); }", limits);
    CHECK_FALSE(failure(*p).empty());
}

TEST_CASE("bad return values fail the call, not the app")
{
    CHECK_THAT(failure(*make("function render() { return 5; }")), ContainsSubstring("array"));
    CHECK_THAT(failure(*make(R"(function render() { return [{ type: "star" }]; })")), ContainsSubstring("star"));
    CHECK_THAT(failure(*make(R"(function render() { return [{ type: "rect", fill: "blue" }]; })")), ContainsSubstring("colour"));
    CHECK_THAT(failure(*make("function render() { throw new Error('boom'); }")), ContainsSubstring("boom"));
    CHECK_THROWS(make("var x = 1;")); // no render()
}

TEST_CASE("overlay clips fade out over their last moments")
{
    std::vector<Shape> shapes(3);
    shapes[0].opacity = 0.5f;
    fadeOverlayOut(shapes, 1, 1.0, 3.0); // a second left: untouched
    CHECK(shapes[1].opacity == 1.0f);
    fadeOverlayOut(shapes, 1, kOverlayFadeOutSeconds / 2, 3.0);
    CHECK(shapes[0].opacity == 0.5f); // drawn by another clip
    CHECK(shapes[1].opacity == Catch::Approx(0.5f));
    CHECK(shapes[2].opacity == Catch::Approx(0.5f));
    fadeOverlayOut(shapes, 1, 0.01, 0.4); // too short a clip to fade
    CHECK(shapes[2].opacity == Catch::Approx(0.5f));
}

TEST_CASE("the built-in step number, highlight and arrow draw their shapes")
{
    const auto folder = std::filesystem::path(CANAWESOME_BUILTIN_PLUGINS);
    std::vector<Shape> shapes;

    auto step = builtin(folder / "step");
    REQUIRE(step->render(step->addInstance(R"({"number": "3"})"), 1.0, shapes));
    REQUIRE(shapes.size() == 3);
    CHECK(shapes[2].kind == ShapeKind::Text);
    CHECK(shapes[2].text == "3");
    shapes.clear();
    REQUIRE(step->render(step->addInstance(), -0.5, shapes));
    CHECK(shapes.empty());

    // The highlight leaves its rectangle clear: four dimming bands around it and an outline.
    auto highlight = builtin(folder / "highlight");
    REQUIRE(highlight->render(highlight->addInstance(R"({"x": 100, "y": 100, "w": 200, "h": 100})"), 1.0, shapes));
    REQUIRE(shapes.size() == 5);
    CHECK(shapes[0].h == 100.0f);
    CHECK(shapes[4].stroke.a == 1.0f);
    CHECK(shapes[4].w == 200.0f);
    shapes.clear();

    // The arrow grows to its tip.
    auto arrow = builtin(folder / "arrow");
    const int a = arrow->addInstance(R"({"x": 100, "y": 100, "targetX": 500, "targetY": 100})");
    REQUIRE(arrow->render(a, 1.0, shapes));
    REQUIRE(shapes.size() == 2);
    CHECK(shapes[0].kind == ShapeKind::Line);
    CHECK(shapes[1].kind == ShapeKind::Triangle);
    CHECK(shapes[1].x == 500.0f);
    shapes.clear();
    REQUIRE(arrow->render(a, 0.1, shapes));
    CHECK(shapes.back().x < 500.0f);
}

TEST_CASE("the built-in title card and lower third draw their text once they are in")
{
    const auto folder = std::filesystem::path(CANAWESOME_BUILTIN_PLUGINS);
    std::vector<Shape> shapes;

    // A title: a panel, the heading, and the line under it when there is one.
    auto title = builtin(folder / "title");
    REQUIRE(title->render(title->addInstance(R"({"text": "Chapter 2", "subtitle": "Exports"})"), 1.0, shapes));
    REQUIRE(shapes.size() == 3);
    CHECK(shapes[0].kind == ShapeKind::Rect);
    CHECK(shapes[1].text == "Chapter 2");
    CHECK(shapes[1].bold);
    CHECK(shapes[2].text == "Exports");
    CHECK(shapes[2].size < shapes[1].size);
    shapes.clear();
    REQUIRE(title->render(title->addInstance(R"({"text": "Intro", "subtitle": ""})"), 1.0, shapes));
    CHECK(shapes.size() == 2);
    shapes.clear();
    REQUIRE(title->render(title->addInstance(), 0.0, shapes));
    CHECK(shapes.empty());

    // A lower third: the stripe first, then the bar, then left-aligned text inside the bar.
    auto lower = builtin(folder / "lower-third");
    const int l = lower->addInstance(R"({"text": "Sam Lee", "subtitle": "Support lead", "x": 100, "y": 800})");
    REQUIRE(lower->render(l, 0.05, shapes));
    REQUIRE(shapes.size() == 1);
    CHECK(shapes[0].x == 100.0f);
    shapes.clear();
    REQUIRE(lower->render(l, 2.0, shapes));
    REQUIRE(shapes.size() == 4);
    CHECK(shapes[2].text == "Sam Lee");
    CHECK(shapes[2].align == -1);
    CHECK(shapes[2].x > shapes[1].x);
    CHECK(shapes[3].text == "Support lead");
}

TEST_CASE("the built-in keys callout draws a cap per key on one panel")
{
    const auto folder = std::filesystem::path(CANAWESOME_BUILTIN_PLUGINS);
    std::vector<Shape> shapes;
    auto keys = builtin(folder / "keys");
    const int k = keys->addInstance(R"({"keys": "Ctrl + Shift + S"})");
    REQUIRE(keys->render(k, 0.0, shapes));
    CHECK(shapes.empty());
    const bool drawn = keys->render(k, 0.5, shapes);
    INFO("plugin error: " << keys->lastError());
    REQUIRE(drawn);
    // The panel, then a cap and its name per key, with a "+" before each but the first.
    REQUIRE(shapes.size() == 9);
    CHECK(shapes[2].text == "Ctrl");
    CHECK(shapes[3].text == "+");
    CHECK(shapes[5].text == "Shift");
    CHECK(shapes[8].text == "S");
    CHECK(shapes[0].x < shapes[1].x);                   // the panel takes in the first cap
    CHECK(shapes[0].x + shapes[0].w > shapes[7].x + shapes[7].w); // and the last
    CHECK(shapes[8].x > shapes[2].x);
}
