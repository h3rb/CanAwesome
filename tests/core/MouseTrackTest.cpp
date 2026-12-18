// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/Cursor.hpp"
#include "canawesome/core/Timeline.hpp"
#include "canawesome/plugins/CursorShapes.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

using namespace canawesome::core;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

// A recording with its input log beside it (the video itself is never read).
struct Recording {
    fs::path video;
    explicit Recording(const std::string& name)
    {
        video = fs::temp_directory_path() / ("canawesome-mouse-" + name + ".mkv");
        std::ofstream(video) << "not a video";
        std::ofstream(fs::path(video.string() + ".input.jsonl"))
            << R"({"format":"canawesome-input/0","originX":0,"originY":0,"width":1920,"height":1080})" << "\n"
            << R"({"t":100000,"e":"move","x":960,"y":540})" << "\n"
            << R"({"t":500000,"e":"down","x":960,"y":540,"b":1})" << "\n"
            << R"({"t":700000,"e":"down","x":100,"y":100,"b":2})" << "\n";
    }
    ~Recording()
    {
        std::error_code ec;
        fs::remove(video, ec);
        fs::remove(fs::path(video.string() + ".input.jsonl"), ec);
    }
    Recording(const Recording&) = delete;
    Recording& operator=(const Recording&) = delete;
};

const Clip* findClip(const Project& p, const std::string& id, const Track** on = nullptr)
{
    for (const Track& t : p.tracks)
        for (const Clip& c : t.clips)
            if (c.id == id) {
                if (on != nullptr) *on = &t;
                return &c;
            }
    return nullptr;
}

} // namespace

TEST_CASE("a recording's mouse actions land on a mouse track of their own, linked with the screen clip", "[core][mouse]")
{
    const Recording rec("linked");
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", rec.video.string()}, {"duration", 10.0}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const Json added = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 1.0}});
    const std::string screen = added["id"].get<std::string>();
    REQUIRE(added.contains("mouse"));
    const std::string mouse = added["mouse"].get<std::string>();

    // On a mouse track just above the screen's, showing the same part of the recording, linked to it.
    REQUIRE(p.tracks.size() == 2);
    CHECK(p.tracks[1].kind == "mouse");
    CHECK(p.tracks[1].name == "Screen mouse");
    const Clip* s = findClip(p, screen);
    const Clip* mc = findClip(p, mouse);
    REQUIRE(mc != nullptr);
    CHECK(mc->plugin == kMousePlugin);
    CHECK(mc->media == m);
    CHECK(mc->start == s->start);
    CHECK(mc->duration == s->duration);
    CHECK(mc->linked());
    CHECK(mc->link == s->link);
    CHECK(s->params.value("mouseTrack", false));
    CHECK(mouseHosts(p, *mc) == std::vector<std::string>{screen});

    // Edits to the screen clip carry it along.
    bus.execute("clip.move", {{"clip", screen}, {"start", 3.0}});
    CHECK(findClip(p, mouse)->start == 3'000'000);
    bus.execute("clip.set-speed", {{"clip", screen}, {"speed", 2.0}});
    CHECK(findClip(p, mouse)->speed == 2.0);
    CHECK(findClip(p, mouse)->duration == findClip(p, screen)->duration);
    const Json halves = bus.execute("clip.split", {{"clip", screen}, {"at", 4.0}});
    CHECK(p.tracks[1].clips.size() == 2);
    CHECK(p.tracks[1].clips[1].in == findClip(p, halves["right"].get<std::string>())->in);
    // Trimmed as media: no further than the recording goes.
    CHECK_THROWS(bus.execute("clip.trim", {{"clip", p.tracks[1].clips[1].id}, {"edge", "end"}, {"to", 60.0}}));

    // Only mouse actions go on a mouse track, and they go nowhere else.
    CHECK_THROWS(bus.execute("clip.add", {{"track", p.tracks[1].id}, {"media", m}, {"start", 20.0}}));

    // Unlinked, it moves alone, and still follows its screen clip on the canvas (its hosts).
    const std::string right = p.tracks[1].clips[1].id;
    bus.execute("clip.set-link", {{"clip", right}, {"linked", false}});
    bus.execute("clip.move", {{"clip", right}, {"start", 8.0}});
    CHECK(findClip(p, right)->start == 8'000'000);
    CHECK(mouseHosts(p, *findClip(p, right)).front() == halves["right"].get<std::string>());

    // One undo step took both clips and the track; undoing them all leaves nothing.
    while (bus.canUndo()) bus.undo();
    CHECK(p.tracks.empty());
}

TEST_CASE("a mouse clip's look is set on it, or through its screen clip", "[core][mouse]")
{
    const Recording rec("style");
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", rec.video.string()}, {"duration", 5.0}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const Json added = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}});
    const std::string screen = added["id"].get<std::string>();
    const std::string mouse = added["mouse"].get<std::string>();

    bus.execute("clip.set-cursor", {{"clip", screen}, {"cursorShape", "hand"}, {"rightClickColor", "#ff0000"}, {"rightClickShape", "burst"}});
    const CursorStyle s = CursorStyle::fromParams(findClip(p, mouse)->params);
    CHECK(s.cursorShape == "hand");
    CHECK(s.rightShape == "burst");
    CHECK(s.rightRgb[0] == Approx(1.0));
    CHECK(s.rightRgb[2] == Approx(0.0));
    CHECK_FALSE(findClip(p, screen)->params.contains("cursorShape"));
    CHECK_THROWS(bus.execute("clip.set-cursor", {{"clip", mouse}, {"clickShape", "star"}}));
    CHECK_THROWS(bus.execute("clip.set-cursor", {{"clip", mouse}, {"rightClickColor", "blue"}}));
    bus.execute("clip.set-cursor", {{"clip", mouse}, {"rightClicks", false}});
    CHECK_FALSE(CursorStyle::fromParams(findClip(p, mouse)->params).rightClicks);
}

TEST_CASE("projects from before mouse tracks get theirs, once", "[core][mouse]")
{
    const Recording rec("legacy");
    Project p;
    p.nextId = 10;
    p.media.push_back({"m1", rec.video.string(), 10'000'000, true, true, "", false});
    Track t;
    t.id = "t2";
    t.name = "Screen";
    Clip c;
    c.id = "c3";
    c.media = "m1";
    c.duration = 4'000'000;
    c.params = {{"cursorColor", "#00ff00"}, {"clickRings", false}, {"slot", 0}};
    t.clips.push_back(c);
    p.tracks.push_back(t);
    Track over;
    over.id = "t4";
    over.kind = "video";
    over.name = "Webcam";
    p.media.push_back({"m5", "webcam-without-log.mkv", 10'000'000, true, false, "", false});
    Clip cam;
    cam.id = "c6";
    cam.media = "m5";
    cam.duration = 4'000'000;
    over.clips.push_back(cam);
    p.tracks.push_back(over);

    CHECK(addMissingMouseClips(p) == 1);
    REQUIRE(p.tracks.size() == 3);
    CHECK(p.tracks[1].kind == "mouse");
    CHECK(p.tracks[2].id == "t4");
    // The webcam over it keeps its place on the canvas though its track moved up.
    CHECK(placementSlot(p.tracks[2].clips.at(0), 2) == 1);
    const Clip& mouse = p.tracks[1].clips.at(0);
    CHECK(mouse.params.value("cursorColor", std::string()) == "#00ff00");
    CHECK_FALSE(mouse.params.value("clickRings", true));
    CHECK_FALSE(p.tracks[0].clips[0].params.contains("cursorColor"));

    // A mouse clip deleted on purpose stays deleted.
    p.tracks[1].clips.clear();
    CHECK(addMissingMouseClips(p) == 0);
    CommandBus bus;
    addTimelineCommands(bus, p);
    const Json again = bus.execute("clip.add-mouse", {{"clip", "c3"}});
    CHECK(again["track"] == p.tracks[1].id);

    // The project saves and loads with its mouse track.
    const Project back = Project::fromJson(p.toJson());
    CHECK(back.tracks[1].kind == "mouse");
    CHECK(back.tracks[1].clips.at(0).plugin == kMousePlugin);
}

TEST_CASE("a freeze frame holds the cursor still with the picture", "[core][mouse]")
{
    const Recording rec("freeze");
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", rec.video.string()}, {"duration", 10.0}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const Json added = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}});
    bus.execute("clip.freeze", {{"clip", added["id"]}, {"at", 2.0}, {"duration", 1.0}});
    const Track& mouse = p.tracks[1];
    REQUIRE(mouse.clips.size() == 3);
    CHECK(mouse.clips[1].freeze);
    CHECK(mouse.clips[1].in == 2'000'000);
    CHECK(mouse.clips[2].start == 3'000'000);
    CHECK(mouse.clips[2].in == 2'000'000); // in step with the picture after the hold
}

TEST_CASE("right clicks are read from the log and drawn as their own marks", "[core][mouse]")
{
    using namespace canawesome::plugins;
    const char* const log = R"({"format":"canawesome-input/0","originX":0,"originY":0,"width":1920,"height":1080}
{"t":100000,"e":"move","x":960,"y":540}
{"t":500000,"e":"down","x":960,"y":540,"b":2}
)";
    const CursorPath path = parseCursorPath(log);
    REQUIRE(path.rightClicks.size() == 1);
    CHECK(path.clicks.empty());
    CHECK(clickRingsAt(path, 600'000, true).size() == 1);
    CHECK(clickRingsAt(path, 600'000).empty());

    CursorStyle style;
    std::vector<Shape> shapes;
    appendCursorShapes(shapes, cursorAt(path, 600'000), {}, clickRingsAt(path, 600'000, true), style, placementInRect(0, 0, 1920, 1080, 0));
    // The default right-click mark is a mouse (shell, lit button, two lines), under the arrow's four shapes.
    REQUIRE(shapes.size() == 8);
    CHECK(shapes[1].fill.b == Approx(style.rightRgb[2]));
    CHECK(shapes[1].x > 960.0f); // the lit right button is right of the mouse's middle

    style.rightClicks = false;
    shapes.clear();
    appendCursorShapes(shapes, cursorAt(path, 600'000), {}, clickRingsAt(path, 600'000, true), style, placementInRect(0, 0, 1920, 1080, 0));
    CHECK(shapes.size() == 4);
}

TEST_CASE("the cursor turns, scales and hides with the picture it is placed on", "[core][mouse]")
{
    using namespace canawesome::plugins;
    CursorPath path;
    path.samples = {{0, 960, 540}};
    CursorStyle style;
    style.rings = false;

    // A placement that turns the picture a quarter turn and halves it, hiding its left half.
    CursorPlacement turned;
    turned.unit = 0.5f;
    turned.turn = 90;
    turned.map = [](double x, double y, float& cx, float& cy) {
        if (x < 960) return false;
        cx = static_cast<float>(1000 - (y - 540) * 0.5);
        cy = static_cast<float>(500 + (x - 960) * 0.5);
        return true;
    };
    std::vector<Shape> shapes;
    appendCursorShapes(shapes, cursorAt(path, 0), {}, {}, style, turned);
    REQUIRE(shapes.size() == 4);
    const Shape& head = shapes[0];
    CHECK(head.x == Approx(1000));
    CHECK(head.y == Approx(500));
    // The arrow's shaft points down the turned picture: 21 units at half size, turned to the left.
    CHECK(head.x2 == Approx(1000 - 21 * 0.5));
    CHECK(head.y2 == Approx(500).margin(1e-3));
    CHECK(shapes[1].rotation == Approx(90 + 67.6));

    path.samples = {{0, 100, 540}}; // over the hidden half
    shapes.clear();
    appendCursorShapes(shapes, cursorAt(path, 0), {}, {}, style, turned);
    CHECK(shapes.empty());

    // Every cursor shape draws something with its hot spot on the point.
    path.samples = {{0, 960, 540}};
    for (const char* shape : kCursorShapes) {
        style.cursorShape = shape;
        shapes.clear();
        appendCursorShapes(shapes, cursorAt(path, 0), {}, {}, style, placementInRect(0, 0, 1920, 1080, 0));
        CHECK_FALSE(shapes.empty());
    }
    // And every click mark.
    CursorPath clicked;
    clicked.samples = {{0, 960, 540}};
    clicked.clicks = {{0, 960, 540}};
    style.rings = true;
    style.cursorShape = "arrow";
    for (const char* mark : kClickShapes) {
        style.clickShape = mark;
        shapes.clear();
        appendCursorShapes(shapes, cursorAt(clicked, 100'000), clickRingsAt(clicked, 100'000), {}, style, placementInRect(0, 0, 1920, 1080, 0));
        CHECK(shapes.size() > 4);
    }
}
