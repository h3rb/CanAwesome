// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The Modifiers palette's model: the composite divider, staged media kinds, the transitions catalog,
// the decolor and transition filters, and the model and template annotations.
#include "canawesome/core/Filters.hpp"
#include "canawesome/core/Timeline.hpp"
#include "canawesome/core/TransitionCatalog.hpp"
#include "canawesome/core/Transitions.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

using namespace canawesome::core;

namespace {

bool refused(CommandBus& bus, const std::string& name, const Json& params)
{
    try {
        bus.execute(name, params);
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

} // namespace

TEST_CASE("the composite divider keeps only filter tracks after it", "[core][modifiers]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    bus.execute("track.add", {{"kind", "video"}});
    const Json divider = bus.execute("track.add", {{"kind", "composite"}});
    CHECK(divider["index"] == 1);
    CHECK(p.tracks[1].name == "Composite");
    CHECK(p.compositeIndex() == 1);
    CHECK(refused(bus, "track.add", {{"kind", "composite"}}));

    // New picture tracks go under the divider; a filter track may go over it.
    const Json overlay = bus.execute("track.add", {{"kind", "overlay"}});
    CHECK(overlay["index"] == 1);
    CHECK(p.compositeIndex() == 2);
    CHECK(refused(bus, "track.add", {{"kind", "video"}, {"at", 3}}));
    bus.execute("track.add", {{"kind", "filter"}, {"at", 3}});
    CHECK(p.tracks[3].kind == "filter");
    CHECK(refused(bus, "track.move", {{"track", p.tracks[0].id}, {"to", 3}}));

    // A finished-frame fade on that filter track.
    const Json fade = bus.execute("filter.add", {{"start", 0.0}, {"preset", "Fade out to black"}, {"track", p.tracks[3].id}});
    CHECK(fade.contains("id"));

    // Saved and opened again as it was.
    const Json saved = p.toJson();
    CHECK(Project::fromJson(saved).toJson() == saved);
}

TEST_CASE("captions, fonts and models are staged as media without a duration", "[core][modifiers]")
{
    CHECK(mediaKindForPath("C:/x/talk.SRT") == "captions");
    CHECK(mediaKindForPath("font.otf") == "font");
    CHECK(mediaKindForPath("teapot.obj") == "model");
    CHECK(mediaKindForPath("part.stl") == "model");
    CHECK(mediaKindForPath("take.mp4").empty());

    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const Json font = bus.execute("media.add", {{"path", "C:/fonts/Bangers.ttf"}, {"kind", "font"}});
    CHECK(p.findMedia(font["id"].get<std::string>())->kind == "font");
    CHECK(refused(bus, "media.add", {{"path", "take.mp4"}}));
    const Json saved = p.toJson();
    CHECK(Project::fromJson(saved).toJson() == saved);
}

TEST_CASE("every catalog transition is a known type with a known effect and a sane look", "[core][modifiers]")
{
    const auto& types = transitionTypes();
    std::set<std::string> names;
    std::size_t entrances = 0;
    REQUIRE(transitionCatalog().size() >= 80);
    for (const auto& e : transitionCatalog()) {
        INFO(e.dump());
        const std::string type = e["type"].get<std::string>();
        CHECK(std::find(types.begin(), types.end(), type) != types.end());
        CHECK(names.insert(e["name"].get<std::string>()).second);
        CHECK(e["duration"].get<double>() >= 0.1);
        CHECK(e["duration"].get<double>() <= 5.0);
        if (e.contains("effect")) {
            const Json f = transitionEffectFilter(e, 1.0);
            REQUIRE(f.is_object());
            CHECK(f["code"].get<std::string>().find("mainImage") != std::string::npos);
        }
        if (e["group"] == "Entrances & exits") ++entrances;
        for (const double t : {0.0, 0.25, 0.5, 0.75, 1.0})
            for (const bool out : {false, true}) {
                const TransitionLook l = transitionLook(type, t, out);
                CHECK(std::isfinite(l.opacity));
                CHECK(std::isfinite(l.dx));
                CHECK(std::isfinite(l.dy));
                CHECK(std::isfinite(l.scale));
            }
    }
    CHECK(entrances == 8);
    // A user's own effect gets the shared helpers in front of its code.
    const Json own = transitionEffectFilter(Json{{"code", "void mainImage(out vec4 o, in vec2 f) { o = pic(f / iResolution.xy); }"}}, 0.5);
    CHECK(own["code"].get<std::string>().find("float tp()") != std::string::npos);
    CHECK(own["duration"] == 0.5);
    CHECK(transitionEffectFilter(Json{{"type", "dissolve"}}, 1.0).is_null());
}

TEST_CASE("decolor and transition filters, and model and template annotations, are added", "[core][modifiers]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    CHECK(findFilterPreset("Decolor: VHS") != nullptr);
    bus.execute("filter.add", {{"start", 0.0}, {"preset", "Decolor: VHS"}});
    const Json effect = transitionEffectFilter(transitionCatalog()[0].contains("effect") ? transitionCatalog()[0] : Json{{"effect", "glitch"}}, 0.6);
    bus.execute("filter.add", {{"start", 1.0}, {"duration", 0.6}, {"scope", "frame"}, {"filters", Json::array({effect})}});

    const Json model = bus.execute("annotation.add", {{"kind", "model"}, {"start", 0.0}, {"params", {{"model", "C:/m/teapot.obj"}, {"spin", 90}}}});
    CHECK(model.contains("id"));
    const Json place = Json{{"x", 0}, {"y", 0}, {"w", 960}, {"h", 1080}};
    const Json params = Json{{"layout", "split"}, {"slots", Json::array({place})}};
    const Json tmpl = bus.execute("annotation.add", {{"kind", "template"}, {"start", 0.0}, {"duration", 5.0}, {"params", params}});
    CHECK(tmpl.contains("id"));
    const Json saved = p.toJson();
    CHECK(Project::fromJson(saved).toJson() == saved);
}

TEST_CASE("filters attached to a video clip go where it goes", "[core][modifiers]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 20.0}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const auto c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 2.0}, {"duration", 10.0}})["id"].get<std::string>();
    const Json gray = Json::array({{{"type", "grayscale"}}});

    // Only video clips take them, and only where the clip plays.
    CHECK(refused(bus, "filter.attach", {{"clip", c}, {"start", 13.0}, {"filters", gray}}));
    const Json f = bus.execute("filter.attach", {{"clip", c}, {"start", 4.0}, {"duration", 20.0}, {"filters", gray}, {"name", "Gray"}});
    const std::string id = f["id"].get<std::string>();
    CHECK(f["clip"] == c);
    CHECK(f["start"].get<double>() == 4.0);
    CHECK(f["params"]["scope"] == "layer");

    // As the renderer sees it: a layer filter on the clip's track, cut off where the project ends.
    auto all = attachedFilters(p);
    REQUIRE(all.size() == 1);
    CHECK(all[0].start == 4'000'000);
    CHECK(all[0].duration == 8'000'000);
    CHECK(all[0].params["target"] == 0);

    // Moving the clip moves it.
    bus.execute("clip.move", {{"clip", c}, {"start", 5.0}});
    CHECK(attachedFilters(p)[0].start == 7'000'000);
    // Trimming the clip's start past it cuts it where it was.
    bus.execute("clip.trim", {{"clip", c}, {"edge", "start"}, {"to", 8.0}});
    all = attachedFilters(p);
    CHECK(all[0].start == 8'000'000);
    CHECK(p.tracks[0].clips[0].params["attached"][0]["duration"].get<double>() == 19.0);

    // It moves and trims on its own, along its clip, and changes like a filter clip.
    bus.execute("clip.move", {{"clip", id}, {"start", 9.0}});
    CHECK(attachedFilters(p)[0].start == 9'000'000);
    CHECK(refused(bus, "clip.move", {{"clip", id}, {"start", 16.0}}));
    CHECK(refused(bus, "clip.move", {{"clip", id}, {"start", 9.0}, {"track", t}}));
    bus.execute("clip.trim", {{"clip", id}, {"edge", "end"}, {"to", 10.0}});
    CHECK(attachedFilters(p)[0].duration == 1'000'000);
    bus.execute("filter.set", {{"clip", id}, {"name", "Grey"}, {"scope", "frame"}});
    CHECK(attachedFilters(p)[0].params["name"] == "Grey");
    CHECK(attachedFilters(p)[0].params["scope"] == "layer");

    // A split leaves it on the half it starts in; the other half gets the ones that start there.
    bus.execute("filter.attach", {{"clip", c}, {"start", 13.0}, {"duration", 1.0}, {"filters", gray}});
    const Json halves = bus.execute("clip.split", {{"clip", c}, {"at", 12.0}});
    const Clip& left = p.tracks[0].clips[0];
    const Clip& right = p.tracks[0].clips[1];
    REQUIRE(left.params["attached"].size() == 1);
    REQUIRE(right.params["attached"].size() == 1);
    CHECK(left.params["attached"][0]["id"] == id);
    CHECK(right.params["attached"][0]["start"].get<double>() == 1.0);

    // A copy's filters get ids of their own.
    const Json copy = bus.execute("clip.duplicate", {{"clip", halves["right"]}, {"start", 15.0}});
    std::set<std::string> ids;
    for (const auto& a : attachedFilters(p)) ids.insert(a.id);
    CHECK(ids.size() == 3);

    // Saved and opened again as it was; deleting it leaves the clip.
    const Json saved = p.toJson();
    CHECK(Project::fromJson(saved).toJson() == saved);
    bus.execute("clip.delete", {{"clip", id}});
    CHECK(!p.tracks[0].clips[0].params.contains("attached"));
    CHECK(p.tracks[0].clips.size() == 3);
    CHECK(attachedFilters(p).size() == 2);
}

TEST_CASE("the whole-picture filter track stays over the picture", "[core][modifiers]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    bus.execute("track.add", {{"name", "Screen"}});
    bus.execute("filter.add", {{"start", 0.0}, {"filters", Json::array({{{"type", "grayscale"}}})}});
    REQUIRE(p.tracks.size() == 2);
    CHECK(p.tracks[1].kind == "filter");
    CHECK(p.tracks[1].whole);
    CHECK(p.pictureTop() == 1);

    // New tracks go in under it, so its filters still change everything.
    CHECK(bus.execute("track.add", {{"name", "Webcam"}})["index"] == 1);
    bus.execute("annotation.add", {{"kind", "arrow"}, {"start", 0.0}});
    CHECK(p.tracks.back().whole);
    CHECK(p.tracks[2].kind == "overlay");
    // A zoom goes over it.
    bus.execute("zoom.add", {{"start", 0.0}});
    CHECK(p.tracks.back().kind == "zoom");
    CHECK(p.pictureTop() == 3);

    // A project from before: the filter track on top is the one.
    Json old = p.toJson();
    for (auto& t : old["tracks"]) t.erase("whole");
    const Project opened = Project::fromJson(old);
    CHECK(opened.tracks[3].whole);
    CHECK(std::count_if(opened.tracks.begin(), opened.tracks.end(), [](const Track& t) { return t.whole; }) == 1);
}
