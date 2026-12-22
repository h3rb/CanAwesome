// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/core/CommandBus.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace canawesome::core {

// Times are whole microseconds in the model. Command params and results use seconds (a JSON number),
// which is what people and agents write; the bus rounds them to the nearest microsecond.
using Micros = std::int64_t;

// A file the project uses. Probing it (duration, streams) is the caller's job: core reads no media.
struct Media {
    std::string id;
    std::string path;
    Micros duration = 0;
    bool video = true;
    bool audio = false;
    // Empty for a file with pictures or sound, which clips play. Otherwise a file kept in the project's media
    // to use another way: "captions" (SubRip text), "font" (a font file for text) or "model" (a 3D model,
    // drawn by a model clip on an overlay track). No clip plays these.
    std::string kind;
    // A recording whose speakers (system audio) stream plays from a file of its own, on a track of its own:
    // this media's clips leave that stream out. Saved only when on.
    bool speakersApart = false;
    // Files recorded together (a recording, its speakers file, its webcams) share a link id: the media keeps
    // them together, and dropping one on the timeline brings the others, linked as they were recorded.
    // linkOffset: where this file starts after the take's start (negative: before). Saved only when set.
    std::string link = {};
    Micros linkOffset = 0;
};

// The kind a file is kept as, by its name: "captions", "font", "model", or "" (pictures and sound).
std::string mediaKindForPath(const std::string& path);

// A stretch of one media file placed on a track: [start, start + duration) on the timeline shows
// [in, in + duration × speed) of the media.
struct Clip {
    std::string id;
    std::string media;  // empty for a plugin clip
    Micros start = 0;
    Micros in = 0;      // media: where in the file; plugin: the animation time at start
    Micros duration = 0;
    // A plugin clip (a callout) draws shapes instead of media. It lives on an "overlay" track.
    std::string plugin;
    Json params = Json::object();
    // Sound: turned down while the clips not ducked are heard (music under a voice-over). Saved only when on.
    bool duck = false;
    // Sound: a gain (1 is as recorded, 0 silent, up to 4) and fades from silence at the start and to silence
    // at the end. Saved only when changed.
    double volume = 1.0;
    Micros fadeIn = 0;
    Micros fadeOut = 0;
    // Noise removal: 0 off, up to 1 (strongest). Saved only when on.
    double denoise = 0;
    // Voice clarity (rumble out, mud down, presence up): 0 off, up to 1. Saved only when on.
    double clarity = 0;
    // Sound effects from the audio editor's list, run in order on the clip's whole sound (after noise removal,
    // clarity and speed; before volume and fades): [{"id": "reverb", "params": {"mix": 30, ...}}, ...]. An
    // effect left out of params takes its default; an unknown id is skipped. Saved only when there are some.
    Json soundFx = Json::array();
    // Media clips: how fast the media plays, 2 being twice as fast (and half as long on the timeline).
    // Saved only when not 1.
    double speed = 1.0;
    // A freeze frame: shows the frame at `in` for its whole length, with no sound. Saved only when on.
    bool freeze = false;
    // Linked clips: the parts of one take (the screen, its speakers track, its webcams) share a link id. Moving,
    // trimming, splitting, deleting or changing the speed of one does the same to the others still linked, so
    // they stay in step. An unlinked clip keeps its link id (so it can be linked again) but acts alone. Saved
    // only when set.
    std::string link = {};
    bool unlinked = false;
    [[nodiscard]] bool linked() const { return !link.empty() && !unlinked; }
    // Pinned to the timeline: its place in time is kept. Nothing moves it or trims its start, by hand or by an
    // edit that shifts what follows (those are refused until it is unpinned). Pinned on the canvas: its place on
    // the picture is kept (moving it there is refused). Saved only when on.
    bool timePinned = false;
    bool canvasPinned = false;
    [[nodiscard]] Micros end() const { return start + duration; }
    // How much media `timeline` microseconds of this clip show.
    [[nodiscard]] Micros sourceSpan(Micros timeline) const
    {
        return freeze ? 0 : static_cast<Micros>(std::llround(static_cast<double>(timeline) * speed));
    }
    // The media time shown at timeline time t.
    [[nodiscard]] Micros sourceAt(Micros t) const { return in + sourceSpan(t - start); }
    // The end of the part of the media this clip shows.
    [[nodiscard]] Micros sourceEnd() const { return in + sourceSpan(duration); }
};

// Clips on a track never overlap and are kept sorted by start. Track 0 is drawn at the back.
struct Track {
    std::string id;
    // video, audio, overlay (plugin clips such as callouts, drawn above video), mouse (mouse clips: a
    // recording's cursor and clicks), zoom (zoom clips: the part of the canvas shown, for the whole picture),
    // caption, filter, or composite: the divider with no
    // clips. Tracks before the divider make the picture; filter tracks after it change the finished frame
    // (whole-screen fades and looks), and only filter tracks go there.
    std::string kind = "video";
    std::string name;
    bool hidden = false; // its pictures, callouts, captions or zooms are left out of the preview and the export
    bool muted = false;  // its clips' sound is left out
    bool collapsed = false; // drawn as a thin strip on the timeline; nothing else changes
    // A filter track for the whole picture: the one filters go on when none is named. It stays over every track
    // that makes the picture (new tracks go in under it), so its filters change everything. Saved only when on.
    bool whole = false;
    std::vector<Clip> clips;
};

// A group: a part of the timeline folded into one element. It is a clip with plugin "group" on a video, audio or
// overlay track, and it holds tracks of its own (params.tracks, in the project file's form, their times counted
// from the group's own 0; params.name names it). Like a media clip, its `in` is where in that content its start
// is, so a trimmed or split group shows part of what it holds. group.open lays its tracks out on the timeline to
// work inside it, group.close folds them back in, and group.ungroup lays them out for good.
inline constexpr const char* kGroupPlugin = "group";
// The kinds of track a group holds, and the kinds it can sit on.
[[nodiscard]] inline bool groupTrackKind(const std::string& kind)
{
    return kind == "video" || kind == "audio" || kind == "overlay";
}

// Mouse actions: the cursor, clicks and right clicks a recording saved beside its video (<video>.input.jsonl),
// drawn by the editor as a clip of their own on a "mouse" track. A mouse clip has plugin "mouse" and the
// recording as its media, and times it as a media clip does (in, speed, freeze), so it shows the same moments
// as the screen clip it was recorded with. The two are linked: moving, trimming, splitting, deleting or
// changing the speed of one does the same to the other. On the canvas it follows its screen clip wherever that
// is placed, moved, scaled, turned or cropped, linked or not (mouseHosts). Its params say how it is drawn
// (core::CursorStyle). The screen clip keeps "mouseTrack": true once its mouse actions have a clip, so a mouse
// clip deleted on purpose does not come back.
inline constexpr const char* kMousePlugin = "mouse";
// Clips that play their media's time: media clips and mouse clips.
[[nodiscard]] inline bool mediaTimed(const Clip& c)
{
    return c.plugin.empty() || c.plugin == kMousePlugin;
}
// The file beside a recording that holds its cursor and clicks.
[[nodiscard]] inline std::string inputLogPath(const std::string& mediaPath)
{
    return mediaPath + ".input.jsonl";
}
// Whether a recording with pictures saved its cursor and clicks beside it.
[[nodiscard]] bool hasInputLog(const Media& m);

// A named point in time on the timeline ("Intro", "Demo"), to jump to and to export as chapters.
struct Marker {
    std::string id;
    Micros at = 0;
    std::string label;
};

// Canvas units: everything is placed on a 1920x1080 canvas whatever the output size (clips, callouts, zooms).
inline constexpr double kCanvasWidth = 1920;
inline constexpr double kCanvasHeight = 1080;

// The project's frame: the size it exports at, and so the part of the canvas that is the picture. A frame of
// another shape than 16:9 is the part of the canvas that shape covers when it fills it (render::stageRect
// with Framing::Fill), placed by focusX/Y (0..1: the middle by default). The rest of the canvas is the
// pasteboard: it can hold things, but they are not exported.
struct Canvas {
    int width = 1920;
    int height = 1080;
    double focusX = 0.5;
    double focusY = 0.5;
    struct Rect {
        double x = 0, y = 0, w = kCanvasWidth, h = kCanvasHeight;
    };
    // The frame's part of the canvas, in canvas units.
    [[nodiscard]] Rect frame() const
    {
        const double aspect = static_cast<double>(width) / std::max(1, height);
        Rect r;
        if (aspect >= kCanvasWidth / kCanvasHeight) r.h = kCanvasWidth / aspect;
        else r.w = kCanvasHeight * aspect;
        r.x = std::clamp(focusX * kCanvasWidth - r.w / 2, 0.0, kCanvasWidth - r.w);
        r.y = std::clamp(focusY * kCanvasHeight - r.h / 2, 0.0, kCanvasHeight - r.h);
        return r;
    }
    [[nodiscard]] bool isDefault() const { return width == 1920 && height == 1080 && focusX == 0.5 && focusY == 0.5; }
};

struct Project {
    std::vector<Media> media;
    std::vector<Track> tracks;
    int nextId = 1; // ids are "m1", "t2", "c3": unique in the project, never reused
    Json look = Json::object(); // padding, radius, shadow, background (core/Look.hpp); empty: full frame
    // The window's size on the Editor tab for this project ({width, height}), as the app keeps it. Not an edit:
    // no undo step. Empty: the app's own choice.
    Json editorWindow = Json::object();
    std::vector<Marker> markers; // in time order
    Canvas canvas;
    // The teleprompter's window and script for this project (where it sits, its display, script, speed, size,
    // mirroring), as the app keeps them. Not an edit: no undo step. Empty: the app's preferred ones.
    Json teleprompter = Json::object();
    // What was done to the project, oldest first: [{at (ISO 8601 time), kind ("do", "undo" or "redo"), label, and
    // agent: the name of the agent that did it, when one did}].
    // Saved with it; undo never takes entries back out (an undo is an entry of its own).
    Json history = Json::array();
    static constexpr std::size_t kMaxHistory = 5000;
    // The groups open for editing, outermost first: [{clip (the group clip as it was, its tracks left out),
    // track (the id of the track it was on), tracks (the ids of the tracks its content was laid out on)}].
    // group.close folds the last one back. Saved only when one is open.
    Json openGroups = Json::array();

    [[nodiscard]] Micros duration() const; // end of the last clip
    [[nodiscard]] const Media* findMedia(const std::string& id) const;
    // The index of the composite divider, or the number of tracks when there is none.
    [[nodiscard]] std::size_t compositeIndex() const;
    // Where a new track that makes the picture goes in: under the whole-picture filter tracks (and the zoom and
    // caption tracks among and over them), before the divider.
    [[nodiscard]] std::size_t pictureTop() const;
    [[nodiscard]] Json toJson() const;
    // Throws std::invalid_argument on a malformed or inconsistent project (overlaps, unknown media).
    static Project fromJson(const Json& j);
};

// Where a video clip's picture is placed before its motion (render::placeTrack): its track's index when it was
// put there. Adding, moving or deleting tracks, or moving the clip to another track, keeps it (params "slot"),
// so the pictures stay where they are on the canvas while the timeline is rearranged.
[[nodiscard]] inline std::size_t placementSlot(const Clip& c, std::size_t trackIndex)
{
    if (c.params.is_object()) {
        const auto it = c.params.find("slot");
        if (it != c.params.end() && it->is_number_integer() && it->get<std::int64_t>() >= 0) return it->get<std::size_t>();
    }
    return trackIndex;
}
// Filters attached to a video clip (filter.attach): kept in the clip's params as "attached", each
// {id, start (seconds from the clip's start), duration, params: a filter clip's scope, filters, fade, name}. They
// move, trim and split with the clip and run only on its track ("layer"), from where they start for as long as
// they last: past the clip's end they go on over whatever follows it on that track, and do nothing over a gap.
struct AttachedFilter {
    std::string id;
    std::string host;       // the clip it is attached to
    std::size_t track = 0;  // the host's track
    Micros start = 0;       // on the timeline
    Micros duration = 0;
    Json params;            // scope "layer", and "target": the host's track index
};
// Every attached filter in the project, on the timeline, cut off at the project's end.
std::vector<AttachedFilter> attachedFilters(const Project& p);

// The shortest clip a trim or split may leave.
constexpr Micros kMinClip = 1000;
// The slowest and fastest a media clip plays (clip.set-speed).
constexpr double kMinSpeed = 0.25;
constexpr double kMaxSpeed = 16.0;

// Whether any track holds a group clip.
[[nodiscard]] bool hasGroups(const Project& p);
// The project as it plays: each group clip replaced by the part of its tracks it shows, laid out where it shows
// them, in front of the track the group is on (and behind the next one). Hiding or muting that track hides or
// mutes them. Groups in groups are laid out too. A clip id shown twice (two halves of a split group) gets a
// suffix the second time. A project with no groups comes back as it is.
[[nodiscard]] Project flattenGroups(const Project& p);
// The tracks held by group clip `c` (empty for any other clip). Throws std::invalid_argument when malformed.
[[nodiscard]] std::vector<Track> groupTracks(const Clip& c);

// The video clips whose picture mouse clip `mouse` follows, best first: those showing its recording that were
// recorded with it (its link, linked now or not), then any others showing its recording. Draw it over the first
// of them on screen at the moment; when none is, over the first, as it is placed at its nearest moment.
[[nodiscard]] std::vector<std::string> mouseHosts(const Project& p, const Clip& mouse);
// Gives video clip `clipId` a mouse clip for its recording's cursor and clicks, linked with it, on a mouse track
// just above its own (a new one when that has no room), moving the clip's cursor settings to it. Nothing (""),
// when the recording saved no cursor or the clip already had one made (unless `again`). Returns the new id.
std::string addMouseClip(Project& p, const std::string& clipId, bool again = false);
// addMouseClip for every video clip that never had one: how projects from before mouse tracks get theirs.
// Returns how many were made.
int addMissingMouseClips(Project& p);

// Registers the timeline commands on `bus`, all acting on `project` (which must outlive the bus):
// media.add, track.add, clip.add, clip.move, clip.trim, clip.split, clip.delete, and the query project.get.
// Each change is one undo step that restores the project as it was.
void addTimelineCommands(CommandBus& bus, Project& project);

} // namespace canawesome::core
