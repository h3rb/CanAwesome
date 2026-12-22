// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/Captions.hpp"
#include "canawesome/core/Chapters.hpp"
#include "canawesome/core/Crop.hpp"
#include "canawesome/core/Faces.hpp"
#include "canawesome/core/Filters.hpp"
#include "canawesome/core/Look.hpp"
#include "canawesome/core/Timeline.hpp"
#include "canawesome/core/Keyframes.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>

using namespace canawesome::core;

namespace {

std::string failure(CommandBus& bus, const std::string& name, const Json& params)
{
    try {
        bus.execute(name, params);
    } catch (const CommandError& e) {
        return e.what();
    }
    return "ok";
}

} // namespace

static bool clipJsonHasNo(const Json& project, const char* key)
{
    for (const auto& t : project["tracks"])
        for (const auto& c : t["clips"])
            if (c.contains(key)) return false;
    return true;
}

TEST_CASE("clips are placed, moved, trimmed, split and deleted through commands", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);

    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const auto c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 2.0}, {"in", 1.0}})["id"].get<std::string>();
    CHECK(m == "m1");
    CHECK(t == "t2");
    CHECK(c == "c3");
    REQUIRE(p.tracks[0].clips.size() == 1);
    CHECK(p.tracks[0].clips[0].duration == 9'000'000); // the rest of the media after the in point
    CHECK(p.duration() == 11'000'000);

    bus.execute("clip.move", {{"clip", c}, {"start", 0.5}});
    CHECK(p.tracks[0].clips[0].start == 500'000);

    bus.execute("clip.trim", {{"clip", c}, {"edge", "start"}, {"to", 1.5}}); // cut the first second
    CHECK(p.tracks[0].clips[0].start == 1'500'000);
    CHECK(p.tracks[0].clips[0].in == 2'000'000);
    CHECK(p.tracks[0].clips[0].end() == 9'500'000); // the end stays put

    bus.execute("clip.trim", {{"clip", c}, {"edge", "end"}, {"to", 5.0}});
    CHECK(p.tracks[0].clips[0].duration == 3'500'000);

    const Json halves = bus.execute("clip.split", {{"clip", c}, {"at", 3.0}});
    CHECK(halves == Json{{"left", "c3"}, {"right", "c4"}});
    REQUIRE(p.tracks[0].clips.size() == 2);
    CHECK(p.tracks[0].clips[1].start == 3'000'000);
    CHECK(p.tracks[0].clips[1].in == 3'500'000); // continues where the left half stops
    CHECK(p.tracks[0].clips[1].end() == 5'000'000);

    bus.execute("clip.delete", {{"clip", "c3"}});
    CHECK(p.tracks[0].clips.size() == 1);

    // Undo walks back through every step, to an empty project; redo replays them with the same ids.
    const Json finalState = p.toJson();
    int steps = 0;
    while (bus.canUndo()) {
        bus.undo();
        ++steps;
    }
    CHECK(steps == 8);
    CHECK(p.media.empty());
    CHECK(p.tracks.empty());
    while (bus.canRedo()) bus.redo();
    CHECK(p.toJson() == finalState);
}

TEST_CASE("the timeline refuses overlaps and edits outside the media, leaving the project as it was", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    bus.execute("media.add", {{"path", "a.mkv"}, {"duration", 4.0}});
    bus.execute("track.add", {});
    bus.execute("clip.add", {{"track", "t2"}, {"media", "m1"}, {"start", 0}});      // c3: 0 to 4 s
    bus.execute("clip.add", {{"track", "t2"}, {"media", "m1"}, {"start", 6}, {"duration", 2}}); // c4: 6 to 8 s
    const Json before = p.toJson();

    CHECK(failure(bus, "clip.add", {{"track", "t2"}, {"media", "m1"}, {"start", 3}}).rfind("clip.add: clip would overlap c3", 0) == 0);
    CHECK(failure(bus, "clip.move", {{"clip", "c4"}, {"start", 3.5}}).rfind("clip.move: clip would overlap c3", 0) == 0);
    CHECK(failure(bus, "clip.trim", {{"clip", "c3"}, {"edge", "end"}, {"to", 5}}) == "clip.trim: the media ends at 4.000000 s");
    CHECK(failure(bus, "clip.trim", {{"clip", "c3"}, {"edge", "start"}, {"to", 4}}) == "clip.trim: trim would leave less than 1 ms");
    CHECK(failure(bus, "clip.split", {{"clip", "c3"}, {"at", 5}}) == "clip.split: split point must be inside the clip");
    CHECK(failure(bus, "clip.add", {{"track", "t9"}, {"media", "m1"}, {"start", 9}}) == "clip.add: no track t9");
    CHECK(failure(bus, "clip.add", {{"track", "t2"}, {"media", "m1"}, {"start", 9}, {"in", 5}}) ==
          "clip.add: in point is past the end of m1");
    CHECK(failure(bus, "track.add", {{"kind", "subtitle"}}) == "params.kind: must be one of [\"video\",\"audio\",\"overlay\",\"mouse\",\"zoom\",\"caption\",\"filter\",\"composite\"]");
    CHECK(p.toJson() == before);
    CHECK(bus.undoLabel() == "Add clip");

    // Moving to another track is fine where there is room.
    bus.execute("track.add", {{"kind", "audio"}});
    bus.execute("clip.move", {{"clip", "c4"}, {"start", 1}, {"track", "t5"}});
    CHECK(p.tracks[1].clips.size() == 1);
    CHECK(p.tracks[0].clips.size() == 1);
}

TEST_CASE("a project round-trips through JSON and bad documents are refused", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    bus.execute("media.add", {{"path", "C:/Videos/take 1.mkv"}, {"duration", 12.5}, {"audio", true}});
    bus.execute("track.add", {{"name", "Screen"}});
    bus.execute("clip.add", {{"track", "t2"}, {"media", "m1"}, {"start", 1.25}, {"in", 0.5}, {"duration", 3}});

    const Json saved = bus.execute("project.get");
    CHECK(saved["duration"] == 4.25);
    const Project loaded = Project::fromJson(p.toJson());
    CHECK(loaded.toJson() == p.toJson());
    CHECK(loaded.nextId == 4);

    Json bad = p.toJson();
    bad["tracks"][0]["clips"][0]["media"] = "m9";
    CHECK_THROWS_AS(Project::fromJson(bad), std::invalid_argument);
    Json overlapping = p.toJson();
    overlapping["tracks"][0]["clips"].push_back(overlapping["tracks"][0]["clips"][0]);
    overlapping["tracks"][0]["clips"][1]["id"] = "c9";
    CHECK_THROWS_AS(Project::fromJson(overlapping), std::invalid_argument);
    CHECK_THROWS_AS(Project::fromJson(Json{{"format", "something-else"}}), std::invalid_argument);
    CHECK_THROWS_AS(Project::fromJson(Json::object()), std::invalid_argument);
}

TEST_CASE("keyframes move a clip's picture, stay on their frames through a split and are undoable", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 20.0}, {"video", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 2.0}, {"in", 1.0}, {"duration", 10.0}})["id"].get<std::string>();

    bus.execute("clip.set-keyframe", {{"clip", c}, {"at", 3.0}});                                      // as it is: x 0, scale 1
    bus.execute("clip.set-keyframe", {{"clip", c}, {"at", 7.0}, {"x", 400.0}, {"scale", 0.5}});
    auto keys = keyframesOf(p.tracks[0].clips[0]);
    REQUIRE(keys.size() == 2);
    CHECK(keys[0].at == 2'000'000); // timed in the file: 1 s in + 1 s into the clip
    CHECK(keys[1].at == 6'000'000);
    // Halfway, eased: halfway there.
    const Motion mid = motionAt(keys, 4'000'000);
    CHECK(mid.x == Catch::Approx(200.0));
    CHECK(mid.scale == Catch::Approx(0.75));
    CHECK(motionAt(keys, 0).x == 0.0);           // held before the first
    CHECK(motionAt(keys, 9'000'000).x == 400.0); // and after the last
    // A value not given keeps what the keyframe had; one at the same time is changed, not added.
    bus.execute("clip.set-keyframe", {{"clip", c}, {"at", 7.0}, {"opacity", 0.5}});
    keys = keyframesOf(p.tracks[0].clips[0]);
    REQUIRE(keys.size() == 2);
    CHECK(keys[1].motion.x == 400.0);
    CHECK(keys[1].motion.opacity == 0.5);
    CHECK(!failure(bus, "clip.set-keyframe", {{"clip", c}, {"at", 13.0}}).empty()); // past the clip
    CHECK(Project::fromJson(p.toJson()).toJson() == p.toJson());

    // A split keeps every keyframe on both halves, still on the frames they were set on.
    bus.execute("clip.split", {{"clip", c}, {"at", 5.0}});
    const Clip& right = p.tracks[0].clips[1];
    CHECK(motionAt(keyframesOf(right), right.in).x == Catch::Approx(mid.x));

    CHECK(!failure(bus, "clip.delete-keyframe", {{"clip", c}, {"at", 4.0}}).empty()); // none there
    bus.execute("clip.delete-keyframe", {{"clip", c}, {"at", 3.0}});
    CHECK(keyframesOf(p.tracks[0].clips[0]).size() == 1);
    bus.undo();
    bus.undo();
    bus.undo();
    bus.undo();
    CHECK(keyframesOf(p.tracks[0].clips[0]).size() == 1);
    bus.undo();
    CHECK(keyframesOf(p.tracks[0].clips[0]).empty());
}

TEST_CASE("a motion preset spans the whole clip and replaces its keyframes", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 20.0}, {"video", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 2.0}, {"in", 1.0}, {"duration", 10.0}})["id"].get<std::string>();
    bus.execute("clip.set-keyframe", {{"clip", c}, {"at", 5.0}, {"rotation", 30.0}});

    bus.execute("clip.motion-preset", {{"clip", c}, {"preset", "zoom-in"}});
    auto keys = keyframesOf(p.tracks[0].clips[0]);
    REQUIRE(keys.size() == 2);
    CHECK(keys[0].at == 1'000'000); // the clip's first frame in the file
    CHECK(keys[1].at == 11'000'000); // and its last
    CHECK(keys[0].motion == Motion{});
    CHECK(keys[1].motion.scale == Catch::Approx(1.15));
    CHECK(keys[1].motion.rotation == 0.0); // the old keyframe is gone

    // A pan keeps the enlarged picture's edges outside the frame the whole way.
    bus.execute("clip.motion-preset", {{"clip", c}, {"preset", "pan-left"}, {"amount", 0.2}});
    keys = keyframesOf(p.tracks[0].clips[0]);
    REQUIRE(keys.size() == 2);
    CHECK(keys[0].motion.scale == Catch::Approx(1.2));
    CHECK(keys[0].motion.x == Catch::Approx(192.0));
    CHECK(keys[1].motion.x == Catch::Approx(-192.0));

    CHECK(!failure(bus, "clip.motion-preset", {{"clip", c}, {"preset", "spin"}}).empty());
    bus.undo();
    CHECK(keyframesOf(p.tracks[0].clips[0])[1].motion.scale == Catch::Approx(1.15));
}

TEST_CASE("the markers in an exported part become its chapters", "[core][timeline]")
{
    const std::vector<Marker> markers = {{"k1", 5'000'000, "Setup"}, {"k2", 20'000'000, ""}, {"k3", 40'000'000, "Wrap-up"}};
    // The whole timeline: an intro before the first marker, each to the next, the last to the end.
    auto c = chaptersFor(markers, 0, 60'000'000);
    REQUIRE(c.size() == 4);
    CHECK(c[0].title == "Intro");
    CHECK(c[0].end == 5'000'000);
    CHECK(c[1].title == "Setup");
    CHECK(c[1].start == 5'000'000);
    CHECK(c[1].end == 20'000'000);
    CHECK(c[2].title == "Chapter 2");
    CHECK(c[3].end == 60'000'000);
    // A part: times from its start, markers outside it left out, and the first chapter starting at 0.
    c = chaptersFor(markers, 19'500'000, 45'000'000);
    REQUIRE(c.size() == 2);
    CHECK(c[0].start == 0);
    CHECK(c[0].title == "Chapter 2");
    CHECK(c[1].start == 20'500'000);
    CHECK(c[1].end == 25'500'000);
    // Two markers at one moment: one chapter, named by the later.
    c = chaptersFor({{"a", 0, "One"}, {"b", 0, "Two"}, {"c", 3'000'000, "Three"}}, 0, 9'000'000);
    REQUIRE(c.size() == 2);
    CHECK(c[0].title == "Two");
    CHECK(c[0].end == 3'000'000);
    CHECK(chaptersFor({}, 0, 9'000'000).empty());
    CHECK(chaptersFor(markers, 50'000'000, 60'000'000).empty());
}

TEST_CASE("a crop cuts the picture's edges away and leaves the rest in place", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 20.0}, {"video", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}, {"duration", 10.0}})["id"].get<std::string>();
    CHECK(cropOf(p.tracks[0].clips[0].params).none());

    bus.execute("clip.set-crop", {{"clip", c}, {"left", 0.25}, {"bottom", 0.1}});
    CHECK(bus.undoLabel() == "Crop clip");
    Crop crop = cropOf(p.tracks[0].clips[0].params);
    CHECK(crop.left == 0.25);
    CHECK(crop.bottom == 0.1);
    const auto kept = crop.kept();
    CHECK(kept[0] == 0.25);
    CHECK(kept[2] == Catch::Approx(0.75));
    CHECK(kept[3] == Catch::Approx(0.9));

    // Only the edges given change; a split keeps the crop on both halves; saving keeps it.
    bus.execute("clip.set-crop", {{"clip", c}, {"right", 0.25}});
    CHECK(cropOf(p.tracks[0].clips[0].params).left == 0.25);
    CHECK(cropOf(p.tracks[0].clips[0].params).right == 0.25);
    bus.execute("clip.split", {{"clip", c}, {"at", 4.0}});
    CHECK(cropOf(p.tracks[0].clips[1].params).right == 0.25);
    const Json saved = p.toJson();
    CHECK(Project::fromJson(saved).toJson() == saved);
    bus.undo();

    // Too little left is refused; all edges back to 0 removes it.
    CHECK(!failure(bus, "clip.set-crop", {{"clip", c}, {"left", 0.6}, {"right", 0.38}}).empty());
    bus.execute("clip.set-crop", {{"clip", c}, {"left", 0.0}, {"right", 0.0}, {"bottom", 0.0}});
    CHECK_FALSE(p.tracks[0].clips[0].params.contains("crop"));
    bus.undo();
    CHECK(cropOf(p.tracks[0].clips[0].params).right == 0.25);

    // Params that are not a usable crop read as none.
    CHECK(cropOf(Json{{"crop", {0.5, 0.0, 0.5, 0.0}}}).none());
    CHECK(cropOf(Json{{"crop", "all"}}).none());
}

TEST_CASE("a clip's picture can be mirrored or turned upside down, apart from its crop", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "webcam.mkv"}, {"duration", 20.0}, {"video", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}, {"duration", 10.0}})["id"].get<std::string>();
    bus.execute("clip.set-flip", {{"clip", c}, {"horizontal", true}});
    CHECK(bus.undoLabel() == "Flip clip");
    CHECK(p.tracks[0].clips[0].params["flip"] == "h");
    // A crop keeps the flip, and the flip the crop.
    bus.execute("clip.set-crop", {{"clip", c}, {"left", 0.25}});
    bus.execute("clip.set-flip", {{"clip", c}, {"vertical", true}});
    const Crop read = cropOf(Project::fromJson(p.toJson()).tracks[0].clips[0].params);
    CHECK(read.flipH);
    CHECK(read.flipV);
    CHECK(read.left == Catch::Approx(0.25));
    bus.execute("clip.set-flip", {{"clip", c}, {"horizontal", false}, {"vertical", false}});
    CHECK_FALSE(p.tracks[0].clips[0].params.contains("flip"));
    CHECK(cropOf(p.tracks[0].clips[0].params).left == Catch::Approx(0.25));
    // Malformed in a hand-edited file: no flip.
    CHECK_FALSE(cropOf(Json{{"flip", 3}}).flipH);
}

TEST_CASE("a clip's shape: as it is, rounded, or a circle", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "webcam.mkv"}, {"duration", 20.0}, {"video", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}, {"duration", 10.0}})["id"].get<std::string>();
    CHECK(shapeOf(p.tracks[0].clips[0].params) == "rect");
    bus.execute("clip.set-shape", {{"clip", c}, {"shape", "circle"}});
    CHECK(bus.undoLabel() == "Change clip shape");
    CHECK(shapeOf(p.tracks[0].clips[0].params) == "circle");
    CHECK(Project::fromJson(p.toJson()).tracks[0].clips[0].params["shape"] == "circle");
    bus.execute("clip.set-shape", {{"clip", c}, {"shape", "rect"}});
    CHECK_FALSE(p.tracks[0].clips[0].params.contains("shape")); // the default is not saved
    bus.undo();
    CHECK(shapeOf(p.tracks[0].clips[0].params) == "circle");
    CHECK(!failure(bus, "clip.set-shape", {{"clip", c}, {"shape", "star"}}).empty());
    CHECK(shapeOf(Json{{"shape", "star"}}) == "rect");
}

TEST_CASE("a clip's border follows its shape and is saved in its params", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "webcam.mkv"}, {"duration", 20.0}, {"video", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}, {"duration", 10.0}})["id"].get<std::string>();
    CHECK(borderOf(p.tracks[0].clips[0].params).none());
    bus.execute("clip.set-border", {{"clip", c}, {"width", 0.03}, {"color", "#3B82F6"}});
    CHECK(bus.undoLabel() == "Change clip border");
    const Border b = borderOf(Project::fromJson(p.toJson()).tracks[0].clips[0].params);
    CHECK(b.width == Catch::Approx(0.03));
    CHECK(b.rgb[0] == Catch::Approx(0x3b / 255.0));
    CHECK(b.rgb[2] == Catch::Approx(0xf6 / 255.0));
    bus.execute("clip.set-border", {{"clip", c}, {"width", 0.0}});
    CHECK_FALSE(p.tracks[0].clips[0].params.contains("border"));
    bus.undo();
    CHECK_FALSE(borderOf(p.tracks[0].clips[0].params).none());
    CHECK(!failure(bus, "clip.set-border", {{"clip", c}, {"width", 0.5}}).empty());
    CHECK(!failure(bus, "clip.set-border", {{"clip", c}, {"width", 0.02}, {"color", "white"}}).empty());
    CHECK(borderOf(Json{{"border", {{"width", 0.02}, {"color", "#zzzzzz"}}}}).none());
    CHECK(borderOf(Json{{"border", {{"width", 9.0}}}}).width == Catch::Approx(kMaxBorder));
}

TEST_CASE("a clip's colour key takes a backdrop out, and is saved in its params", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "webcam.mkv"}, {"duration", 20.0}, {"video", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}, {"duration", 10.0}})["id"].get<std::string>();
    CHECK(keyOf(p.tracks[0].clips[0].params).none());
    bus.execute("clip.set-key", {{"clip", c}, {"color", "#00ff00"}});
    CHECK(bus.undoLabel() == "Change clip key");
    const ChromaKey k = keyOf(Project::fromJson(p.toJson()).tracks[0].clips[0].params);
    CHECK(k.tolerance == Catch::Approx(kDefaultKeyTolerance));
    CHECK(k.softness == Catch::Approx(kDefaultKeySoftness));
    // Green's chroma, as the shader measures it.
    CHECK(k.chroma()[0] == Catch::Approx(-0.3854));
    CHECK(k.chroma()[1] == Catch::Approx(-0.4542));
    // Grey has none.
    ChromaKey grey;
    grey.rgb = {0.5f, 0.5f, 0.5f};
    CHECK(grey.chroma()[0] == Catch::Approx(0.0).margin(1e-6));
    CHECK(grey.chroma()[1] == Catch::Approx(0.0).margin(1e-6));
    bus.execute("clip.set-key", {{"clip", c}, {"color", "none"}});
    CHECK_FALSE(p.tracks[0].clips[0].params.contains("key"));
    bus.undo();
    CHECK_FALSE(keyOf(p.tracks[0].clips[0].params).none());
    CHECK(!failure(bus, "clip.set-key", {{"clip", c}, {"color", "green"}}).empty());
    CHECK(!failure(bus, "clip.set-key", {{"clip", c}, {"color", "#00ff00"}, {"tolerance", 0.0}}).empty());
}

TEST_CASE("a clip's colour adjustment changes only what is given, and is saved in its params", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 20.0}, {"video", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}, {"duration", 10.0}})["id"].get<std::string>();
    CHECK(adjustOf(p.tracks[0].clips[0].params).none());
    bus.execute("clip.set-color", {{"clip", c}, {"brightness", 0.2}, {"saturation", -1.0}});
    CHECK(bus.undoLabel() == "Adjust clip colour");
    bus.execute("clip.set-color", {{"clip", c}, {"contrast", 0.5}});
    const ColorAdjust a = adjustOf(Project::fromJson(p.toJson()).tracks[0].clips[0].params);
    CHECK(a.brightness == Catch::Approx(0.2));
    CHECK(a.contrast == Catch::Approx(0.5));
    CHECK(a.saturation == Catch::Approx(-1.0));
    bus.execute("clip.set-color", {{"clip", c}, {"brightness", 0.0}, {"contrast", 0.0}, {"saturation", 0.0}});
    CHECK_FALSE(p.tracks[0].clips[0].params.contains("adjust"));
    bus.undo();
    CHECK(adjustOf(p.tracks[0].clips[0].params).contrast == Catch::Approx(0.5));
    CHECK(!failure(bus, "clip.set-color", {{"clip", c}, {"brightness", 1.5}}).empty());
    // Out of range in a hand-edited file: held to -1..1.
    CHECK(adjustOf(Json{{"adjust", {{"saturation", -4.0}}}}).saturation == Catch::Approx(-1.0));
}

TEST_CASE("a keyframe's ease says how the picture goes to the next one", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 20.0}, {"video", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}, {"duration", 10.0}})["id"].get<std::string>();
    bus.execute("clip.set-keyframe", {{"clip", c}, {"at", 0.0}, {"x", 0.0}});
    bus.execute("clip.set-keyframe", {{"clip", c}, {"at", 4.0}, {"x", 400.0}});

    // A quarter of the way: smooth is behind an even pace, linear is on it, hold has not moved.
    CHECK(motionAt(keyframesOf(p.tracks[0].clips[0]), 1'000'000).x == Catch::Approx(400 * 0.15625));
    bus.execute("clip.set-keyframe", {{"clip", c}, {"at", 0.0}, {"ease", "linear"}});
    auto keys = keyframesOf(p.tracks[0].clips[0]);
    CHECK(keys[0].ease == Ease::Linear);
    CHECK(keys[0].motion.x == 0.0); // the rest of the keyframe stays
    CHECK(motionAt(keys, 1'000'000).x == Catch::Approx(100.0));
    bus.execute("clip.set-keyframe", {{"clip", c}, {"at", 0.0}, {"ease", "hold"}});
    keys = keyframesOf(p.tracks[0].clips[0]);
    CHECK(motionAt(keys, 3'999'000).x == 0.0);
    CHECK(motionAt(keys, 4'000'000).x == 400.0);

    // Saved only when it is not the default, and read back.
    CHECK(p.tracks[0].clips[0].params["keyframes"][0]["ease"] == "hold");
    CHECK(!p.tracks[0].clips[0].params["keyframes"][1].contains("ease"));
    CHECK(Project::fromJson(p.toJson()).toJson() == p.toJson());
    CHECK(!failure(bus, "clip.set-keyframe", {{"clip", c}, {"at", 0.0}, {"ease", "bounce"}}).empty());
}

TEST_CASE("project.set-look changes only what it is given and is saved with the project", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    bus.execute("project.set-look", {{"padding", 0.06}, {"radius", 22.0}, {"shadow", true}, {"background", "ocean"}});
    bus.execute("project.set-look", {{"radius", 10.0}});
    const Look look = lookOf(p.look);
    CHECK(look.padding == 0.06);
    CHECK(look.radius == 10.0);
    CHECK(look.shadow);
    CHECK(look.active());
    CHECK(backgroundColors(look.background)[0] == "#0ea5e9");
    const auto r = look.inner();
    CHECK(r[2] / r[3] == Catch::Approx(16.0 / 9.0));
    CHECK(r[0] == Catch::Approx(1920 * 0.06));

    CHECK(Project::fromJson(p.toJson()).look == p.look);
    CHECK_FALSE(Project().toJson().contains("look")); // nothing saved until a look is set
    bus.execute("project.set-look", {{"background", "#112233"}});
    CHECK(backgroundColors(lookOf(p.look).background)[1] == "#112233");
    CHECK(failure(bus, "project.set-look", {{"background", "plaid"}}).find("no background") != std::string::npos);
    CHECK(failure(bus, "project.set-look", {{"padding", 0.5}}) != "");
    bus.execute("project.set-look", {{"captionPosition", "top"}, {"captionColor", "#FFD60A"}});
    CHECK(lookOf(p.look).captions.top);
    CHECK(lookOf(p.look).padding == 0.06); // the rest of the look stays
    CHECK(failure(bus, "project.set-look", {{"captionColor", "yellow"}}).find("#rrggbb") != std::string::npos);
    CHECK(failure(bus, "project.set-look", {{"captionPosition", "middle"}}) != "");
}

TEST_CASE("a word cut from a transcript caption takes its time out and closes the caption up", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "talk.mkv"}, {"duration", 10.0}, {"audio", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}});
    const Json words = Json::array({Json{{"start", 1.0}, {"end", 1.5}, {"text", "So"}}, Json{{"start", 1.5}, {"end", 2.0}, {"text", "um,"}},
                                     Json{{"start", 2.0}, {"end", 3.0}, {"text", "welcome."}}});
    const Json r = bus.execute("captions.import", {{"captions", Json::array({Json{{"start", 1.0}, {"end", 3.0}, {"text", "So um, welcome."}, {"words", words}}})}});
    CHECK(r["added"] == 1);
    const Clip* caption = &p.tracks.back().clips.at(0);
    REQUIRE(captionWords(*caption).size() == 3);
    CHECK(captionWords(*caption)[2].start == 2'000'000);
    CHECK(caption->params["text"] == "So um, welcome.");

    // Saved and opened again, the words are still there.
    CHECK(captionWords(Project::fromJson(p.toJson()).tracks.back().clips.at(0)).size() == 3);

    // Cut "um,": half a second leaves the video and the caption, which reads on without it.
    bus.execute("timeline.cut", {{"from", 1.5}, {"to", 2.0}});
    REQUIRE(p.tracks.back().clips.size() == 1);
    caption = &p.tracks.back().clips.at(0);
    CHECK(caption->start == 1'000'000);
    CHECK(caption->duration == 1'500'000);
    CHECK(caption->params["text"] == "So welcome.");
    const auto left = captionWords(*caption);
    REQUIRE(left.size() == 2);
    CHECK(left[1].start == 1'500'000);
    CHECK(left[1].end == 2'500'000);
    CHECK(p.tracks[0].clips.size() == 2); // the video, cut around the word
    CHECK(p.tracks[0].clips[1].start == 1'500'000);

    // A split shares the words out; typing new text drops them (they no longer match).
    const std::string id = caption->id;
    bus.execute("clip.split", {{"clip", id}, {"at", 1.5}});
    CHECK(p.tracks.back().clips[0].params["text"] == "So");
    CHECK(p.tracks.back().clips[1].params["text"] == "welcome.");
    bus.execute("caption.set", {{"clip", id}, {"text", "Hello"}});
    CHECK(captionWords(p.tracks.back().clips[0]).empty());

    bus.undo();
    bus.undo();
    bus.undo();
    CHECK(p.tracks.back().clips.at(0).params["text"] == "So um, welcome.");
    CHECK(!failure(bus, "captions.import", {{"srt", "x"}, {"captions", Json::array()}}).empty()); // one or the other
}

TEST_CASE("callouts are plugin clips on an overlay track, edited like any clip", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto video = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 0.0}});

    // The first callout makes an overlay track on top; the next one joins it.
    const Json a = bus.execute("callout.add", {{"start", 1.0}, {"text", "Click Save"}, {"x", 300.0}});
    const std::string c = a["id"].get<std::string>();
    REQUIRE(p.tracks.size() == 2);
    CHECK(p.tracks[1].kind == "overlay");
    CHECK(a["track"] == p.tracks[1].id);
    CHECK(a["plugin"] == "callout");
    CHECK(p.tracks[1].clips[0].duration == 3'000'000); // default length
    bus.execute("callout.add", {{"start", 5.0}, {"duration", 1.0}});
    CHECK(p.tracks.size() == 2);
    CHECK(p.tracks[1].clips[1].params["text"] == "Note");
    // One at the same time as the first stacks on a new overlay track.
    const Json stacked = bus.execute("callout.add", {{"start", 2.0}});
    REQUIRE(p.tracks.size() == 3);
    CHECK(stacked["track"] == p.tracks[2].id);
    bus.execute("clip.delete", {{"clip", stacked["id"]}});

    // Params merge; the rest stay.
    bus.execute("callout.set", {{"clip", c}, {"text", "Click Save as"}, {"y", 90.0}});
    CHECK(p.tracks[1].clips[0].params["text"] == "Click Save as");
    CHECK(p.tracks[1].clips[0].params["x"] == 300.0);
    CHECK(p.tracks[1].clips[0].params["y"] == 90.0);

    // Trims have no media to run out of. An earlier start starts the animation there.
    bus.execute("clip.trim", {{"clip", c}, {"edge", "end"}, {"to", 4.5}});
    bus.execute("clip.trim", {{"clip", c}, {"edge", "start"}, {"to", 0.5}});
    CHECK(p.tracks[1].clips[0].start == 500'000);
    CHECK(p.tracks[1].clips[0].duration == 4'000'000);
    CHECK(p.tracks[1].clips[0].in == 0);
    const Json halves = bus.execute("clip.split", {{"clip", c}, {"at", 2.0}});
    CHECK(p.tracks[1].clips[1].in == 1'500'000); // the second half carries on mid-animation
    CHECK(p.tracks[1].clips[1].plugin == "callout");

    // Callouts and media never share a track.
    CHECK(failure(bus, "clip.move", {{"clip", c}, {"start", 0.0}, {"track", video}}).find("overlay track") != std::string::npos);
    CHECK(failure(bus, "clip.add", {{"track", p.tracks[1].id}, {"media", m}, {"start", 8.0}}).find("only callouts") != std::string::npos);
    const std::string videoClip = p.tracks[0].clips[0].id;
    CHECK(failure(bus, "callout.set", {{"clip", videoClip}, {"text", "x"}}).find("not a callout") != std::string::npos);

    // Saved and opened again, unchanged.
    const Json saved = p.toJson();
    const Project back = Project::fromJson(saved);
    CHECK(back.toJson() == saved);
    CHECK(back.tracks[1].clips[0].params["text"] == "Click Save as");
    (void)halves;
}

TEST_CASE("a clip's volume and fades are undoable, survive splits and round-trip", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "talk.mkv"}, {"duration", 10.0}, {"audio", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}})["id"].get<std::string>();
    CHECK(clipJsonHasNo(p.toJson(), "volume")); // defaults are not saved

    bus.execute("clip.set-audio", {{"clip", c}, {"volume", 0.5}, {"fadeIn", 1.0}});
    bus.execute("clip.set-audio", {{"clip", c}, {"fadeOut", 2.0}});
    const Clip& clip = p.tracks[0].clips[0];
    CHECK(clip.volume == 0.5);
    CHECK(clip.fadeIn == 1'000'000);
    CHECK(clip.fadeOut == 2'000'000);
    CHECK(failure(bus, "clip.set-audio", {{"clip", c}, {"fadeIn", 9.0}}).find("longer than the clip") != std::string::npos);
    CHECK(!failure(bus, "clip.set-audio", {{"clip", c}, {"volume", 5.0}}).empty());

    // Saved and opened again, unchanged.
    const Json saved = p.toJson();
    CHECK(Project::fromJson(saved).toJson() == saved);

    // A split keeps the volume on both halves, the fade in on the left one and the fade out on the right one.
    bus.execute("clip.split", {{"clip", c}, {"at", 5.0}});
    CHECK(p.tracks[0].clips[0].fadeIn == 1'000'000);
    CHECK(p.tracks[0].clips[0].fadeOut == 0);
    CHECK(p.tracks[0].clips[1].fadeIn == 0);
    CHECK(p.tracks[0].clips[1].fadeOut == 2'000'000);
    CHECK(p.tracks[0].clips[1].volume == 0.5);

    bus.undo();
    bus.undo();
    CHECK(p.tracks[0].clips[0].fadeOut == 0);
    bus.undo();
    CHECK(p.tracks[0].clips[0].volume == 1.0);
    CHECK(p.tracks[0].clips[0].fadeIn == 0);
}

TEST_CASE("a clip's sound effects are saved, kept by a split, undoable and taken off the picture", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "talk.mkv"}, {"duration", 10.0}, {"audio", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}})["id"].get<std::string>();
    CHECK(clipJsonHasNo(p.toJson(), "soundFx"));

    // Added one at a time, each an undo step; params kept as numbers, anything else dropped.
    bus.execute("clip.add-sound-fx", {{"clip", c}, {"effect", "reverb"}, {"params", {{"mix", 40}, {"room", "big"}}}});
    const Json r = bus.execute("clip.add-sound-fx", {{"clip", c}, {"effect", "echo"}});
    REQUIRE(r["soundFx"].size() == 2);
    CHECK(r["soundFx"][0]["id"] == "reverb");
    CHECK(r["soundFx"][0]["params"]["mix"] == 40.0);
    CHECK(!r["soundFx"][0]["params"].contains("room"));
    CHECK(r["soundFx"][1]["params"].empty());

    // Set as a whole: reordered, one turned off.
    bus.execute("clip.set-sound-fx", {{"clip", c}, {"effects", Json::array({{{"id", "echo"}}, {{"id", "reverb"}, {"params", {{"mix", 40}}}, {"off", true}}})}});
    CHECK(p.tracks[0].clips[0].soundFx[0]["id"] == "echo");
    CHECK(p.tracks[0].clips[0].soundFx[1]["off"] == true);
    CHECK(!failure(bus, "clip.set-sound-fx", {{"clip", c}, {"effects", Json::array({{{"params", Json::object()}}})}}).empty());

    const Json saved = p.toJson();
    CHECK(Project::fromJson(saved).toJson() == saved);
    CHECK(Project::fromJson(saved).tracks[0].clips[0].soundFx.size() == 2);

    // Both halves of a split keep them.
    bus.execute("clip.split", {{"clip", c}, {"at", 5.0}});
    CHECK(p.tracks[0].clips[1].soundFx.size() == 2);
    bus.undo();
    bus.undo();
    CHECK(p.tracks[0].clips[0].soundFx.size() == 2);
    CHECK(p.tracks[0].clips[0].soundFx[0]["id"] == "reverb");
    bus.execute("clip.set-sound-fx", {{"clip", c}, {"effects", Json::array()}});
    CHECK(clipJsonHasNo(p.toJson(), "soundFx"));
    bus.undo();

    // Separating a video's sound takes its effects with it.
    const auto v = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 10.0}, {"audio", true}, {"video", true}})["id"].get<std::string>();
    const auto vt = bus.execute("track.add", {{"kind", "video"}})["id"].get<std::string>();
    const std::string vc = bus.execute("clip.add", {{"track", vt}, {"media", v}, {"start", 0.0}})["id"].get<std::string>();
    bus.execute("clip.add-sound-fx", {{"clip", vc}, {"effect", "chorus"}});
    const std::string sound = bus.execute("clip.separate-audio", {{"clip", vc}})["clip"].get<std::string>();
    for (const Track& track : p.tracks) {
        for (const Clip& k : track.clips) {
            if (k.id == vc) CHECK(k.soundFx.empty());
            if (k.id == sound) CHECK(k.soundFx.size() == 1);
        }
    }
}

TEST_CASE("a clip's noise removal is saved, kept by a split and undoable", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "talk.mkv"}, {"duration", 10.0}, {"audio", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}})["id"].get<std::string>();
    CHECK(clipJsonHasNo(p.toJson(), "denoise"));
    CHECK(bus.execute("clip.set-audio", {{"clip", c}, {"denoise", 0.5}})["denoise"] == 0.5);
    CHECK(!failure(bus, "clip.set-audio", {{"clip", c}, {"denoise", 2.0}}).empty());
    const Json saved = p.toJson();
    CHECK(Project::fromJson(saved).tracks[0].clips[0].denoise == 0.5);
    bus.execute("clip.split", {{"clip", c}, {"at", 4.0}});
    CHECK(p.tracks[0].clips[1].denoise == 0.5);
    bus.undo();
    bus.undo();
    CHECK(p.tracks[0].clips[0].denoise == 0);

    // Ducking (music under a voice) is saved the same way, only when on.
    CHECK(clipJsonHasNo(p.toJson(), "duck"));
    CHECK(bus.execute("clip.set-audio", {{"clip", c}, {"duck", true}})["duck"] == true);
    CHECK(Project::fromJson(p.toJson()).tracks[0].clips[0].duck);
    bus.undo();
    CHECK_FALSE(p.tracks[0].clips[0].duck);
}

TEST_CASE("timeline.cut removes a stretch from every track and closes the gap", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 20.0}})["id"].get<std::string>();
    const auto video = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 0.0}, {"duration", 10.0}});
    bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 12.0}, {"in", 2.0}, {"duration", 4.0}});
    bus.execute("caption.add", {{"start", 3.0}, {"duration", 2.0}, {"text", "um, so"}});
    bus.execute("caption.add", {{"start", 6.0}, {"duration", 2.0}, {"text", "here we go"}});

    // Cut the first caption's time: the video splits around it, the caption goes, the rest moves 2 s earlier.
    const Json r = bus.execute("timeline.cut", {{"from", 3.0}, {"to", 5.0}});
    CHECK(r["removed"] == 2.0);
    const auto& clips = p.tracks[0].clips;
    REQUIRE(clips.size() == 3);
    CHECK(clips[0].start == 0);
    CHECK(clips[0].duration == 3'000'000);
    CHECK(clips[1].start == 3'000'000);
    CHECK(clips[1].in == 5'000'000);
    CHECK(clips[1].duration == 5'000'000);
    CHECK(clips[2].start == 10'000'000);
    CHECK(clips[2].in == 2'000'000);
    const Track& captions = p.tracks[1];
    REQUIRE(captions.clips.size() == 1);
    CHECK(captions.clips[0].params["text"] == "here we go");
    CHECK(captions.clips[0].start == 4'000'000);
    CHECK(p.duration() == 14'000'000);

    // One undo step brings it all back.
    bus.undo();
    CHECK(p.tracks[0].clips.size() == 2);
    CHECK(p.tracks[1].clips.size() == 2);
    CHECK(failure(bus, "timeline.cut", {{"from", 5.0}, {"to", 5.0}}).find("after from") != std::string::npos);
}

TEST_CASE("a ripple delete closes the gap on the clip's own track only", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 20.0}})["id"].get<std::string>();
    const auto video = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const auto music = bus.execute("track.add", {{"name", "Music"}})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 0.0}, {"duration", 4.0}});
    const auto middle = bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 4.0}, {"duration", 3.0}})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 9.0}, {"duration", 2.0}});
    bus.execute("clip.add", {{"track", music}, {"media", m}, {"start", 8.0}, {"duration", 5.0}});

    const Json r = bus.execute("clip.delete", {{"clip", middle}, {"ripple", true}});
    CHECK(r["moved"] == 1);
    const auto& clips = p.tracks[0].clips;
    REQUIRE(clips.size() == 2);
    CHECK(clips[0].start == 0);
    CHECK(clips[1].start == 6'000'000); // keeps the 2 s gap it had after the deleted clip
    CHECK(p.tracks[1].clips[0].start == 8'000'000);
    CHECK(bus.undoLabel() == "Ripple delete clip");

    bus.undo();
    REQUIRE(p.tracks[0].clips.size() == 3);
    CHECK(p.tracks[0].clips[2].start == 9'000'000);
}

TEST_CASE("media.relink points media at a moved file, if it is long enough for its clips", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "C:/old/take.mkv"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}})["id"].get<std::string>();
    bus.execute("clip.trim", {{"clip", c}, {"edge", "end"}, {"to", 8.0}});

    CHECK(failure(bus, "media.relink", {{"media", m}, {"path", "D:/new/take.mkv"}, {"duration", 5.0}}).find("needs 8") != std::string::npos);
    CHECK(p.media[0].path == "C:/old/take.mkv");
    CHECK(failure(bus, "media.relink", {{"media", "m99"}, {"path", "x.mkv"}}).find("no media m99") != std::string::npos);

    bus.execute("media.relink", {{"media", m}, {"path", "D:/new/take.mkv"}, {"duration", 9.0}, {"audio", true}});
    CHECK(p.media[0].path == "D:/new/take.mkv");
    CHECK(p.media[0].duration == 9'000'000);
    CHECK(p.media[0].audio);
    bus.undo();
    CHECK(p.media[0].path == "C:/old/take.mkv");
    CHECK(p.media[0].duration == 10'000'000);
}

TEST_CASE("media.remove takes out a file no clip uses", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto used = bus.execute("media.add", {{"path", "C:/a.mkv"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto spare = bus.execute("media.add", {{"path", "C:/b.mkv"}, {"duration", 4.0}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", t}, {"media", used}, {"start", 0.0}, {"duration", 2.0}});
    bus.execute("clip.add", {{"track", t}, {"media", used}, {"start", 5.0}, {"duration", 2.0}});

    CHECK(failure(bus, "media.remove", {{"media", used}}).find("used by 2 clips") != std::string::npos);
    CHECK(failure(bus, "media.remove", {{"media", "m99"}}).find("no media m99") != std::string::npos);
    bus.execute("media.remove", {{"media", spare}});
    REQUIRE(p.media.size() == 1);
    CHECK(p.media[0].id == used);
    bus.undo();
    REQUIRE(p.media.size() == 2);
    CHECK(p.media[1].path == "C:/b.mkv");
}

TEST_CASE("overlay.add places a clip of any plugin by a plain name", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const Json c = bus.execute("overlay.add", {{"plugin", "my-badge"}, {"start", 2.0}, {"params", {{"label", "New"}}}});
    CHECK(c["plugin"] == "my-badge");
    CHECK(c["params"]["label"] == "New");
    CHECK(p.tracks[0].kind == "overlay");
    CHECK(failure(bus, "overlay.add", {{"plugin", "../evil"}, {"start", 0.0}}).find("only letters") != std::string::npos);
    CHECK(failure(bus, "overlay.add", {{"plugin", "zoom"}, {"start", 0.0}}).find("own commands") != std::string::npos);
}

TEST_CASE("markers are named points in time that save, move with a cut and undo", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 20.0}})["id"].get<std::string>();
    const auto video = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 0.0}, {"duration", 20.0}});

    const auto demo = bus.execute("marker.add", {{"at", 12.0}, {"label", "Demo"}})["id"].get<std::string>();
    const auto intro = bus.execute("marker.add", {{"at", 2.0}})["id"].get<std::string>();
    REQUIRE(p.markers.size() == 2);
    CHECK(p.markers[0].id == intro); // kept in time order
    CHECK(p.markers[1].label == "Demo");

    bus.execute("marker.set", {{"marker", intro}, {"label", "Intro"}});
    CHECK(bus.undoLabel() == "Rename marker");
    bus.execute("marker.set", {{"marker", intro}, {"at", 15.0}});
    CHECK(bus.undoLabel() == "Move marker");
    CHECK(p.markers[0].id == demo);
    bus.undo();
    CHECK(p.markers[0].id == intro);

    // Saved and read back.
    const Project loaded = Project::fromJson(p.toJson());
    REQUIRE(loaded.markers.size() == 2);
    CHECK(loaded.markers[0].label == "Intro");
    CHECK(loaded.markers[1].at == 12'000'000);

    // A cut moves later markers earlier, and one inside it to where it was.
    bus.execute("marker.add", {{"at", 5.0}, {"label", "Inside"}});
    bus.execute("timeline.cut", {{"from", 4.0}, {"to", 6.0}});
    CHECK(p.markers[1].at == 4'000'000);
    CHECK(p.markers[2].at == 10'000'000);

    bus.execute("marker.delete", {{"marker", demo}});
    CHECK(p.markers.size() == 2);
    CHECK(failure(bus, "marker.delete", {{"marker", demo}}).find("no marker") != std::string::npos);
}

TEST_CASE("zooms live on one zoom track and are edited like clips", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto video = bus.execute("track.add", {})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 0.0}});

    const Json z = bus.execute("zoom.add", {{"start", 1.0}, {"x", 300.0}, {"y", 200.0}});
    REQUIRE(p.tracks.size() == 2);
    CHECK(p.tracks[1].kind == "zoom");
    CHECK(z["plugin"] == "zoom");
    CHECK(z["params"]["scale"] == 2.0);
    CHECK(z["params"]["x"] == 300.0);
    CHECK(p.tracks[1].clips[0].duration == 3'000'000);
    // Zooms never overlap: the second one at the same time is refused, a later one joins the track.
    CHECK(failure(bus, "zoom.add", {{"start", 2.0}}).find("overlap") != std::string::npos);
    bus.execute("zoom.add", {{"start", 5.0}, {"duration", 2.0}, {"scale", 3.0}});
    CHECK(p.tracks.size() == 2);
    CHECK(p.tracks[1].clips.size() == 2);

    bus.execute("zoom.set", {{"clip", z["id"]}, {"scale", 1.5}, {"ease", 0.0}});
    CHECK(p.tracks[1].clips[0].params["scale"] == 1.5);
    CHECK(p.tracks[1].clips[0].params["x"] == 300.0);
    CHECK(!failure(bus, "zoom.set", {{"clip", z["id"]}, {"scale", 9.0}}).empty());
    const std::string videoClip = p.tracks[0].clips[0].id;
    CHECK(failure(bus, "zoom.set", {{"clip", videoClip}, {"scale", 2.0}}).find("not a zoom") != std::string::npos);
    CHECK(failure(bus, "callout.set", {{"clip", z["id"]}, {"text", "x"}}).find("not a callout") != std::string::npos);

    // Trim, split and move work; zooms stay off other tracks and other clips stay off the zoom track.
    bus.execute("clip.trim", {{"clip", z["id"]}, {"edge", "end"}, {"to", 3.5}});
    CHECK(p.tracks[1].clips[0].duration == 2'500'000);
    CHECK(failure(bus, "clip.move", {{"clip", z["id"]}, {"start", 0.0}, {"track", video}}).find("zoom track") != std::string::npos);
    CHECK(failure(bus, "clip.add", {{"track", p.tracks[1].id}, {"media", m}, {"start", 8.0}}).find("only zooms") != std::string::npos);
    CHECK(failure(bus, "clip.set-audio", {{"clip", z["id"]}, {"volume", 0.5}}).find("no sound") != std::string::npos);

    const Json saved = p.toJson();
    CHECK(Project::fromJson(saved).toJson() == saved);
}

TEST_CASE("a video clip's sound can go on an audio track of its own", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "talk.mp4"}, {"duration", 20.0}, {"audio", true}})["id"].get<std::string>();
    const auto silent = bus.execute("media.add", {{"path", "screen.mp4"}, {"duration", 20.0}})["id"].get<std::string>();
    const auto video = bus.execute("track.add", {{"name", "Talk"}})["id"].get<std::string>();
    const auto c = bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 1.0}, {"in", 2.0}, {"duration", 5.0}})["id"].get<std::string>();
    bus.execute("clip.set-audio", {{"clip", c}, {"volume", 1.5}, {"fadeIn", 0.5}});

    const Json r = bus.execute("clip.separate-audio", {{"clip", c}});
    CHECK(bus.undoLabel() == "Separate audio");
    REQUIRE(p.tracks.size() == 2);
    CHECK(p.tracks[1].kind == "audio");
    CHECK(p.tracks[1].name == "Talk sound");
    const Clip& sound = p.tracks[1].clips.at(0);
    CHECK(sound.id == r["clip"].get<std::string>());
    CHECK(sound.start == 1'000'000);
    CHECK(sound.in == 2'000'000);
    CHECK(sound.volume == 1.5);
    CHECK(sound.fadeIn == 500'000);
    CHECK(p.tracks[0].clips[0].volume == 0);
    CHECK(failure(bus, "clip.separate-audio", {{"clip", c}}).find("silent") != std::string::npos);

    // A second one goes on the same audio track when it is free there.
    const auto later = bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 8.0}, {"duration", 2.0}})["id"].get<std::string>();
    bus.execute("clip.separate-audio", {{"clip", later}});
    CHECK(p.tracks.size() == 2);
    CHECK(p.tracks[1].clips.size() == 2);

    const auto quiet = bus.execute("clip.add", {{"track", video}, {"media", silent}, {"start", 12.0}, {"duration", 2.0}})["id"].get<std::string>();
    CHECK(failure(bus, "clip.separate-audio", {{"clip", quiet}}).find("no sound") != std::string::npos);
    for (int i = 0; i < 4; ++i) bus.undo(); // the silent clip, the second separation and its clip, the first
    CHECK(p.tracks.size() == 1);
    CHECK(p.tracks[0].clips[0].volume == 1.5);
}

TEST_CASE("a recording's cursor settings are saved in its clip and kept by a split", "[core][timeline][cursor]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const std::string c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}})["id"].get<std::string>();
    CHECK(clipJsonHasNo(p.toJson(), "params")); // nothing set, nothing saved

    bus.execute("clip.set-cursor", {{"clip", c}, {"smooth", 0.25}, {"clickRings", false}});
    CHECK(p.tracks[0].clips[0].params["cursorSmooth"] == 0.25);
    CHECK(p.tracks[0].clips[0].params["clickRings"] == false);
    bus.execute("clip.set-cursor", {{"clip", c}, {"highlight", true}});
    CHECK(p.tracks[0].clips[0].params["cursorHighlight"] == true);
    const Json saved = p.toJson();
    CHECK(Project::fromJson(saved).toJson() == saved);

    bus.execute("clip.split", {{"clip", c}, {"at", 5.0}});
    CHECK(p.tracks[0].clips[1].params["cursorSmooth"] == 0.25);
    bus.undo();
    bus.undo();
    bus.undo();
    CHECK(p.tracks[0].clips[0].params.empty());

    const auto callout = bus.execute("callout.add", {{"start", 1.0}})["id"].get<std::string>();
    CHECK(failure(bus, "clip.set-cursor", {{"clip", callout}, {"show", false}}).find("no cursor") != std::string::npos);
}

namespace {
Json paramsOf(const Project& p, const Json& id)
{
    for (const auto& t : p.tracks)
        for (const auto& c : t.clips)
            if (c.id == id.get<std::string>()) return c.params;
    return {};
}
} // namespace

TEST_CASE("clip speed changes its length, moves the clips after it, and maps splits and trims", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 30.0}})["id"].get<std::string>();
    const auto video = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const auto c = bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 0.0}, {"in", 2.0}, {"duration", 10.0}})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 12.0}, {"duration", 3.0}});

    // Twice as fast: half as long, and the next clip keeps its 2 s gap.
    bus.execute("clip.set-speed", {{"clip", c}, {"speed", 2.0}});
    // A refused command puts the whole project back, so look the clips up each time.
    const auto clips = [&p]() -> std::vector<Clip>& { return p.tracks[0].clips; };
    CHECK(clips()[0].duration == 5'000'000);
    CHECK(clips()[0].sourceEnd() == 12'000'000);
    CHECK(clips()[1].start == 7'000'000);

    // A split at 1 s on the timeline is 2 s into the media.
    const Json halves = bus.execute("clip.split", {{"clip", c}, {"at", 1.0}});
    REQUIRE(clips().size() == 3);
    CHECK(clips()[1].in == 4'000'000);
    CHECK(clips()[1].speed == 2.0);
    CHECK(clips()[1].duration == 4'000'000);

    // Trimming the right half's start by 1 s skips 2 s of media; its end can't pass the media's end.
    bus.execute("clip.trim", {{"clip", halves["right"]}, {"edge", "start"}, {"to", 2.0}});
    CHECK(clips()[1].in == 6'000'000);
    CHECK(failure(bus, "clip.trim", {{"clip", halves["right"]}, {"edge", "end"}, {"to", 20.0}}).find("media ends at 14") != std::string::npos);

    // Saved and read back; slower again, and refused on a plugin clip.
    const Project loaded = Project::fromJson(p.toJson());
    CHECK(loaded.tracks[0].clips[1].speed == 2.0);
    bus.execute("clip.set-speed", {{"clip", halves["right"]}, {"speed", 0.5}});
    CHECK(clips()[1].duration == 12'000'000);
    CHECK(clips()[2].start == 16'000'000);
    const auto caption = bus.execute("caption.add", {{"start", 0.0}, {"text", "hi"}})["id"].get<std::string>();
    CHECK(failure(bus, "clip.set-speed", {{"clip", caption}, {"speed", 2.0}}).find("not a media clip") != std::string::npos);

    while (bus.canUndo()) bus.undo();
    CHECK(p.tracks.empty());
}

TEST_CASE("annotations: step numbers count up, params are checked against the kind", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto video = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 0.0}});

    const Json one = bus.execute("annotation.add", {{"kind", "step"}, {"start", 1.0}, {"params", {{"x", 200.0}, {"y", 150.0}}}});
    const Json two = bus.execute("annotation.add", {{"kind", "step"}, {"start", 4.0}});
    CHECK(one["plugin"] == "step");
    CHECK(one["params"]["number"] == "1");
    CHECK(two["params"]["number"] == "2");
    CHECK(p.tracks[1].kind == "overlay");
    CHECK(p.tracks[1].clips[0].duration == 3'000'000);

    const Json h = bus.execute("annotation.add", {{"kind", "highlight"}, {"start", 0.0}, {"duration", 2.0},
                                                  {"params", {{"x", 100.0}, {"y", 100.0}, {"w", 400.0}, {"h", 300.0}, {"dim", 0.7}}}});
    CHECK(h["track"] != one["track"]); // overlaps the first step in time, so it stacks on a new overlay track
    CHECK(p.tracks[1].name == "Callouts");
    CHECK(p.tracks[2].name == "Callouts 2"); // numbered, so the strip tells them apart
    bus.execute("annotation.set", {{"clip", h["id"]}, {"params", {{"w", 500.0}}}});
    CHECK(paramsOf(p, h["id"])["w"] == 500.0);
    CHECK(paramsOf(p, h["id"])["h"] == 300.0);

    // Callouts take annotation.set too.
    const Json c = bus.execute("annotation.add", {{"kind", "callout"}, {"start", 8.0}});
    CHECK(c["params"]["text"] == "Note");
    bus.execute("annotation.set", {{"clip", c["id"]}, {"params", {{"text", "Here"}}}});
    CHECK(paramsOf(p, c["id"])["text"] == "Here");

    CHECK(failure(bus, "annotation.add", {{"kind", "arrow"}, {"start", 0.0}, {"params", {{"text", "x"}}}}).find("no \"text\"") != std::string::npos);
    CHECK(failure(bus, "annotation.add", {{"kind", "highlight"}, {"start", 0.0}, {"params", {{"dim", 2.0}}}}).find("0 to 1") != std::string::npos);
    CHECK(failure(bus, "annotation.set", {{"clip", one["id"]}, {"params", {{"x", "left"}}}}).find("must be a number") != std::string::npos);
    CHECK(failure(bus, "annotation.set", {{"clip", p.tracks[0].clips[0].id}, {"params", Json::object()}}).find("not an annotation") != std::string::npos);
}

TEST_CASE("a track can be renamed, hidden and muted, undoably, and keeps it when saved", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto t = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    bus.execute("track.set", {{"track", t}, {"hidden", true}});
    bus.execute("track.set", {{"track", t}, {"muted", true}});
    bus.execute("track.set", {{"track", t}, {"name", "Webcam"}});
    CHECK(p.tracks[0].hidden);
    CHECK(p.tracks[0].muted);
    CHECK(p.tracks[0].name == "Webcam");
    CHECK(bus.undoLabel() == "Rename track");

    const Project back = Project::fromJson(p.toJson());
    CHECK(back.tracks[0].hidden);
    CHECK(back.tracks[0].muted);
    bus.execute("track.add", {{"name", "Sound"}, {"kind", "audio"}});
    CHECK_FALSE(p.toJson()["tracks"][1].contains("hidden")); // nothing written for an ordinary track
    bus.undo();

    bus.undo();
    bus.undo();
    CHECK(p.tracks[0].name == "Screen");
    CHECK_FALSE(p.tracks[0].muted);
    CHECK(p.tracks[0].hidden);
    CHECK(failure(bus, "track.set", {{"track", "t99"}, {"hidden", true}}).find("no track") != std::string::npos);
}

TEST_CASE("inserting time splits what plays there around a gap and moves everything later", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto sec = [](Micros v) { return static_cast<double>(v) / 1e6; };
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 20.0}, {"video", true}, {"audio", true}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}, {"duration", 10.0}});
    const Json callout = bus.execute("callout.add", {{"start", 2.0}, {"duration", 4.0}, {"text", "Hi"}});
    bus.execute("marker.add", {{"at", 7.0}, {"label", "Later"}});
    bus.execute("marker.add", {{"at", 1.0}, {"label", "Early"}});
    bus.execute("timeline.insert", {{"at", 4.0}, {"duration", 2.0}});
    CHECK(bus.undoLabel() == "Insert time");
    const auto& clips = p.tracks[0].clips;
    REQUIRE(clips.size() == 2);
    CHECK(sec(clips[0].end()) == Catch::Approx(4.0));
    CHECK(sec(clips[1].start) == Catch::Approx(6.0));
    CHECK(sec(clips[1].in) == Catch::Approx(4.0));
    CHECK(sec(clips[1].end()) == Catch::Approx(12.0));
    CHECK_FALSE(clips[1].freeze);
    // The callout showing at 4 s stays up over the gap.
    const Clip* found = nullptr;
    for (const Track& tr : p.tracks)
        for (const Clip& k : tr.clips)
            if (k.id == callout["id"].get<std::string>()) found = &k;
    REQUIRE(found != nullptr);
    const Clip& c = *found;
    CHECK(sec(c.start) == Catch::Approx(2.0));
    CHECK(sec(c.duration) == Catch::Approx(6.0));
    CHECK(sec(p.markers[0].at) == Catch::Approx(1.0));
    CHECK(sec(p.markers[1].at) == Catch::Approx(9.0));
    CHECK(sec(p.duration()) == Catch::Approx(12.0));
    bus.undo();
    CHECK(p.tracks[0].clips.size() == 1);
    CHECK(sec(p.duration()) == Catch::Approx(10.0));
    CHECK(!failure(bus, "timeline.insert", {{"at", 10.0}, {"duration", 1.0}}).empty());
}

TEST_CASE("a freeze frame holds a video's picture and puts the same time in on every track", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto v = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 10.0}, {"audio", true}})["id"].get<std::string>();
    const auto s = bus.execute("media.add", {{"path", "voice.wav"}, {"duration", 10.0}, {"audio", true}, {"video", false}})["id"].get<std::string>();
    const auto screen = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const auto voice = bus.execute("track.add", {{"name", "Voice"}, {"kind", "audio"}})["id"].get<std::string>();
    const auto c = bus.execute("clip.add", {{"track", screen}, {"media", v}, {"start", 1.0}, {"in", 2.0}, {"duration", 4.0}})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", screen}, {"media", v}, {"start", 6.0}, {"duration", 1.0}});
    bus.execute("clip.add", {{"track", voice}, {"media", s}, {"start", 0.0}, {"duration", 5.0}});
    bus.execute("marker.add", {{"at", 4.0}});

    const Json r = bus.execute("clip.freeze", {{"clip", c}, {"at", 3.0}, {"duration", 1.5}});
    CHECK(bus.undoLabel() == "Freeze frame");
    const auto& clips = p.tracks[0].clips;
    REQUIRE(clips.size() == 4);
    CHECK(clips[0].end() == 3'000'000);
    CHECK(clips[1].id == r["freeze"].get<std::string>());
    CHECK(clips[1].freeze);
    CHECK(clips[1].start == 3'000'000);
    CHECK(clips[1].duration == 1'500'000);
    CHECK(clips[1].in == 4'000'000); // the frame 2 s into the clip
    CHECK(clips[1].sourceAt(4'000'000) == 4'000'000);
    CHECK(clips[2].start == 4'500'000);
    CHECK(clips[2].in == 4'000'000);
    CHECK(clips[3].start == 7'500'000);
    // The voice is split around silence, not frozen.
    const auto& sound = p.tracks[1].clips;
    REQUIRE(sound.size() == 2);
    CHECK(sound[0].end() == 3'000'000);
    CHECK(sound[1].start == 4'500'000);
    CHECK(sound[1].in == 3'000'000);
    CHECK(p.markers[0].at == 5'500'000);

    // It saves, and has no speed.
    const Project back = Project::fromJson(p.toJson());
    CHECK(back.tracks[0].clips[1].freeze);
    CHECK_FALSE(back.tracks[0].clips[0].freeze);
    const std::string voiceClip = sound[0].id; // a refused command puts the project back, so no references past here
    CHECK(failure(bus, "clip.set-speed", {{"clip", r["freeze"]}, {"speed", 2.0}}).find("freeze frame") != std::string::npos);
    CHECK(failure(bus, "clip.freeze", {{"clip", voiceClip}, {"at", 1.0}}).find("no picture") != std::string::npos);
    CHECK(failure(bus, "clip.freeze", {{"clip", c}, {"at", 0.5}}).find("inside the clip") != std::string::npos);

    bus.undo();
    CHECK(p.tracks[0].clips.size() == 2);
    CHECK(p.tracks[1].clips.size() == 1);
    CHECK(p.markers[0].at == 4'000'000);
}

TEST_CASE("a blur is an annotation with a rectangle and a block size", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto video = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 0.0}});
    const Json b = bus.execute("annotation.add", {{"kind", "blur"}, {"start", 1.0}, {"params", {{"x", 100.0}, {"y", 50.0}, {"w", 300.0}, {"h", 80.0}, {"block", 16.0}}}});
    CHECK(b["plugin"] == "blur");
    CHECK(b["params"]["block"] == 16.0);
    CHECK(failure(bus, "annotation.add", {{"kind", "blur"}, {"start", 0.0}, {"params", {{"text", "x"}}}}).find("no \"text\"") != std::string::npos);
}

TEST_CASE("a duplicate copies the clip after it, or where asked, and refuses to overlap", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const auto c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 1.0}, {"in", 2.0}, {"duration", 3.0}})["id"].get<std::string>();
    bus.execute("clip.set-audio", {{"clip", c}, {"volume", 0.5}});

    const Json copy = bus.execute("clip.duplicate", {{"clip", c}});
    REQUIRE(p.tracks[0].clips.size() == 2);
    const Clip& d = p.tracks[0].clips[1];
    CHECK(copy["id"] == d.id);
    CHECK(d.id != c);
    CHECK(d.start == 4'000'000); // right after the original
    CHECK(d.in == 2'000'000);
    CHECK(d.duration == 3'000'000);
    CHECK(d.volume == Catch::Approx(0.5));

    CHECK(failure(bus, "clip.duplicate", {{"clip", c}, {"start", 2.0}}).find("overlap") != std::string::npos);
    bus.execute("clip.duplicate", {{"clip", c}, {"start", 20.0}});
    CHECK(p.tracks[0].clips.size() == 3);
    CHECK(p.duration() == 23'000'000);
}

TEST_CASE("a clip from clip.get pastes back after it is deleted, with a new id and all it had", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const auto c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 1.0}, {"in", 2.0}, {"duration", 3.0}})["id"].get<std::string>();
    bus.execute("clip.set-audio", {{"clip", c}, {"volume", 0.5}});
    const std::size_t steps = bus.undoCount();

    const Json got = bus.execute("clip.get", {{"clip", c}});
    CHECK(got["track"] == t);
    CHECK(got["clip"]["id"] == c);
    CHECK(bus.undoCount() == steps); // a query is not a step

    bus.execute("clip.delete", {{"clip", c}});
    CHECK(p.tracks[0].clips.empty());
    const Json pasted = bus.execute("clip.paste", {{"clip", got["clip"]}, {"track", t}, {"start", 6.0}});
    CHECK(bus.undoLabel() == "Paste clip");
    REQUIRE(p.tracks[0].clips.size() == 1);
    const Clip& d = p.tracks[0].clips[0];
    CHECK(pasted["id"] == d.id);
    CHECK(d.id != c);
    CHECK(d.start == 6'000'000);
    CHECK(d.in == 2'000'000);
    CHECK(d.duration == 3'000'000);
    CHECK(d.volume == Catch::Approx(0.5));

    // Without a start it goes back where it was; on top of another clip it is refused.
    bus.execute("clip.paste", {{"clip", got["clip"]}, {"track", t}});
    CHECK(p.tracks[0].clips[0].start == 1'000'000);
    CHECK(failure(bus, "clip.paste", {{"clip", got["clip"]}, {"track", t}, {"start", 7.0}}).find("overlap") != std::string::npos);
    CHECK(failure(bus, "clip.paste", {{"clip", Json{{"id", "x"}}}, {"track", t}}).find("not a clip") != std::string::npos);
    bus.undo();
    CHECK(p.tracks[0].clips.size() == 1);
}

TEST_CASE("closing a track's gaps moves its clips up against each other, and nothing else", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "a.mkv"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const auto u = bus.execute("track.add", {{"name", "Webcam"}})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 1.0}, {"duration", 2.0}}); // 1 to 3
    bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 5.0}, {"duration", 1.0}}); // 5 to 6
    bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 6.0}, {"duration", 1.0}}); // 6 to 7, touching
    bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 9.5}, {"duration", 0.5}}); // 9.5 to 10
    bus.execute("clip.add", {{"track", u}, {"media", m}, {"start", 4.0}, {"duration", 1.0}});

    const Json r = bus.execute("track.close-gaps", {{"track", t}});
    CHECK(r["moved"] == 3);
    CHECK(r["closed"].get<double>() == Catch::Approx(4.5));
    CHECK(bus.undoLabel() == "Close gaps");
    const auto& clips = p.tracks[0].clips;
    REQUIRE(clips.size() == 4);
    CHECK(clips[0].start == 1'000'000);
    CHECK(clips[1].start == 3'000'000);
    CHECK(clips[2].start == 4'000'000);
    CHECK(clips[3].start == 5'000'000);
    CHECK(p.tracks[1].clips[0].start == 4'000'000);
    CHECK(failure(bus, "track.close-gaps", {{"track", t}}).find("no gaps") != std::string::npos);

    bus.undo();
    CHECK(p.tracks[0].clips[3].start == 9'500'000);
}

TEST_CASE("a track can be moved to the front or back and deleted with its clips, undoably", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "a.mkv"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto a = bus.execute("track.add", {{"name", "A"}})["id"].get<std::string>();
    const auto b = bus.execute("track.add", {{"name", "B"}})["id"].get<std::string>();
    const auto c = bus.execute("track.add", {{"name", "C"}})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", b}, {"media", m}, {"start", 0.0}});

    bus.execute("track.move", {{"track", a}, {"by", 1}});
    CHECK(bus.undoLabel() == "Move track");
    CHECK(p.tracks[0].id == b);
    CHECK(p.tracks[1].id == a);
    bus.execute("track.move", {{"track", c}, {"to", 0}});
    CHECK(p.tracks[0].id == c);
    CHECK(p.tracks[2].id == a);
    CHECK(failure(bus, "track.move", {{"track", c}, {"by", -1}}).find("already there") != std::string::npos);
    CHECK(failure(bus, "track.move", {{"track", c}}).find("either") != std::string::npos);
    bus.undo();
    CHECK(p.tracks[2].id == c);

    const Json r = bus.execute("track.delete", {{"track", b}});
    CHECK(r["clipsDeleted"] == 1);
    CHECK(bus.undoLabel() == "Delete track");
    REQUIRE(p.tracks.size() == 2);
    CHECK(p.tracks[0].id == a);
    bus.undo();
    REQUIRE(p.tracks.size() == 3);
    CHECK(p.tracks[0].id == b);
    CHECK(p.tracks[0].clips.size() == 1);
    CHECK(failure(bus, "track.delete", {{"track", "t99"}}).find("no track") != std::string::npos);
}

TEST_CASE("the canvas sets the frame's size and its part of the canvas, saved and undoable", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    CHECK(p.canvas.isDefault());
    CHECK(p.canvas.frame().w == kCanvasWidth);
    CHECK_FALSE(p.toJson().contains("canvas"));

    // Vertical: the middle 607.5 x 1080 of the canvas.
    const Json r = bus.execute("project.set-canvas", {{"width", 1080}, {"height", 1920}});
    CHECK(r["frame"]["width"].get<double>() == Catch::Approx(607.5));
    CHECK(r["frame"]["x"].get<double>() == Catch::Approx((1920 - 607.5) / 2));
    CHECK(r["frame"]["height"].get<double>() == 1080);
    // Focus moves it, kept on the canvas.
    bus.execute("project.set-canvas", {{"focusX", 0.0}});
    CHECK(p.canvas.frame().x == 0);
    CHECK(p.canvas.width == 1080);
    // Wider than 16:9 cuts the top and bottom instead; the same shape larger is the whole canvas.
    Canvas wide;
    wide.width = 2560;
    wide.height = 1080;
    CHECK(wide.frame().w == kCanvasWidth);
    CHECK(wide.frame().h == Catch::Approx(810));
    Canvas uhd;
    uhd.width = 3840;
    uhd.height = 2160;
    CHECK(uhd.frame().w == kCanvasWidth);
    CHECK(uhd.frame().h == kCanvasHeight);

    const Project back = Project::fromJson(p.toJson());
    CHECK(back.canvas.width == 1080);
    CHECK(back.canvas.height == 1920);
    CHECK(back.canvas.focusX == 0);
    bus.undo();
    bus.undo();
    CHECK(p.canvas.isDefault());
}

TEST_CASE("filter clips run a list of filters over a scope, on their own tracks", "[core][timeline][filters]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 20.0}})["id"].get<std::string>();
    const auto video = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    bus.execute("clip.add", {{"track", video}, {"media", m}, {"start", 0.0}, {"duration", 20.0}});

    const Json types = bus.execute("filter.types", Json::object());
    CHECK(types["filters"].size() >= 40);
    CHECK(types["presets"].size() >= 40);

    // A preset fills in the scope, the filters (every param given) and the name.
    const Json c = bus.execute("filter.add", {{"start", 2.0}, {"preset", "Retro TV"}});
    CHECK(c["plugin"] == "filter");
    CHECK(c["params"]["name"] == "Retro TV");
    REQUIRE(!c["params"]["filters"].empty());
    for (const auto& f : c["params"]["filters"]) CHECK(f.contains("mix"));
    const std::string id = c["id"].get<std::string>();
    // Found again each time: undo puts back a copy of the tracks, so an iterator kept from before goes stale.
    const auto filterTrack = [&p]() -> const Track* {
        const auto it = std::find_if(p.tracks.begin(), p.tracks.end(), [](const Track& t) { return t.kind == "filter"; });
        return it == p.tracks.end() ? nullptr : &*it;
    };
    REQUIRE(filterTrack() != nullptr);
    REQUIRE(filterTrack()->clips.size() == 1);
    CHECK(filterTrack()->clips[0].id == id);

    // Changing it replaces the list and keeps the scope unless given.
    const std::string scope = c["params"]["scope"].get<std::string>();
    const Json set = bus.execute("filter.set", {{"clip", id}, {"filters", Json::array({{{"type", "grayscale"}}})}, {"fade", 1.5}});
    REQUIRE(set["params"]["filters"].size() == 1);
    CHECK(set["params"]["filters"][0]["type"] == "grayscale");
    CHECK(set["params"]["scope"] == scope);
    CHECK(set["params"]["fade"] == Catch::Approx(1.5));
    bus.undo();
    REQUIRE(filterTrack() != nullptr);
    REQUIRE(filterTrack()->clips.size() == 1);
    CHECK(filterTrack()->clips[0].params.at("filters").size() == c["params"]["filters"].size());

    // Particles are filters too, with their own params.
    const Json snow = bus.execute("filter.add", {{"start", 0.0}, {"filters", Json::array({{{"type", "snowfall"}, {"amount", 0.9}}})}});
    CHECK(snow["params"]["filters"][0]["amount"] == Catch::Approx(0.9));
    CHECK(snow["params"]["filters"][0].contains("blend"));

    // Unknown filters, presets and wrong clips are refused.
    CHECK(failure(bus, "filter.add", {{"start", 0.0}, {"filters", Json::array({{{"type", "nope"}}})}}) != "ok");
    CHECK(failure(bus, "filter.add", {{"start", 0.0}, {"preset", "Nope"}}).find("no filter preset") != std::string::npos);
    const auto videoTrack = std::find_if(p.tracks.begin(), p.tracks.end(), [&](const Track& t) { return t.id == video; });
    const auto videoClip = videoTrack->clips[0].id;
    CHECK(failure(bus, "filter.set", {{"clip", videoClip}, {"fade", 1.0}}).find("not a filter clip") != std::string::npos);
    CHECK(failure(bus, "overlay.add", {{"plugin", "filter"}, {"start", 0.0}}) != "ok");
}

TEST_CASE("normalizeFilter fills in every param and clamps out-of-range values", "[core][filters]")
{
    const Json f = normalizeFilter({{"type", "blur"}, {"radius", 1e9}});
    const FilterType* t = findFilterType("blur");
    REQUIRE(t != nullptr);
    for (const auto& param : t->params) CHECK(f.contains(param.name));
    CHECK(f["mix"] == Catch::Approx(1.0));
    CHECK_THROWS_AS(normalizeFilter({{"type", "nope"}}), std::invalid_argument);
    CHECK_THROWS_AS(normalizeFilter(Json::array()), std::invalid_argument);
}

TEST_CASE("the history log keeps every step, undo and redo, and is saved with the project", "[core][timeline][history]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    bus.setStepObserver([&p](const std::string& kind, const std::string& label) { p.history.push_back({{"at", "t"}, {"kind", kind}, {"label", label}}); });
    bus.execute("marker.add", {{"at", 1.0}, {"label", "A"}});
    bus.undo();
    CHECK(p.markers.empty());
    bus.redo();
    REQUIRE(p.history.size() == 3); // undoing did not take the log back
    CHECK(p.history[0]["kind"] == "do");
    CHECK(p.history[1]["kind"] == "undo");
    CHECK(p.history[2]["kind"] == "redo");
    bus.beginGroup("Two markers");
    bus.execute("marker.add", {{"at", 2.0}});
    bus.execute("marker.add", {{"at", 3.0}});
    bus.endGroup();
    REQUIRE(p.history.size() == 4); // a group is one step
    CHECK(p.history[3]["label"] == "Two markers");
    const Project again = Project::fromJson(p.toJson());
    CHECK(again.history == p.history);
}

TEST_CASE("a picture's stretch and corner pulls are keyframed, and whole-clip changes keep an animation", "[core][timeline][motion]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 20.0}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const auto c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}, {"duration", 10.0}})["id"].get<std::string>();

    // Whole clip, no keyframes: one keyframe holds it for the whole clip.
    bus.execute("clip.set-keyframe", {{"clip", c}, {"at", 4.0}, {"mode", "clip"}, {"sx", 2.0}, {"corners", {0.1, 0, 0, 0, 0, 0, 0, -0.1}}});
    auto keys = keyframesOf(p.tracks[0].clips[0]);
    REQUIRE(keys.size() == 1);
    CHECK(keys[0].at == 0);
    CHECK(keys[0].motion.sx == Catch::Approx(2.0));
    CHECK(keys[0].motion.corners[7] == Catch::Approx(-0.1));

    // Two keyframes, then a whole-clip move: both move by the same amount.
    bus.execute("clip.set-keyframe", {{"clip", c}, {"at", 0.0}, {"mode", "keyframe"}, {"x", 0.0}});
    bus.execute("clip.set-keyframe", {{"clip", c}, {"at", 10.0}, {"mode", "keyframe"}, {"x", 100.0}});
    bus.execute("clip.set-keyframe", {{"clip", c}, {"at", 10.0}, {"mode", "clip"}, {"x", 150.0}});
    keys = keyframesOf(p.tracks[0].clips[0]);
    REQUIRE(keys.size() == 2);
    CHECK(keys[0].motion.x == Catch::Approx(50.0));
    CHECK(keys[1].motion.x == Catch::Approx(150.0));
    CHECK(bus.undoLabel() == "Transform clip");

    // Reset: one keyframe back to nothing, or the whole clip.
    bus.execute("clip.reset-motion", {{"clip", c}, {"mode", "keyframe"}, {"at", 10.0}});
    keys = keyframesOf(p.tracks[0].clips[0]);
    CHECK(keys[1].motion == Motion{});
    bus.execute("clip.reset-motion", {{"clip", c}});
    CHECK(keyframesOf(p.tracks[0].clips[0]).empty());
    CHECK(failure(bus, "clip.set-keyframe", {{"clip", c}, {"at", 1.0}, {"corners", {0.1, 0.2}}}).find("8 numbers") != std::string::npos);
}

TEST_CASE("a user shader filter keeps its code and picture as text", "[core][filters]")
{
    const Json f = normalizeFilter({{"type", "shader"}, {"code", "void mainImage(out vec4 o, in vec2 f) { o = vec4(1.0); }"}, {"p1", 2.0}});
    CHECK(f["code"].get<std::string>().find("mainImage") != std::string::npos);
    CHECK(f["image"] == "");
    CHECK(f["p1"] == 1.0);
    CHECK(f["color"] == "#ffffff");
    CHECK(normalizeFilter({{"type", "shader"}})["code"] == std::string(kDefaultUserShader));
    CHECK_THROWS_AS(normalizeFilter({{"type", "shader"}, {"code", 3}}), std::invalid_argument);
    CHECK_THROWS_AS(normalizeFilter({{"type", "shader"}, {"code", std::string(kMaxFilterText + 1, ' ')}}), std::invalid_argument);
    const Json h = normalizeFilter({{"type", "heightmap"}, {"image", "C:/maps/bumps.png"}});
    CHECK(h["image"] == "C:/maps/bumps.png");
    CHECK(h["tile"] == 1.0);
    const Json d = normalizeFilter({{"type", "depthblur"}, {"image", "C:/maps/depth.png"}, {"invert", 1}});
    CHECK(d["invert"] == 1.0);
    CHECK(d["focus"] == 0.8);
}

TEST_CASE("faces found in a clip are kept, and blended between samples", "[core][faces]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "talk.mp4"}, {"duration", 20.0}})["id"].get<std::string>();
    const auto t = bus.execute("track.add", {{"name", "Video"}})["id"].get<std::string>();
    const auto c = bus.execute("clip.add", {{"track", t}, {"media", m}, {"start", 0.0}, {"duration", 10.0}})["id"].get<std::string>();
    const Json a = Json::array({1.0, 0.4, 0.2, 0.2, 0.3, 0.45, 0.3, 0.55, 0.3, 0.47, 0.45, 0.53, 0.45});
    const Json b = Json::array({2.0, 0.5, 0.2, 0.2, 0.3, 0.55, 0.3, 0.65, 0.3, 0.57, 0.45, 0.63, 0.45});
    bus.execute("clip.set-faces", {{"clip", c}, {"faces", Json::array({a, b})}});
    const Json& params = p.tracks[0].clips[0].params;
    REQUIRE(params["faces"].size() == 2);
    auto mid = facesAt(params, 1.5);
    REQUIRE(mid.size() == 1);
    CHECK(mid[0][0] == Catch::Approx(0.45));
    CHECK(facesAt(params, 5.0).empty()); // too long after the last sample
    CHECK(facesAt(params, 0.8).size() == 1);
    CHECK(failure(bus, "clip.set-faces", {{"clip", c}, {"faces", Json::array({Json::array({1.0, 0.5})})}}).find("12 numbers") != std::string::npos);
    bus.undo();
    CHECK_FALSE(p.tracks[0].clips[0].params.contains("faces"));
}

TEST_CASE("linked clips move, trim, split and delete as one until unlinked", "[core][timeline][pin]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto screenMedia = bus.execute("media.add", {{"path", "take.mkv"}, {"duration", 10.0}, {"audio", true}, {"speakersApart", true}})["id"].get<std::string>();
    const auto speakersMedia = bus.execute("media.add", {{"path", "take speakers.mka"}, {"duration", 10.2}, {"video", false}, {"audio", true}})["id"].get<std::string>();
    const auto screenTrack = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const auto soundTrack = bus.execute("track.add", {{"name", "Speakers"}, {"kind", "audio"}})["id"].get<std::string>();
    const auto screen = bus.execute("clip.add", {{"track", screenTrack}, {"media", screenMedia}, {"start", 0.0}})["id"].get<std::string>();
    // The speakers' first sample came a little after the screen's.
    const auto speakers = bus.execute("clip.add", {{"track", soundTrack}, {"media", speakersMedia}, {"start", 0.05}, {"duration", 9.9}})["id"].get<std::string>();
    CHECK(p.media[0].speakersApart);
    CHECK(Project::fromJson(p.toJson()).media[0].speakersApart);

    bus.execute("clip.link", {{"clips", {screen, speakers}}});
    CHECK(bus.undoLabel() == "Link clips");
    const auto at = [&](const std::string& id) -> const Clip& {
        for (const auto& t : p.tracks)
            for (const auto& c : t.clips)
                if (c.id == id) return c;
        FAIL("no clip " << id);
        throw 0;
    };
    CHECK(at(screen).linked());
    CHECK(at(screen).link == at(speakers).link);

    // Moving either moves both, keeping the 50 ms between them.
    bus.execute("clip.move", {{"clip", screen}, {"start", 2.0}});
    CHECK(at(screen).start == 2'000'000);
    CHECK(at(speakers).start == 2'050'000);
    bus.execute("clip.move", {{"clip", speakers}, {"start", 1.05}});
    CHECK(at(screen).start == 1'000'000);
    // One that would go before 0 is refused, and nothing moves.
    CHECK(failure(bus, "clip.move", {{"clip", speakers}, {"start", 0.0}}).find("before 0") != std::string::npos);
    CHECK(at(screen).start == 1'000'000);

    // Trimming the start of one trims the other by as much, in step.
    bus.execute("clip.trim", {{"clip", screen}, {"edge", "start"}, {"to", 2.0}});
    CHECK(at(screen).start == 2'000'000);
    CHECK(at(screen).in == 1'000'000);
    CHECK(at(speakers).start == 2'050'000);
    CHECK(at(speakers).in == 1'000'000);
    // The end moves by as much too (the speakers ended 50 ms before the screen).
    bus.execute("clip.trim", {{"clip", screen}, {"edge", "end"}, {"to", 8.0}});
    CHECK(at(screen).end() == 8'000'000);
    CHECK(at(speakers).end() == 7'950'000);

    // A split splits both; the right halves are pinned to each other, not to the left ones.
    const Json halves = bus.execute("clip.split", {{"clip", screen}, {"at", 5.0}});
    const std::string right = halves["right"].get<std::string>();
    REQUIRE(p.tracks[1].clips.size() == 2);
    const std::string soundRight = p.tracks[1].clips[1].id;
    CHECK(at(soundRight).start == 5'000'000);
    CHECK(at(soundRight).in == 3'950'000); // where the speakers were at 5 s
    CHECK(at(right).link == at(soundRight).link);
    CHECK(at(right).link != at(screen).link);
    CHECK(at(screen).link == at(speakers).link);

    // Unpinned, the speakers move alone; pinned again, they follow from where they are.
    bus.execute("clip.set-link", {{"clip", speakers}, {"linked", false}});
    CHECK(bus.undoLabel() == "Unlink clip");
    CHECK(!at(speakers).linked());
    bus.execute("clip.move", {{"clip", speakers}, {"start", 1.9}});
    CHECK(at(screen).start == 2'000'000);
    bus.execute("clip.move", {{"clip", screen}, {"start", 1.5}});
    CHECK(at(speakers).start == 1'900'000);
    CHECK(Project::fromJson(p.toJson()).toJson() == p.toJson()); // link and unlinked are saved
    bus.execute("clip.pin", {{"clip", speakers}, {"pinned", true}}); // the old name still links
    bus.execute("clip.move", {{"clip", screen}, {"start", 1.0}});
    CHECK(at(speakers).start == 1'400'000);
    CHECK(failure(bus, "clip.pin", {{"clip", speakers}, {"pinned", true}}).find("already") != std::string::npos);

    // Speed: the pinned media clip plays as fast.
    bus.execute("clip.set-speed", {{"clip", right}, {"speed", 2.0}});
    CHECK(at(soundRight).speed == 2.0);

    // Ripple delete takes both out and closes each track up.
    const std::size_t before = p.tracks[0].clips.size() + p.tracks[1].clips.size();
    bus.execute("clip.delete", {{"clip", screen}, {"ripple", true}});
    CHECK(p.tracks[0].clips.size() + p.tracks[1].clips.size() == before - 2);
    CHECK(at(soundRight).start - at(right).start == 0); // both were at 5 s, both moved back 3 s

    // A copy is pinned to nothing.
    const auto copy = bus.execute("clip.duplicate", {{"clip", right}})["id"].get<std::string>();
    CHECK(at(copy).link.empty());
}

TEST_CASE("cutting or putting in time keeps pinned halves apart", "[core][timeline][pin]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto m = bus.execute("media.add", {{"path", "take.mkv"}, {"duration", 10.0}, {"audio", true}})["id"].get<std::string>();
    const auto s = bus.execute("media.add", {{"path", "take speakers.mka"}, {"duration", 10.0}, {"video", false}, {"audio", true}})["id"].get<std::string>();
    const auto v = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const auto a = bus.execute("track.add", {{"name", "Speakers"}, {"kind", "audio"}})["id"].get<std::string>();
    const auto screen = bus.execute("clip.add", {{"track", v}, {"media", m}, {"start", 0.0}})["id"].get<std::string>();
    const auto sound = bus.execute("clip.add", {{"track", a}, {"media", s}, {"start", 0.0}})["id"].get<std::string>();
    bus.execute("clip.link", {{"clips", {screen, sound}}});
    bus.execute("timeline.cut", {{"from", 2.0}, {"to", 3.0}});
    REQUIRE(p.tracks[0].clips.size() == 2);
    REQUIRE(p.tracks[1].clips.size() == 2);
    CHECK(p.tracks[0].clips[0].link == p.tracks[1].clips[0].link);
    CHECK(p.tracks[0].clips[1].link == p.tracks[1].clips[1].link);
    CHECK(p.tracks[0].clips[0].link != p.tracks[0].clips[1].link);
    // Moving the right half leaves the left alone.
    bus.execute("clip.move", {{"clip", p.tracks[0].clips[1].id}, {"start", 4.0}});
    CHECK(p.tracks[0].clips[0].start == 0);
    CHECK(p.tracks[1].clips[1].start == 4'000'000);

    bus.execute("timeline.insert", {{"at", 1.0}, {"duration", 1.0}});
    REQUIRE(p.tracks[0].clips.size() == 3);
    CHECK(p.tracks[0].clips[1].link == p.tracks[1].clips[1].link);
    CHECK(p.tracks[0].clips[1].link != p.tracks[0].clips[0].link);
    // Closing the gaps on the screen track brings the pinned speakers along.
    bus.execute("track.close-gaps", {{"track", v}});
    for (std::size_t i = 0; i < 3; ++i) CHECK(p.tracks[0].clips[i].start == p.tracks[1].clips[i].start);
}

TEST_CASE("the teleprompter's settings are saved with the project and undo leaves them", "[core][timeline][teleprompter]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    CHECK(p.toJson().contains("teleprompter") == false);
    bus.execute("track.add", {{"name", "Screen"}});
    p.teleprompter = {{"x", 120}, {"y", 40}, {"mirror", true}, {"script", "Hello"}};
    bus.undo();
    CHECK(p.tracks.empty());
    CHECK(p.teleprompter["x"] == 120); // where the window was moved stays
    const Project back = Project::fromJson(p.toJson());
    CHECK(back.teleprompter == p.teleprompter);
}

TEST_CASE("the Editor tab's window size is saved with the project and undo leaves it", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    CHECK(p.toJson().contains("editorWindow") == false);
    bus.execute("track.add", {{"name", "Screen"}});
    p.editorWindow = {{"width", 1600}, {"height", 900}};
    bus.undo();
    CHECK(p.tracks.empty());
    CHECK(p.editorWindow["width"] == 1600);
    const Project back = Project::fromJson(p.toJson());
    CHECK(back.editorWindow == p.editorWindow);
}

TEST_CASE("clips pinned to the timeline keep their time; pinned on the canvas, their place", "[core][timeline][pin]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto media = bus.execute("media.add", {{"path", "a.mp4"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto track = bus.execute("track.add", {})["id"].get<std::string>();
    const auto first = bus.execute("clip.add", {{"track", track}, {"media", media}, {"start", 0.0}, {"duration", 2.0}})["id"].get<std::string>();
    const auto second = bus.execute("clip.add", {{"track", track}, {"media", media}, {"start", 4.0}, {"duration", 2.0}})["id"].get<std::string>();
    const auto at = [&](const std::string& id) -> const Clip& {
        for (const auto& t : p.tracks)
            for (const auto& c : t.clips)
                if (c.id == id) return c;
        FAIL("no clip " << id);
        return p.tracks[0].clips[0];
    };

    bus.execute("clip.pin", {{"clip", second}, {"timeline", true}});
    CHECK(bus.undoLabel() == "Pin clip to the timeline");
    CHECK(at(second).timePinned);
    CHECK(Project::fromJson(p.toJson()).toJson() == p.toJson());
    CHECK(failure(bus, "clip.move", {{"clip", second}, {"start", 5.0}}).find("pinned to the timeline") != std::string::npos);
    CHECK(failure(bus, "clip.trim", {{"clip", second}, {"edge", "start"}, {"to", 4.5}}).find("pinned") != std::string::npos);
    bus.execute("clip.trim", {{"clip", second}, {"edge", "end"}, {"to", 5.5}}); // its end may change: its time stays
    CHECK(failure(bus, "track.close-gaps", {{"track", track}}).find("pinned") != std::string::npos);
    CHECK(failure(bus, "timeline.insert", {{"at", 1.0}, {"duration", 1.0}}).find("pinned") != std::string::npos);
    CHECK(failure(bus, "clip.delete", {{"clip", first}, {"ripple", true}}).find("pinned") != std::string::npos);
    CHECK(at(second).start == 4'000'000);
    bus.execute("clip.pin", {{"clip", second}, {"timeline", false}});
    bus.execute("clip.move", {{"clip", second}, {"start", 5.0}});
    CHECK(at(second).start == 5'000'000);

    bus.execute("clip.pin", {{"clip", first}, {"canvas", true}});
    CHECK(at(first).canvasPinned);
    CHECK(failure(bus, "clip.set-keyframe", {{"clip", first}, {"at", 0.5}, {"x", 100.0}}).find("pinned on the canvas") != std::string::npos);
    bus.execute("clip.set-keyframe", {{"clip", first}, {"at", 0.5}, {"opacity", 0.5}}); // not where it is: allowed
    bus.execute("clip.pin", {{"clip", first}, {"canvas", false}});
    bus.execute("clip.set-keyframe", {{"clip", first}, {"at", 0.5}, {"x", 100.0}});
    CHECK(failure(bus, "clip.pin", {{"clip", first}}).find("timeline, canvas") != std::string::npos);
}

TEST_CASE("pictures keep their place on the canvas when tracks are added, moved or deleted", "[core][timeline]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto media = bus.execute("media.add", {{"path", "a.mp4"}, {"duration", 10.0}})["id"].get<std::string>();
    const auto screen = bus.execute("track.add", {})["id"].get<std::string>();
    const auto clip = bus.execute("clip.add", {{"track", screen}, {"media", media}, {"start", 0.0}})["id"].get<std::string>();
    CHECK(placementSlot(p.tracks[0].clips[0], 0) == 0);
    bus.execute("track.add", {{"kind", "audio"}, {"at", 0}}); // the screen is the second track now
    CHECK(p.tracks[1].clips[0].id == clip);
    CHECK(placementSlot(p.tracks[1].clips[0], 1) == 0); // still placed as the first: it fills the frame
    bus.undo();
    CHECK(placementSlot(p.tracks[0].clips[0], 0) == 0);

    // A clip sized up to fill the frame from a lower track (a tile) and then moved to the top track keeps
    // the tile's place, so it is not drawn three times too big.
    const auto top = bus.execute("track.add", {{"at", 0}})["id"].get<std::string>();
    const auto lower = p.tracks[1].id;
    const auto tile = bus.execute("clip.add", {{"track", lower}, {"media", media}, {"start", 20.0}})["id"].get<std::string>();
    bus.execute("clip.move", {{"clip", tile}, {"track", top}, {"start", 20.0}});
    for (const auto& c : p.tracks[0].clips)
        if (c.id == tile) CHECK(placementSlot(c, 0) == 1);
}

TEST_CASE("files recorded together are linked in the media", "[core][timeline][pin]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto screen = bus.execute("media.add", {{"path", "take.mkv"}, {"duration", 10.0}, {"audio", true}})["id"].get<std::string>();
    const auto speakers = bus.execute("media.add", {{"path", "take speakers.mka"}, {"duration", 9.9}, {"video", false}, {"audio", true}})["id"].get<std::string>();
    bus.execute("media.link", {{"media", {screen, speakers}}, {"offsets", {0.0, 0.05}}});
    CHECK(bus.undoLabel() == "Link media");
    CHECK(!p.media[0].link.empty());
    CHECK(p.media[0].link == p.media[1].link);
    CHECK(p.media[1].linkOffset == 50'000);
    CHECK(Project::fromJson(p.toJson()).toJson() == p.toJson());
    CHECK(failure(bus, "media.link", {{"media", {screen, speakers}}, {"offsets", {0.0}}}).find("one offset") != std::string::npos);
}

TEST_CASE("a part of the timeline folds into a group, plays as before, opens, closes and ungroups", "[core][timeline][group]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const auto screen = bus.execute("media.add", {{"path", "screen.mkv"}, {"duration", 20.0}, {"audio", true}})["id"].get<std::string>();
    const auto voice = bus.execute("media.add", {{"path", "voice.wav"}, {"duration", 20.0}, {"video", false}, {"audio", true}})["id"].get<std::string>();
    const auto v = bus.execute("track.add", {{"name", "Screen"}})["id"].get<std::string>();
    const auto a = bus.execute("track.add", {{"kind", "audio"}, {"name", "Voice"}})["id"].get<std::string>();
    const auto sc = bus.execute("clip.add", {{"track", v}, {"media", screen}, {"start", 0.0}, {"duration", 10.0}})["id"].get<std::string>();
    const auto vc = bus.execute("clip.add", {{"track", a}, {"media", voice}, {"start", 1.0}, {"duration", 8.0}})["id"].get<std::string>();
    bus.execute("clip.link", {{"clips", {sc, vc}}});
    const Project before = flattenGroups(p);
    CHECK_FALSE(hasGroups(p));

    // 2 s to 6 s of both tracks: each clip is split there, and the middles go into the group.
    const Json made = bus.execute("group.make", {{"from", 2.0}, {"to", 6.0}, {"name", "Demo"}});
    CHECK(made["track"] == v);
    CHECK(made["tracks"] == 2);
    CHECK(hasGroups(p));
    REQUIRE(p.tracks[0].clips.size() == 3); // before, the group, after
    const Clip& g = p.tracks[0].clips[1];
    CHECK(g.plugin == kGroupPlugin);
    CHECK(g.start == 2'000'000);
    CHECK(g.duration == 4'000'000);
    CHECK(g.params["name"] == "Demo");
    CHECK(p.tracks[1].clips.size() == 2);
    const auto inner = groupTracks(g);
    REQUIRE(inner.size() == 2);
    CHECK(inner[0].clips[0].start == 0);
    CHECK(inner[0].clips[0].in == 2'000'000);
    CHECK(inner[1].clips[0].in == 1'000'000); // the voice clip started at 1 s

    // Flattened, it plays as it did: the same pictures and sound at the same times.
    const Project flat = flattenGroups(p);
    const auto at = [](const Project& q, Micros t) {
        std::vector<std::pair<std::string, Micros>> shown; // media, source time
        for (const auto& tr : q.tracks)
            for (const auto& c : tr.clips)
                if (c.start <= t && t < c.end() && c.plugin.empty()) shown.emplace_back(c.media, c.sourceAt(t));
        std::sort(shown.begin(), shown.end());
        return shown;
    };
    for (const Micros t : {500'000, 1'500'000, 2'000'000, 3'250'000, 5'999'000, 6'000'000, 8'500'000, 9'900'000})
        CHECK(at(flat, t) == at(before, t));

    // Saved and loaded, it is the same group.
    CHECK(Project::fromJson(p.toJson()).toJson() == p.toJson());

    // Moved as one clip, its content goes along.
    bus.execute("clip.move", {{"clip", made["clip"]}, {"start", 12.0}});
    CHECK(at(flattenGroups(p), 13'000'000) == at(before, 3'000'000));

    // Opened: its content is laid out on tracks of its own, after the track it was on.
    const Json opened = bus.execute("group.open", {{"clip", made["clip"]}});
    REQUIRE(opened["tracks"].size() == 2);
    CHECK_FALSE(hasGroups(p));
    REQUIRE(p.openGroups.size() == 1);
    CHECK(p.tracks[1].id == opened["tracks"][0].get<std::string>());
    CHECK(p.tracks[1].clips[0].start == 12'000'000);
    // Edited inside: the voice part moves 1 s later, and the screen part pinned to it goes along.
    bus.execute("clip.move", {{"clip", p.tracks[2].clips[0].id}, {"start", 13.0}});
    CHECK(p.tracks[1].clips[0].start == 13'000'000);
    const Json closed = bus.execute("group.close", Json::object());
    CHECK(p.openGroups.empty());
    CHECK(closed["start"] == 13.0);
    CHECK(closed["duration"] == Catch::Approx(4.0));
    CHECK(p.tracks.size() == 2);
    CHECK(failure(bus, "group.close", Json::object()).find("no group is open") != std::string::npos);

    // Ungrouped: the clips go back on the tracks they came from.
    bus.execute("group.ungroup", {{"clip", closed["clip"]}});
    CHECK_FALSE(hasGroups(p));
    CHECK(p.tracks.size() == 2);
    CHECK(p.tracks[0].clips.size() == 3);
    CHECK(p.tracks[1].clips.size() == 3);

    // Undo goes back to before the group, one step at a time.
    for (int i = 0; i < 6; ++i) bus.undo();
    CHECK(p.toJson()["tracks"] == before.toJson()["tracks"]);

    // A filter track cannot be grouped; a split group's halves keep apart ids when flattened and opened.
    const auto f = bus.execute("track.add", {{"kind", "filter"}})["id"].get<std::string>();
    CHECK(failure(bus, "group.make", {{"from", 0.0}, {"to", 1.0}, {"tracks", {f}}}).find("filter") != std::string::npos);
    const Json g2 = bus.execute("group.make", {{"from", 0.0}, {"to", 4.0}});
    bus.execute("clip.split", {{"clip", g2["clip"]}, {"at", 2.0}});
    const Project flat2 = flattenGroups(p);
    std::vector<std::string> ids;
    for (const auto& tr : flat2.tracks)
        for (const auto& c : tr.clips) ids.push_back(c.id);
    std::sort(ids.begin(), ids.end());
    CHECK(std::adjacent_find(ids.begin(), ids.end()) == ids.end());
    // Media in a group is in use.
    CHECK(failure(bus, "media.remove", {{"media", voice}}).find("used") != std::string::npos);
}
