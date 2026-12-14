// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/Controls.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace canawesome::core;
using namespace canawesome::core::controls;

namespace {

Profile keyboard()
{
    Profile p{"keyboard", "Keyboard", "keyboard", {}};
    p.bindings.push_back({"Space", "transport.toggle"});
    p.bindings.push_back({"S", "clip.split-here"});
    p.bindings.push_back({"Del", "selection.delete"});
    p.bindings.push_back({"Backspace", "selection.delete"});
    return p;
}

} // namespace

TEST_CASE("Controls: a profile survives JSON")
{
    Profile p = keyboard();
    p.bindings.push_back({"jog", "transport.jog", "turn", "edit", "shift", Json{{"frames", "$step"}}});
    const Profile back = profileFromJson(toJson(p));
    CHECK(back.id == "keyboard");
    REQUIRE(back.bindings.size() == p.bindings.size());
    CHECK(back.bindings == p.bindings);
    // Defaults are left out of the file.
    CHECK_FALSE(toJson(p.bindings[0]).contains("gesture"));
}

TEST_CASE("Controls: bad files are refused with a reason")
{
    CHECK_THROWS_AS(profileFromJson(Json{{"format", "other"}}), std::invalid_argument);
    CHECK_THROWS_AS(bindingFromJson(Json{{"control", "A"}, {"action", "Nope"}}), std::invalid_argument);
    CHECK_THROWS_AS(bindingFromJson(Json{{"control", "A"}, {"action", "a.b"}, {"gesture", "wiggle"}}), std::invalid_argument);
    CHECK_THROWS_AS(bindingFromJson(Json{{"control", ""}, {"action", "a.b"}}), std::invalid_argument);
    const Json wrongDevice = overridesToJson("shuttlepro-v2", {});
    CHECK_THROWS_AS(overridesFromJson(wrongDevice, "keyboard"), std::invalid_argument);
}

TEST_CASE("Controls: overrides replace an action's bindings and keep the rest")
{
    Overrides o;
    o["selection.delete"] = {Binding{"X", "selection.delete"}};
    o["transport.toggle"] = {}; // unbound
    const Overrides back = overridesFromJson(overridesToJson("keyboard", o), "keyboard");
    CHECK(back == o);
    const Profile p = applyOverrides(keyboard(), back);
    CHECK(controlsFor(p, "selection.delete") == std::vector<std::string>{"X"});
    CHECK(controlsFor(p, "transport.toggle").empty());
    CHECK(controlsFor(p, "clip.split-here") == std::vector<std::string>{"S"});
}

TEST_CASE("Controls: find prefers the layer, then the most specific context")
{
    Profile p{"x", "x", "x", {}};
    p.bindings.push_back({"b1", "a.everywhere"});
    p.bindings.push_back({"b1", "a.edit", "press", "edit"});
    p.bindings.push_back({"b1", "a.shifted", "press", "everywhere", "shift"});
    p.bindings.push_back({"b1", "a.released", "release"});

    CHECK(find(p, "b1", "press", {})->action == "a.everywhere");
    CHECK(find(p, "b1", "press", {"record"})->action == "a.everywhere");
    CHECK(find(p, "b1", "press", {"text", "edit"})->action == "a.edit");
    CHECK(find(p, "b1", "press", {"edit"}, "shift")->action == "a.shifted");
    CHECK(find(p, "b1", "press", {"edit"}, "alt")->action == "a.edit"); // no binding on that layer
    CHECK(find(p, "b1", "release", {})->action == "a.released");
    CHECK(find(p, "b2", "press", {}) == nullptr);
}

TEST_CASE("Controls: conflicts list one control doing two things")
{
    Profile p = keyboard();
    CHECK(conflicts(p).empty());
    p.bindings.push_back({"S", "add.step"});
    p.bindings.push_back({"S", "add.step", "press", "record"}); // another context: no conflict
    const auto c = conflicts(p);
    REQUIRE(c.size() == 1);
    CHECK(c[0].control == "S");
    CHECK(c[0].actions == std::vector<std::string>{"clip.split-here", "add.step"});
}

TEST_CASE("Controls: tokens are filled in at any depth")
{
    const Json params{{"clip", "$selection"}, {"at", "$playhead"}, {"list", Json::array({"$playhead", 3})}, {"name", "$"}};
    const auto lookup = [](std::string_view t) -> std::optional<Json> {
        if (t == "playhead") return Json(12.5);
        if (t == "selection") return Json("c4");
        return std::nullopt;
    };
    const Json out = resolveTokens(params, lookup);
    CHECK(out["clip"] == "c4");
    CHECK(out["at"] == 12.5);
    CHECK(out["list"][0] == 12.5);
    CHECK(out["name"] == "$"); // a lone $ is text
    CHECK_THROWS_AS(resolveTokens(Json{{"x", "$track"}}, lookup), std::invalid_argument);
}

TEST_CASE("Controls: the action registry runs through one handler")
{
    ActionRegistry r;
    r.add({"transport.toggle", "Play or pause", "Playback"});
    CHECK_THROWS_AS(r.add({"transport.toggle", "again", "Playback"}), std::invalid_argument);
    CHECK_THROWS_AS(r.add({"Bad Name", "x", "x"}), std::invalid_argument);
    CHECK_THROWS_AS(r.run("transport.toggle"), CommandError); // no handler yet
    std::string ran;
    r.setHandler([&](const std::string& name, const Json&) { ran = name; return Json(true); });
    CHECK(r.run("transport.toggle") == true);
    CHECK(ran == "transport.toggle");
    CHECK_THROWS_AS(r.run("transport.nope"), CommandError);
    CHECK(r.info("transport.toggle")->group == "Playback");
}
