// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/Timeline.hpp"
#include <initializer_list>
#include "canawesome/core/Formats.hpp"
#include "canawesome/core/Look.hpp"

#include "canawesome/core/Captions.hpp"
#include "canawesome/core/Crop.hpp"
#include "canawesome/core/Cursor.hpp"
#include "canawesome/core/Faces.hpp"
#include "canawesome/core/Filters.hpp"
#include "canawesome/core/Keyframes.hpp"
#include "canawesome/core/Transitions.hpp"
#include "canawesome/core/Zoom.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <optional>
#include <stdexcept>

namespace canawesome::core {

namespace {

Micros toMicros(const Json& seconds)
{
    return static_cast<Micros>(std::llround(seconds.get<double>() * 1e6));
}

double toSeconds(Micros us)
{
    return static_cast<double>(us) / 1e6;
}

// A refusal for something the schema cannot see (no such clip, an overlap): the bus reports it as failed.
[[noreturn]] void refuse(const std::string& why)
{
    throw std::runtime_error(why);
}

Track& trackById(Project& p, const std::string& id)
{
    for (auto& t : p.tracks)
        if (t.id == id) return t;
    refuse("no track " + id);
}

struct ClipRef {
    Track* track;
    std::size_t index;
    Clip& clip() const { return track->clips[index]; }
};

ClipRef clipById(Project& p, const std::string& id)
{
    for (auto& t : p.tracks)
        for (std::size_t i = 0; i < t.clips.size(); ++i)
            if (t.clips[i].id == id) return {&t, i};
    refuse("no clip " + id);
}

const Media& mediaFor(const Project& p, const Clip& c)
{
    const Media* m = p.findMedia(c.media);
    if (m == nullptr) refuse("no media " + c.media);
    return *m;
}

// Puts `c` on `t` in start order, refusing an overlap with any other clip there.
void place(Track& t, Clip c)
{
    if (c.start < 0) refuse("a clip cannot start before 0 s");
    const bool zoom = c.plugin == "zoom";
    const bool caption = c.plugin == "caption";
    const bool filter = c.plugin == "filter";
    const bool group = c.plugin == kGroupPlugin;
    const bool mouse = c.plugin == kMousePlugin;
    const bool plugin = !c.plugin.empty() && !zoom && !caption && !filter && !group && !mouse;
    if (mouse && t.kind != "mouse") refuse("mouse actions go on a mouse track, not " + t.id);
    if (!mouse && t.kind == "mouse") refuse(t.id + " is a mouse track: only a recording's mouse actions go there");
    if (group && !groupTrackKind(t.kind)) refuse("a group goes on a video, sound or callout track, not " + t.id);
    if (filter && t.kind != "filter") refuse("a filter goes on a filter track, not " + t.id);
    if (!filter && t.kind == "filter") refuse(t.id + " is a filter track: only filters go there");
    if (zoom && t.kind != "zoom") refuse("a zoom goes on the zoom track, not " + t.id);
    if (!zoom && t.kind == "zoom") refuse(t.id + " is the zoom track: only zooms go there");
    if (caption && t.kind != "caption") refuse("a caption goes on the caption track, not " + t.id);
    if (!caption && t.kind == "caption") refuse(t.id + " is the caption track: only captions go there");
    if (plugin && t.kind != "overlay") refuse("a " + c.plugin + " goes on an overlay track, not " + t.id);
    if (!plugin && !zoom && !caption && !filter && !group && !mouse && t.kind == "overlay") refuse(t.id + " is an overlay track: only callouts go there");
    if (t.kind == "composite") refuse(t.id + " is the composite divider: it holds no clips");
    for (const auto& other : t.clips) {
        if (other.id != c.id && c.start < other.end() && other.start < c.end()) {
            refuse("clip would overlap " + other.id + " on " + t.id + " (" + std::to_string(toSeconds(other.start)) + " s to " +
                   std::to_string(toSeconds(other.end())) + " s)");
        }
    }
    const auto at = std::lower_bound(t.clips.begin(), t.clips.end(), c.start, [](const Clip& a, Micros s) { return a.start < s; });
    t.clips.insert(at, std::move(c));
}

std::string newId(Project& p, char prefix)
{
    return std::string(1, prefix) + std::to_string(p.nextId++);
}

Json soundFxFromJson(const Json& list)
{
    Json out = Json::array();
    if (!list.is_array()) return out;
    for (const Json& e : list) {
        if (!e.is_object() || !e.contains("id") || !e["id"].is_string() || e["id"].get<std::string>().empty()) continue;
        Json params = Json::object();
        if (e.contains("params") && e["params"].is_object()) {
            for (const auto& [k, v] : e["params"].items()) {
                if (v.is_number()) params[k] = v.get<double>();
                else if (v.is_boolean()) params[k] = v.get<bool>() ? 1.0 : 0.0;
            }
        }
        Json one = {{"id", e["id"]}, {"params", params}};
        if (e.value("off", false)) one["off"] = true;
        out.push_back(std::move(one));
    }
    return out;
}

Json clipJson(const Clip& c)
{
    Json j = {{"id", c.id}, {"media", c.media}, {"start", toSeconds(c.start)}, {"in", toSeconds(c.in)}, {"duration", toSeconds(c.duration)}};
    if (!c.plugin.empty()) j["plugin"] = c.plugin;
    // A plugin's params, or a recording's cursor settings (clip.set-cursor).
    if (!c.plugin.empty() || (c.params.is_object() && !c.params.empty())) j["params"] = c.params;
    if (c.volume != 1.0) j["volume"] = c.volume;
    if (c.duck) j["duck"] = true;
    if (c.fadeIn != 0) j["fadeIn"] = toSeconds(c.fadeIn);
    if (c.fadeOut != 0) j["fadeOut"] = toSeconds(c.fadeOut);
    if (c.denoise != 0) j["denoise"] = c.denoise;
    if (c.clarity != 0) j["clarity"] = c.clarity;
    if (c.soundFx.is_array() && !c.soundFx.empty()) j["soundFx"] = c.soundFx;
    if (c.speed != 1.0) j["speed"] = c.speed;
    if (c.freeze) j["freeze"] = true;
    if (!c.link.empty()) j["link"] = c.link;
    if (c.unlinked) j["unlinked"] = true;
    if (c.timePinned) j["timePinned"] = true;
    if (c.canvasPinned) j["canvasPinned"] = true;
    return j;
}

// A clip from clipJson's form (a saved project, or clip.get). Throws on a missing field.
Clip clipFromJson(const Json& c)
{
    Clip clip;
    clip.id = c.at("id").get<std::string>();
    clip.media = c.value("media", std::string());
    clip.start = toMicros(c.at("start"));
    clip.in = toMicros(c.at("in"));
    clip.duration = toMicros(c.at("duration"));
    clip.plugin = c.value("plugin", std::string());
    clip.params = c.value("params", Json::object());
    clip.volume = c.value("volume", 1.0);
    clip.duck = c.value("duck", false);
    if (c.contains("fadeIn")) clip.fadeIn = toMicros(c.at("fadeIn"));
    if (c.contains("fadeOut")) clip.fadeOut = toMicros(c.at("fadeOut"));
    clip.denoise = std::clamp(c.value("denoise", 0.0), 0.0, 1.0);
    clip.clarity = std::clamp(c.value("clarity", 0.0), 0.0, 1.0);
    clip.soundFx = soundFxFromJson(c.value("soundFx", Json::array()));
    clip.speed = std::clamp(c.value("speed", 1.0), kMinSpeed, kMaxSpeed);
    clip.freeze = mediaTimed(clip) && c.value("freeze", false);
    clip.link = c.value("link", std::string());
    // "unpinned" is what projects saved before clips were linked rather than pinned together call it.
    clip.unlinked = !clip.link.empty() && (c.value("unlinked", false) || c.value("unpinned", false));
    clip.timePinned = c.value("timePinned", false);
    clip.canvasPinned = c.value("canvasPinned", false);
    return clip;
}

// The filters attached to a clip (Timeline.hpp: AttachedFilter), as its params keep them.
bool hasAttached(const Clip& c)
{
    return c.params.is_object() && c.params.contains("attached") && c.params["attached"].is_array() && !c.params["attached"].empty();
}

Json& attachedOf(Clip& c)
{
    if (!c.params.is_object()) c.params = Json::object();
    if (!c.params.contains("attached") || !c.params["attached"].is_array()) c.params["attached"] = Json::array();
    return c.params["attached"];
}

// Leaves no empty list behind.
void tidyAttached(Clip& c)
{
    if (c.params.is_object() && c.params.contains("attached") && (!c.params["attached"].is_array() || c.params["attached"].empty()))
        c.params.erase("attached");
}

Micros attachedStart(const Json& e) { return toMicros(e.at("start")); }
Micros attachedDuration(const Json& e) { return toMicros(e.at("duration")); }

void setAttachedTimes(Json& e, Micros start, Micros duration)
{
    e["start"] = toSeconds(start);
    e["duration"] = toSeconds(duration);
}

// A clip cut in two (a split, time put in or cut out): the left part keeps the filters that start before `leftEnd`
// (from the clip's start), the right part, which shows the clip from `rightFrom` on, gets the rest, cut where they
// started before it. Either may be null: those filters go.
void divideAttached(const Clip& whole, Clip* left, Clip* right, Micros leftEnd, Micros rightFrom)
{
    if (!hasAttached(whole)) return;
    Json l = Json::array(), r = Json::array();
    for (Json e : whole.params["attached"]) {
        const Micros start = attachedStart(e), duration = attachedDuration(e);
        if (start < leftEnd) {
            l.push_back(std::move(e));
            continue;
        }
        const Micros lost = std::max<Micros>(0, rightFrom - start);
        if (duration - lost < kMinClip) continue;
        setAttachedTimes(e, std::max<Micros>(0, start - rightFrom), duration - lost);
        r.push_back(std::move(e));
    }
    if (left != nullptr) {
        attachedOf(*left) = std::move(l);
        tidyAttached(*left);
    }
    if (right != nullptr) {
        attachedOf(*right) = std::move(r);
        tidyAttached(*right);
    }
}

// The clip's start moved by `shift` with its end kept (a start trim): its filters stay where they are on the
// timeline, cut where they would start before it.
void keepAttachedInPlace(Clip& c, Micros shift)
{
    if (!hasAttached(c) || shift == 0) return;
    Json kept = Json::array();
    for (Json e : c.params["attached"]) {
        Micros start = attachedStart(e) - shift, duration = attachedDuration(e);
        if (start < 0) {
            duration += start;
            start = 0;
        }
        if (duration < kMinClip) continue;
        setAttachedTimes(e, start, duration);
        kept.push_back(std::move(e));
    }
    c.params["attached"] = std::move(kept);
    tidyAttached(c);
}

// New ids for a copy's attached filters.
void renewAttached(Project& p, Clip& c)
{
    if (!hasAttached(c)) return;
    for (Json& e : c.params["attached"]) e["id"] = newId(p, 'c');
}

// An attached filter: the clip it is on, and its place in that clip's list.
struct AttachedRef {
    Track* track;
    std::size_t clip;
    std::size_t index;
    Clip& host() const { return track->clips[clip]; }
    Json& entry() const { return host().params["attached"][index]; }
};

std::optional<AttachedRef> findAttached(Project& p, const std::string& id)
{
    for (auto& t : p.tracks)
        for (std::size_t i = 0; i < t.clips.size(); ++i) {
            if (!hasAttached(t.clips[i])) continue;
            const Json& list = t.clips[i].params["attached"];
            for (std::size_t k = 0; k < list.size(); ++k)
                if (list[k].value("id", std::string()) == id) return AttachedRef{&t, i, k};
        }
    return std::nullopt;
}

// An attached filter as commands return it: on the timeline, with the clip it is on.
Json attachedJson(const AttachedRef& ref)
{
    const Json& e = ref.entry();
    const Clip& host = ref.host();
    return {{"id", e["id"]}, {"clip", host.id}, {"plugin", "filter"}, {"start", toSeconds(host.start + attachedStart(e))},
            {"duration", e["duration"]}, {"params", e["params"]}};
}

// The ids of the other clips linked with `c`: none when it is not linked.
std::vector<std::string> partnersOf(const Project& p, const Clip& c)
{
    std::vector<std::string> out;
    if (!c.linked()) return out;
    for (const auto& t : p.tracks)
        for (const auto& o : t.clips)
            if (o.id != c.id && o.linked() && o.link == c.link) out.push_back(o.id);
    return out;
}

// Keeps every video clip's picture where it is on the canvas (placementSlot) before track indices change.
void freezeSlots(Project& p)
{
    for (std::size_t i = 0; i < p.tracks.size(); ++i) {
        Track& t = p.tracks[i];
        if (t.kind != "video") continue;
        for (Clip& c : t.clips) {
            if (!c.plugin.empty()) continue;
            if (!c.params.is_object()) c.params = Json::object();
            if (!c.params.contains("slot")) c.params["slot"] = i;
        }
    }
}

// Refuses an edit that would move a clip pinned on the canvas: one that changes where its picture or its
// shapes are (`a` has any of `keys` that is not already what the clip has).
void keepPlaced(const Clip& c, const Json& a, std::initializer_list<const char*> keys)
{
    if (!c.canvasPinned) return;
    for (const char* k : keys)
        if (a.contains(k)) refuse(c.id + " is pinned on the canvas: unpin it to move it");
}

// Refuses an edit that would move a clip pinned to the timeline.
void keepPinned(const Clip& c)
{
    if (c.timePinned) refuse(c.id + " is pinned to the timeline: unpin it to move it");
}

// Takes clip `id` off its track: the clip, and the track it was on.
struct Taken {
    Clip clip;
    Track* track;
};
Taken takeOut(Project& p, const std::string& id)
{
    const ClipRef ref = clipById(p, id);
    Taken t{std::move(ref.clip()), ref.track};
    ref.track->clips.erase(ref.track->clips.begin() + static_cast<std::ptrdiff_t>(ref.index));
    return t;
}

// Moves one edge of `c` (off its track) to timeline time `to`. A clip that follows one pinned to it (`follow`)
// stops where its media does instead of refusing; either refuses to leave less than 1 ms.
void trimClip(const Project& p, Clip& c, bool startEdge, Micros to, bool follow)
{
    const auto tooShort = [&] {
        refuse(follow ? "the trim would leave less than 1 ms of " + c.id + ", pinned to this clip" : std::string("trim would leave less than 1 ms"));
    };
    if (!mediaTimed(c)) {
        // No media to run out of: either edge moves freely. Moving the start later skips that much of
        // the animation; moving it earlier starts the animation there (in never goes below 0).
        const Micros start = startEdge ? std::max<Micros>(0, to) : c.start;
        const Micros end = startEdge ? c.end() : to;
        if (end - start < kMinClip) tooShort();
        c.in = std::max<Micros>(0, c.in + (start - c.start));
        c.start = start;
        c.duration = end - start;
        return;
    }
    const Media& m = mediaFor(p, c);
    if (startEdge) {
        // The start edge moves on the timeline and in the media together; the end stays put.
        Micros shift = to - c.start;
        if (c.in + c.sourceSpan(shift) < 0) {
            if (!follow) refuse("the media starts " + std::to_string(toSeconds(c.in)) + " s before this clip's start");
            shift = -static_cast<Micros>(std::floor(static_cast<double>(c.in) / c.speed));
        }
        if (c.start + shift < 0) {
            if (!follow) refuse("a clip cannot start before 0 s");
            shift = -c.start;
        }
        if (c.duration - shift < kMinClip) tooShort();
        c.in += c.sourceSpan(shift);
        c.start += shift;
        c.duration -= shift;
        keepAttachedInPlace(c, shift);
    } else {
        Micros duration = to - c.start;
        if (c.in + c.sourceSpan(duration) > m.duration) {
            const Micros fits = static_cast<Micros>(std::floor(static_cast<double>(m.duration - c.in) / c.speed));
            if (!follow) refuse("the media ends at " + std::to_string(toSeconds(c.start + static_cast<Micros>(std::llround(static_cast<double>(m.duration - c.in) / c.speed)))) + " s");
            duration = fits;
        }
        if (duration < kMinClip) tooShort();
        c.duration = duration;
    }
}

// New link ids for the right halves of clips split in one step, so each half stays pinned to the matching
// halves and not to the other side of the split.
struct Relinker {
    Project& p;
    std::map<std::string, std::string> fresh;
    std::string operator()(const std::string& link)
    {
        if (link.empty()) return link;
        auto [it, added] = fresh.try_emplace(link);
        if (added) it->second = newId(p, 'k');
        return it->second;
    }
};

Json trackJson(const Track& t)
{
    Json clips = Json::array();
    for (const auto& c : t.clips) clips.push_back(clipJson(c));
    Json tj = {{"id", t.id}, {"kind", t.kind}, {"name", t.name}, {"clips", std::move(clips)}};
    if (t.hidden) tj["hidden"] = true;
    if (t.muted) tj["muted"] = true;
    if (t.collapsed) tj["collapsed"] = true;
    if (t.whole) tj["whole"] = true;
    return tj;
}

// A track from trackJson's form: its clips placed in order, refusing overlaps. Media is not looked up.
Track trackFromJson(const Json& tj)
{
    Track t;
    t.id = tj.at("id").get<std::string>();
    t.kind = tj.value("kind", std::string("video"));
    t.name = tj.value("name", std::string());
    t.hidden = tj.value("hidden", false);
    t.muted = tj.value("muted", false);
    t.collapsed = tj.value("collapsed", false);
    t.whole = t.kind == "filter" && tj.value("whole", false);
    for (const auto& c : tj.at("clips")) place(t, clipFromJson(c));
    return t;
}

// Calls f on every clip of `tracks`, and on every clip inside the groups among them.
template <typename F>
void forEachClipDeep(const std::vector<Track>& tracks, F&& f, int depth = 0)
{
    for (const auto& t : tracks) {
        for (const auto& c : t.clips) {
            f(c);
            if (c.plugin == kGroupPlugin && depth < 32) forEachClipDeep(groupTracks(c), f, depth + 1);
        }
    }
}

// `c` cut to the part of it from `from` to `to` on the timeline. False when less than 1 ms is left.
bool cutTo(Clip& c, Micros from, Micros to)
{
    if (c.end() <= from || c.start >= to) return false;
    if (c.start < from) {
        const Micros shift = from - c.start;
        c.in += mediaTimed(c) ? c.sourceSpan(shift) : shift;
        c.start = from;
        c.duration -= shift;
        c.fadeIn = 0;
        if (c.params.is_object()) c.params.erase("transition");
    }
    if (c.end() > to) {
        c.duration = to - c.start;
        c.fadeOut = 0;
        if (c.params.is_object()) c.params.erase("transitionOut");
    }
    return c.duration >= kMinClip;
}

// The part of group `g`'s tracks it shows, at the times it shows them on the timeline.
std::vector<Track> laidOut(const Clip& g)
{
    std::vector<Track> tracks = groupTracks(g);
    for (Track& t : tracks) {
        std::vector<Clip> kept;
        for (Clip& c : t.clips) {
            if (!cutTo(c, g.in, g.in + g.duration)) continue;
            c.start += g.start - g.in;
            kept.push_back(std::move(c));
        }
        t.clips = std::move(kept);
    }
    return tracks;
}

// New ids for everything inside group clip `c` (a copy of a group), so no two clips in the project share one.
void renewGroupIds(Project& p, Clip& c)
{
    if (c.plugin != kGroupPlugin || !c.params.is_object() || !c.params.contains("tracks")) return;
    for (Json& tj : c.params["tracks"]) {
        tj["id"] = newId(p, 't');
        for (Json& cj : tj["clips"]) {
            cj["id"] = newId(p, 'c');
            if (cj.value("plugin", std::string()) == kGroupPlugin) {
                Clip inner = clipFromJson(cj);
                renewGroupIds(p, inner);
                cj["params"] = inner.params;
            }
        }
    }
}

// The ids of every clip in the project, those in groups included.
std::set<std::string> clipIds(const Project& p)
{
    std::set<std::string> ids;
    forEachClipDeep(p.tracks, [&](const Clip& c) { ids.insert(c.id); });
    return ids;
}

std::vector<Track> flattenTracks(std::vector<Track> tracks, int depth)
{
    std::vector<Track> out;
    for (Track& t : tracks) {
        std::vector<Track> extra;
        std::vector<Clip> kept;
        for (Clip& c : t.clips) {
            if (c.plugin != kGroupPlugin) {
                kept.push_back(std::move(c));
                continue;
            }
            if (depth >= 32) continue;
            std::vector<Track> inner;
            try {
                inner = flattenTracks(laidOut(c), depth + 1);
            } catch (const std::exception&) {
                continue; // a malformed group plays as nothing
            }
            for (Track& it : inner) {
                it.id = t.id + "/" + c.id + "/" + it.id;
                it.hidden = it.hidden || t.hidden;
                it.muted = it.muted || t.muted;
                extra.push_back(std::move(it));
            }
        }
        t.clips = std::move(kept);
        out.push_back(std::move(t));
        for (Track& e : extra) out.push_back(std::move(e));
    }
    return out;
}


// Puts a new track on top of the tracks that make the picture: under the tracks kept on top (Project::pictureTop),
// or, for a zoom or caption track, on top of all of them; before the composite divider, if there is one.
Track& insertBeforeDivider(Project& p, Track t)
{
    const bool onTop = t.kind == "zoom" || t.kind == "caption";
    const auto at = p.tracks.begin() + static_cast<std::ptrdiff_t>(onTop ? p.compositeIndex() : p.pictureTop());
    return *p.tracks.insert(at, std::move(t));
}

// Refuses a track order that puts anything but filter tracks after the composite divider.
void checkDivider(const Project& p)
{
    const std::size_t d = p.compositeIndex();
    for (std::size_t i = d + 1; i < p.tracks.size(); ++i) {
        if (p.tracks[i].kind != "filter")
            refuse("only filter tracks go after the composite divider: " + p.tracks[i].id + " is a " + p.tracks[i].kind + " track");
    }
}

// The overlay track a callout from `start` to `end` goes on when none is named: the lowest overlay track
// with room, or a new one on top (callouts that overlap in time stack on separate tracks).
Track& overlayTrack(Project& p, Micros start, Micros end)
{
    for (auto& t : p.tracks) {
        if (t.kind != "overlay") continue;
        const bool free = std::none_of(t.clips.begin(), t.clips.end(), [&](const Clip& c) { return start < c.end() && c.start < end; });
        if (free) return t;
    }
    // "Callouts", then "Callouts 2", "Callouts 3", ... so the strip tells them apart.
    const auto overlays = std::count_if(p.tracks.begin(), p.tracks.end(), [](const Track& o) { return o.kind == "overlay"; });
    Track t;
    t.id = newId(p, 't');
    t.kind = "overlay";
    t.name = overlays == 0 ? "Callouts" : "Callouts " + std::to_string(overlays + 1);
    return insertBeforeDivider(p, std::move(t));
}

// The project's zoom track: zooms never overlap, so there is one, on top of every other track.
Track& zoomTrack(Project& p)
{
    for (auto& t : p.tracks)
        if (t.kind == "zoom") return t;
    Track t;
    t.id = newId(p, 't');
    t.kind = "zoom";
    t.name = "Zoom";
    return insertBeforeDivider(p, std::move(t));
}

// The filter track a filter from `start` to `end` goes on when none is named: the top filter track with room
// (on top of the tracks, so "below" covers everything), or a new one on top.
Track& filterTrack(Project& p, Micros start, Micros end)
{
    const auto divider = static_cast<std::ptrdiff_t>(p.compositeIndex());
    for (auto it = std::make_reverse_iterator(p.tracks.begin() + divider); it != p.tracks.rend(); ++it) {
        if (it->kind == "caption" || it->kind == "zoom") continue; // drawn over everything anyway
        if (it->kind != "filter" || !it->whole) break;
        const bool free = std::none_of(it->clips.begin(), it->clips.end(), [&](const Clip& c) { return start < c.end() && c.start < end; });
        if (free) return *it;
    }
    const auto filters = std::count_if(p.tracks.begin(), p.tracks.end(), [](const Track& o) { return o.kind == "filter"; });
    Track t;
    t.id = newId(p, 't');
    t.kind = "filter";
    t.name = filters == 0 ? "Filters" : "Filters " + std::to_string(filters + 1);
    t.whole = true;
    // Under any caption or zoom track at the top, which are not pictures, and before the divider.
    auto at = p.tracks.begin() + divider;
    while (at != p.tracks.begin() && ((at - 1)->kind == "caption" || (at - 1)->kind == "zoom")) --at;
    return *p.tracks.insert(at, std::move(t));
}

// A filter clip's params checked and completed: its scope, its list of filters and its fade.
Json filterClipParams(const Json& given, const Json& base)
{
    Json out = base.is_object() ? base : Json::object();
    if (!out.contains("scope")) out["scope"] = "below";
    if (!out.contains("filters")) out["filters"] = Json::array();
    if (given.contains("scope")) out["scope"] = given["scope"];
    if (given.contains("fade")) {
        out["fade"] = std::clamp(given["fade"].get<double>(), 0.0, 10.0);
        out.erase("fadeIn");
        out.erase("fadeOut");
    }
    // One end only: fadeIn 0 with a fadeOut as long as the clip goes from all to nothing (a fade in from black).
    for (const char* k : {"fadeIn", "fadeOut"})
        if (given.contains(k)) out[k] = std::clamp(given[k].get<double>(), 0.0, 3600.0);
    if (given.contains("filters")) {
        Json list = Json::array();
        try {
            for (const auto& f : given["filters"]) list.push_back(normalizeFilter(f));
        } catch (const std::invalid_argument& e) {
            refuse(e.what());
        }
        if (list.size() > 16) refuse("a filter clip runs at most 16 filters");
        out["filters"] = std::move(list);
    }
    return out;
}

// The project's caption track: captions follow one another, so there is one.
Track& captionTrack(Project& p)
{
    for (auto& t : p.tracks)
        if (t.kind == "caption") return t;
    Track t;
    t.id = newId(p, 't');
    t.kind = "caption";
    t.name = "Captions";
    return insertBeforeDivider(p, std::move(t));
}

// Zoom params: how far in (`scale`, 1 is the whole canvas), the point to zoom on (`x`, `y`, canvas units on
// a 1920x1080 canvas) and the seconds spent zooming in and out at each end (`ease`).
constexpr const char* kZoomParams = R"("scale":{"type":"number","minimum":1,"maximum":8},"x":{"type":"number","minimum":0,"maximum":1920},
    "y":{"type":"number","minimum":0,"maximum":1080},"ease":{"type":"number","minimum":0,"maximum":5})";

Json zoomParams(const Json& a)
{
    Json params = Json::object();
    for (const char* k : {"scale", "x", "y", "ease"})
        if (a.contains(k)) params[k] = a[k];
    return params;
}

// The callout params a command may set (the plugin's own manifest supplies defaults for the rest).
constexpr const char* kCalloutParams = R"("text":{"type":"string"},"x":{"type":"number"},"y":{"type":"number"},
    "targetX":{"type":"number"},"targetY":{"type":"number"},"color":{"type":"string"},"textColor":{"type":"string"},
    "size":{"type":"number","minimum":4,"maximum":400})";

Json calloutParams(const Json& a)
{
    Json params = Json::object();
    for (const char* k : {"text", "x", "y", "targetX", "targetY", "color", "textColor", "size"})
        if (a.contains(k)) params[k] = a[k];
    return params;
}

// The annotations: built-in overlay plugins the annotation commands add, with the params each takes (the
// plugin's own manifest supplies defaults for the rest). Callouts have their own commands too.
struct AnnotationKind {
    const char* plugin;
    std::vector<std::pair<const char*, const char*>> params; // name, JSON type
};
const std::vector<AnnotationKind>& annotationKinds()
{
    static const std::vector<AnnotationKind> kinds = {
        {"callout", {{"text", "string"}, {"x", "number"}, {"y", "number"}, {"targetX", "number"}, {"targetY", "number"},
                     {"color", "string"}, {"textColor", "string"}, {"size", "number"}, {"font", "string"}}},
        {"step", {{"number", "string"}, {"x", "number"}, {"y", "number"}, {"size", "number"}, {"color", "string"}, {"textColor", "string"},
                  {"font", "string"}}},
        {"highlight", {{"x", "number"}, {"y", "number"}, {"w", "number"}, {"h", "number"}, {"dim", "number"}, {"color", "string"}}},
        {"arrow", {{"x", "number"}, {"y", "number"}, {"targetX", "number"}, {"targetY", "number"}, {"width", "number"}, {"color", "string"}}},
        // Not a script: the editor pixelates the picture under it (render/Blur.hpp).
        {"blur", {{"x", "number"}, {"y", "number"}, {"w", "number"}, {"h", "number"}, {"block", "number"}}},
        {"title", {{"text", "string"}, {"subtitle", "string"}, {"x", "number"}, {"y", "number"}, {"size", "number"},
                   {"color", "string"}, {"background", "string"}, {"font", "string"}}},
        {"lower-third", {{"text", "string"}, {"subtitle", "string"}, {"x", "number"}, {"y", "number"}, {"size", "number"},
                         {"color", "string"}, {"textColor", "string"}, {"background", "string"}, {"font", "string"}}},
        // A 3D model (.obj or .stl) turning in place; `model` is its file, kept in the project's media.
        // endX, endY and endSize: where it moves to over the clip (move: none, ease, arc or bounce).
        {"model", {{"model", "string"}, {"x", "number"}, {"y", "number"}, {"size", "number"}, {"spin", "number"},
                   {"tilt", "number"}, {"turn", "number"}, {"color", "string"}, {"endX", "number"}, {"endY", "number"},
                   {"endSize", "number"}, {"move", "string"}, {"wobble", "number"}}},
        // A layout for several pictures (the Templates in the Modifiers palette): its background, and slots
        // [{x, y, w, h (canvas units), track (the video track shown there), shape}]. The app fits each slot's
        // clips into it (crop and place); this plugin draws the background and the style's touches.
        {"template", {{"layout", "string"}, {"slots", "array"}, {"background", "string"}, {"image", "string"},
                      {"gap", "number"}, {"style", "string"}, {"accent", "string"}}},
    };
    return kinds;
}

const AnnotationKind& annotationKind(const std::string& plugin)
{
    for (const auto& k : annotationKinds())
        if (plugin == k.plugin) return k;
    refuse("no annotation called \"" + plugin + "\" (try step, highlight, arrow or callout)");
}

// `given` checked against what `kind` takes: unknown names and wrong types are refused, numbers kept in reason.
Json annotationParams(const AnnotationKind& kind, const Json& given)
{
    Json out = Json::object();
    if (!given.is_object()) return out;
    for (const auto& [name, value] : given.items()) {
        const char* type = nullptr;
        for (const auto& [n, t] : kind.params)
            if (name == n) type = t;
        if (type == nullptr) refuse(std::string("a ") + kind.plugin + " has no \"" + name + "\"");
        const bool number = std::string(type) == "number";
        if (std::string(type) == "array") {
            if (!value.is_array() || value.size() > 16 || value.dump().size() > 8192) refuse(name + " must be a list of at most 16");
            out[name] = value;
            continue;
        }
        if (number ? !value.is_number() : !value.is_string()) refuse(name + " must be a " + type);
        if (number && (value.get<double>() < -100000 || value.get<double>() > 100000)) refuse(name + " is out of range");
        if (name == "dim" && (value.get<double>() < 0 || value.get<double>() > 1)) refuse("dim goes from 0 to 1");
        if ((name == "size" || name == "w" || name == "h" || name == "width") && value.get<double>() <= 0) refuse(name + " must be above 0");
        out[name] = value;
    }
    return out;
}

// Runs `change` on the project; on success the step's undo puts the whole project back as it was.
// Snapshots are simple and always right; per-command inverses can replace them if projects grow large.
template <typename F>
CommandResult changing(Project& p, F change)
{
    Project before = p;
    CommandResult r;
    try {
        r.value = change();
    } catch (...) {
        p = std::move(before); // a refused change leaves nothing half-done
        throw;
    }
    // The history log is not part of what a step changes: undoing keeps it (and adds to it).
    // Nor are the teleprompter's settings (where its window sits): undo leaves them as they are now.
    r.undo = [&p, before = std::move(before)] {
        Json editorWindow = std::move(p.editorWindow); // the window's size is not an edit either
        Json history = std::move(p.history);
        Json teleprompter = std::move(p.teleprompter);
        p = before;
        p.editorWindow = std::move(editorWindow);
        p.history = std::move(history);
        p.teleprompter = std::move(teleprompter);
    };
    return r;
}

Json schema(const char* text)
{
    return Json::parse(text);
}

} // namespace

Micros Project::duration() const
{
    Micros end = 0;
    for (const auto& t : tracks)
        if (!t.clips.empty()) end = std::max(end, t.clips.back().end());
    return end;
}

const Media* Project::findMedia(const std::string& id) const
{
    for (const auto& m : media)
        if (m.id == id) return &m;
    return nullptr;
}

std::size_t Project::compositeIndex() const
{
    for (std::size_t i = 0; i < tracks.size(); ++i)
        if (tracks[i].kind == "composite") return i;
    return tracks.size();
}

bool hasGroups(const Project& p)
{
    for (const auto& t : p.tracks)
        for (const auto& c : t.clips)
            if (c.plugin == kGroupPlugin) return true;
    return false;
}

std::vector<Track> groupTracks(const Clip& c)
{
    std::vector<Track> out;
    if (c.plugin != kGroupPlugin || !c.params.is_object() || !c.params.contains("tracks")) return out;
    try {
        for (const Json& tj : c.params.at("tracks")) {
            Track t = trackFromJson(tj);
            if (!groupTrackKind(t.kind)) throw std::invalid_argument("group " + c.id + " holds a " + t.kind + " track");
            out.push_back(std::move(t));
        }
    } catch (const std::invalid_argument&) {
        throw;
    } catch (const std::exception& e) {
        throw std::invalid_argument("group " + c.id + " is malformed: " + e.what());
    }
    return out;
}

Project flattenGroups(const Project& p)
{
    if (!hasGroups(p)) return p;
    Project out;
    out.media = p.media;
    out.nextId = p.nextId;
    out.look = p.look;
    out.markers = p.markers;
    out.canvas = p.canvas;
    // The tracks a group lays out go in between: every picture keeps the place its own track gives it.
    std::vector<Track> tracks = p.tracks;
    {
        Project slots;
        slots.tracks = std::move(tracks);
        freezeSlots(slots);
        tracks = std::move(slots.tracks);
    }
    out.tracks = flattenTracks(std::move(tracks), 0);
    // A split group shows its clips twice: the second showing gets an id of its own.
    std::set<std::string> seen;
    for (Track& t : out.tracks) {
        for (Clip& c : t.clips) {
            if (seen.insert(c.id).second) continue;
            for (int n = 2;; ++n) {
                const std::string id = c.id + "~" + std::to_string(n);
                if (seen.insert(id).second) {
                    c.id = id;
                    break;
                }
            }
        }
    }
    return out;
}

std::size_t Project::pictureTop() const
{
    // Zoom and caption tracks are not pictures: they stay on top only with a whole-picture filter track there.
    const std::size_t top = compositeIndex();
    std::size_t i = top;
    bool whole = false;
    while (i > 0) {
        const Track& t = tracks[i - 1];
        if (t.kind != "zoom" && t.kind != "caption" && !(t.kind == "filter" && t.whole)) break;
        whole = whole || t.kind == "filter";
        --i;
    }
    return whole ? i : top;
}

std::vector<AttachedFilter> attachedFilters(const Project& p)
{
    std::vector<AttachedFilter> out;
    const Micros end = p.duration();
    for (std::size_t t = 0; t < p.tracks.size(); ++t) {
        for (const Clip& c : p.tracks[t].clips) {
            if (!hasAttached(c)) continue;
            for (const Json& e : c.params["attached"]) {
                AttachedFilter f;
                f.id = e.value("id", std::string());
                f.host = c.id;
                f.track = t;
                f.start = c.start + attachedStart(e);
                f.duration = std::min(attachedDuration(e), end - f.start);
                if (f.duration <= 0) continue;
                f.params = e.value("params", Json::object());
                if (!f.params.is_object()) f.params = Json::object();
                f.params["scope"] = "layer";
                f.params["target"] = t;
                out.push_back(std::move(f));
            }
        }
    }
    return out;
}

std::string mediaKindForPath(const std::string& path)
{
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos) return {};
    std::string ext = path.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (ext == "srt") return "captions";
    if (ext == "ttf" || ext == "otf") return "font";
    if (ext == "obj" || ext == "stl") return "model";
    return {};
}

namespace {

void sortMarkers(Project& p)
{
    std::stable_sort(p.markers.begin(), p.markers.end(), [](const Marker& a, const Marker& b) { return a.at < b.at; });
}

Marker& markerById(Project& p, const std::string& id)
{
    for (auto& k : p.markers)
        if (k.id == id) return k;
    refuse("no marker " + id);
}

Json markerJson(const Marker& k)
{
    return {{"id", k.id}, {"at", toSeconds(k.at)}, {"label", k.label}};
}

} // namespace

Json Project::toJson() const
{
    Json j = {{"format", "canawesome-project/0"}, {"nextId", nextId}, {"media", Json::array()}, {"tracks", Json::array()}};
    for (const auto& m : media) {
        Json mj = {{"id", m.id}, {"path", m.path}, {"duration", toSeconds(m.duration)}, {"video", m.video}, {"audio", m.audio}};
        if (!m.kind.empty()) mj["kind"] = m.kind;
        if (m.speakersApart) mj["speakersApart"] = true;
        if (!m.link.empty()) mj["link"] = m.link;
        if (m.linkOffset != 0) mj["linkOffset"] = toSeconds(m.linkOffset);
        j["media"].push_back(std::move(mj));
    }
    for (const auto& t : tracks) j["tracks"].push_back(trackJson(t));
    if (!look.empty()) j["look"] = look;
    if (openGroups.is_array() && !openGroups.empty()) j["openGroups"] = openGroups;
    if (editorWindow.is_object() && !editorWindow.empty()) j["editorWindow"] = editorWindow;
    if (teleprompter.is_object() && !teleprompter.empty()) j["teleprompter"] = teleprompter;
    if (!canvas.isDefault()) {
        j["canvas"] = {{"width", canvas.width}, {"height", canvas.height}, {"focusX", canvas.focusX}, {"focusY", canvas.focusY}};
    }
    if (!markers.empty()) {
        j["markers"] = Json::array();
        for (const auto& k : markers) j["markers"].push_back({{"id", k.id}, {"at", toSeconds(k.at)}, {"label", k.label}});
    }
    if (!history.empty()) j["history"] = history;
    return j;
}

Project Project::fromJson(const Json& j)
{
    try {
        if (!j.at("format").is_string() || !isProjectFormat(j.at("format").get<std::string>()))
            throw std::invalid_argument("not an canawesome-project/0 document");
        Project p;
        p.nextId = j.at("nextId").get<int>();
        if (j.contains("look") && j["look"].is_object()) p.look = j["look"];
        if (j.contains("editorWindow") && j["editorWindow"].is_object()) p.editorWindow = j["editorWindow"];
        if (j.contains("teleprompter") && j["teleprompter"].is_object()) p.teleprompter = j["teleprompter"];
        if (j.contains("history") && j["history"].is_array()) {
            for (const Json& e : j["history"])
                if (e.is_object() && e.contains("label") && e["label"].is_string()) p.history.push_back(e);
        }
        if (j.contains("canvas") && j["canvas"].is_object()) {
            const Json& c = j["canvas"];
            p.canvas.width = std::clamp(c.value("width", 1920), 16, 7680);
            p.canvas.height = std::clamp(c.value("height", 1080), 16, 4320);
            p.canvas.focusX = std::clamp(c.value("focusX", 0.5), 0.0, 1.0);
            p.canvas.focusY = std::clamp(c.value("focusY", 0.5), 0.0, 1.0);
        }
        for (const auto& k : j.value("markers", Json::array())) {
            p.markers.push_back({k.at("id").get<std::string>(), toMicros(k.at("at")), k.value("label", std::string())});
        }
        sortMarkers(p);
        for (const auto& m : j.at("media")) {
            p.media.push_back({m.at("id").get<std::string>(), m.at("path").get<std::string>(), toMicros(m.at("duration")),
                               m.value("video", true), m.value("audio", false), m.value("kind", std::string()),
                               m.value("speakersApart", false), m.value("link", std::string()),
                               m.contains("linkOffset") ? toMicros(m.at("linkOffset")) : Micros{0}});
        }
        for (const auto& tj : j.at("tracks")) p.tracks.push_back(trackFromJson(tj));
        // Every clip's media, those in groups too (groupTracks throws on a malformed group).
        forEachClipDeep(p.tracks, [&p](const Clip& clip) {
            if (mediaTimed(clip) && p.findMedia(clip.media) == nullptr) {
                throw std::invalid_argument("clip " + clip.id + " uses unknown media " + clip.media);
            }
        });
        if (j.contains("openGroups") && j["openGroups"].is_array()) p.openGroups = j["openGroups"];
        // Projects from before whole-picture filter tracks: the filter track on top of the picture is one.
        if (std::none_of(p.tracks.begin(), p.tracks.end(), [](const Track& t) { return t.whole; })) {
            for (std::size_t i = p.compositeIndex(); i > 0; --i) {
                Track& t = p.tracks[i - 1];
                if (t.kind == "zoom" || t.kind == "caption") continue;
                if (t.kind == "filter") t.whole = true;
                break;
            }
        }
        return p;
    } catch (const std::invalid_argument&) {
        throw;
    } catch (const std::exception& e) {
        throw std::invalid_argument(std::string("malformed project: ") + e.what());
    }
}

namespace {

// Puts `d` of time in at `at` on every track: what starts there or later moves later; callouts, captions and
// zooms showing there stay up longer; media clips playing there are split, with a freeze frame of the picture
// between the parts when `holdPictures` (video clips on video tracks), else a gap. Markers there or later move
// too. Returns the id of the freeze frame made on `holdOn`, if any.
std::string insertTime(Project& p, Micros at, Micros d, bool holdPictures, const Track* holdOn)
{
    const auto showsVideo = [&p](const Clip& c) {
        const Media* m = c.plugin.empty() ? p.findMedia(c.media) : nullptr;
        return m != nullptr && m->video;
    };
    std::string frozen;
    Relinker relink{p, {}};
    for (Track& t : p.tracks) {
        std::vector<Clip> out;
        for (Clip& c : t.clips) {
            if (c.start >= at || (c.end() > at && mediaTimed(c))) keepPinned(c);
            if (c.start >= at) {
                c.start += d;
                out.push_back(std::move(c));
            } else if (c.end() <= at) {
                out.push_back(std::move(c));
            } else if (!mediaTimed(c)) {
                // A callout, caption or zoom stays up; a caption's later words wait for the picture.
                if (std::vector<CaptionWord> words = captionWords(c); !words.empty()) {
                    for (CaptionWord& w : words) {
                        if (w.start >= at) {
                            w.start += d;
                            w.end += d;
                        } else if (w.end > at) {
                            w.end += d;
                        }
                    }
                    c.duration += d;
                    setCaptionWords(c, words, false);
                } else {
                    c.duration += d;
                }
                out.push_back(std::move(c));
            } else {
                // Split: the part before, a freeze frame (pictures) or nothing (sound), the rest.
                Clip right = c;
                right.id = newId(p, 'c');
                right.in = c.sourceAt(at);
                right.start = at + d;
                right.duration = c.end() - at;
                right.fadeIn = 0;
                right.link = relink(c.link);
                if (right.params.is_object()) right.params.erase("transition");
                divideAttached(c, &c, &right, at - c.start, at - c.start);
                // Mouse actions hold still with the picture: the cursor stays where it was.
                const bool picture = holdPictures && ((t.kind == "video" && showsVideo(c)) || c.plugin == kMousePlugin);
                Clip hold = c;
                Clip left = std::move(c);
                left.duration = at - left.start;
                left.fadeOut = 0;
                if (left.params.is_object()) left.params.erase("transitionOut");
                out.push_back(std::move(left));
                if (picture) {
                    hold.id = newId(p, 'c');
                    hold.in = right.in;
                    hold.start = at;
                    hold.duration = d;
                    hold.freeze = true;
                    hold.link.clear(); // the held picture is linked to nothing
                    hold.unlinked = false;
                    hold.timePinned = false;
                    hold.fadeIn = 0;
                    hold.fadeOut = 0;
                    if (hold.params.is_object()) {
                        hold.params.erase("transition");
                        hold.params.erase("transitionOut");
                    }
                    if (&t == holdOn) frozen = hold.id;
                    out.push_back(std::move(hold));
                }
                out.push_back(std::move(right));
            }
        }
        t.clips = std::move(out);
    }
    for (Marker& k : p.markers) {
        if (k.at >= at) k.at += d;
    }
    return frozen;
}

} // namespace

bool hasInputLog(const Media& m)
{
    if (!m.video || !m.kind.empty() || m.path.empty()) return false;
    const std::string log = inputLogPath(m.path);
    std::error_code ec;
    return std::filesystem::is_regular_file(std::filesystem::path(std::u8string(log.begin(), log.end())), ec);
}

std::vector<std::string> mouseHosts(const Project& p, const Clip& mouse)
{
    std::vector<std::string> together, others;
    for (const Track& t : p.tracks) {
        if (t.kind != "video") continue;
        for (const Clip& c : t.clips) {
            if (!c.plugin.empty() || c.media != mouse.media) continue;
            (!mouse.link.empty() && c.link == mouse.link ? together : others).push_back(c.id);
        }
    }
    together.insert(together.end(), others.begin(), others.end());
    return together;
}

namespace {

// Puts mouse clip `m` on a mouse track with room for it: the one just above track `above` first, then any
// other, else a new one there named after the track it sits over.
void placeMouse(Project& p, Clip m, std::size_t above)
{
    const auto roomOn = [&m](const Track& t) {
        return t.kind == "mouse" &&
               std::none_of(t.clips.begin(), t.clips.end(), [&](const Clip& c) { return m.start < c.end() && c.start < m.end(); });
    };
    Track* target = nullptr;
    if (above + 1 < p.tracks.size() && roomOn(p.tracks[above + 1])) target = &p.tracks[above + 1];
    for (std::size_t i = 0; target == nullptr && i < p.tracks.size(); ++i)
        if (roomOn(p.tracks[i])) target = &p.tracks[i];
    if (target == nullptr) {
        Track t;
        t.id = newId(p, 't');
        t.kind = "mouse";
        const std::string over = above < p.tracks.size() ? p.tracks[above].name : std::string();
        t.name = over.empty() ? "Mouse" : over + " mouse";
        // The pictures over it keep their places on the canvas while their tracks move up one.
        freezeSlots(p);
        const std::size_t at = std::min(above + 1, p.compositeIndex());
        target = &*p.tracks.insert(p.tracks.begin() + static_cast<std::ptrdiff_t>(at), std::move(t));
    }
    place(*target, std::move(m));
}

std::size_t trackIndex(const Project& p, const Track* t)
{
    return static_cast<std::size_t>(t - p.tracks.data());
}

} // namespace

std::string addMouseClip(Project& p, const std::string& clipId, bool again)
{
    const ClipRef ref = clipById(p, clipId);
    Clip& screen = ref.clip();
    if (!screen.plugin.empty() || ref.track->kind != "video") return {};
    const Media* m = p.findMedia(screen.media);
    if (m == nullptr || !hasInputLog(*m)) return {};
    if (!screen.params.is_object()) screen.params = Json::object();
    if (screen.params.value("mouseTrack", false) && !again) return {};
    Clip mouse;
    mouse.id = newId(p, 'c');
    mouse.plugin = kMousePlugin;
    mouse.media = screen.media;
    mouse.start = screen.start;
    mouse.in = screen.in;
    mouse.duration = screen.duration;
    mouse.speed = screen.speed;
    mouse.freeze = screen.freeze;
    // How the screen clip drew its cursor goes with the cursor.
    for (const char* key : kCursorParams) {
        if (!screen.params.contains(key)) continue;
        mouse.params[key] = screen.params[key];
        screen.params.erase(key);
    }
    screen.params["mouseTrack"] = true;
    if (screen.link.empty()) screen.link = newId(p, 'k');
    mouse.link = screen.link;
    mouse.unlinked = screen.unlinked;
    mouse.timePinned = screen.timePinned;
    const std::string id = mouse.id;
    placeMouse(p, std::move(mouse), trackIndex(p, ref.track));
    return id;
}

int addMissingMouseClips(Project& p)
{
    std::vector<std::string> ids;
    for (const Track& t : p.tracks)
        if (t.kind == "video")
            for (const Clip& c : t.clips)
                if (c.plugin.empty() && !(c.params.is_object() && c.params.value("mouseTrack", false))) ids.push_back(c.id);
    int made = 0;
    for (const std::string& id : ids)
        if (!addMouseClip(p, id).empty()) ++made;
    return made;
}

void addTimelineCommands(CommandBus& bus, Project& p)
{
    bus.add({"media.add", "Add media: a file with pictures or sound (give its duration), or with kind captions (.srt), font "
                          "(.ttf, .otf) or model (.obj, .stl), a file kept to use another way. Adding media puts nothing on the "
                          "timeline: it waits in the project's media until a clip uses it",
             schema(R"({"type":"object","properties":{"path":{"type":"string","minLength":1},
                        "duration":{"type":"number","minimum":0.001},"video":{"type":"boolean","default":true},
                        "audio":{"type":"boolean","default":false},"kind":{"enum":["","captions","font","model"],"default":""},
                        "speakersApart":{"type":"boolean","default":false}},
                        "required":["path"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    const std::string kind = a["kind"].get<std::string>();
                    if (kind.empty() && !a.contains("duration")) refuse("a file with pictures or sound needs its duration");
                    Media m{newId(p, 'm'), a["path"].get<std::string>(), kind.empty() ? toMicros(a["duration"]) : 0,
                            kind.empty() && a["video"].get<bool>(), kind.empty() && a["audio"].get<bool>(), kind,
                            kind.empty() && a["speakersApart"].get<bool>()};
                    p.media.push_back(m);
                    return Json{{"id", m.id}};
                });
            });

    bus.add({"media.relink", "Point media at another file (one that was moved or renamed); every clip using it follows",
             schema(R"({"type":"object","properties":{"media":{"type":"string"},"path":{"type":"string","minLength":1},
                        "duration":{"type":"number","minimum":0.001},"video":{"type":"boolean"},"audio":{"type":"boolean"}},
                        "required":["media","path"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    const std::string id = a["media"].get<std::string>();
                    auto m = std::find_if(p.media.begin(), p.media.end(), [&](const Media& x) { return x.id == id; });
                    if (m == p.media.end()) refuse("no media " + id);
                    if (a.contains("duration")) {
                        // The new file must hold every part of the old one that a clip shows.
                        const Micros duration = toMicros(a["duration"]);
                        forEachClipDeep(p.tracks, [&](const Clip& c) {
                            if (c.media == id && c.sourceEnd() > duration) {
                                refuse("the file is " + std::to_string(toSeconds(duration)) + " s long, but clip " + c.id + " needs " +
                                       std::to_string(toSeconds(c.sourceEnd())) + " s");
                            }
                        });
                        m->duration = duration;
                    }
                    m->path = a["path"].get<std::string>();
                    if (a.contains("video")) m->video = a["video"].get<bool>();
                    if (a.contains("audio")) m->audio = a["audio"].get<bool>();
                    return Json{{"id", m->id}, {"path", m->path}, {"duration", toSeconds(m->duration)}};
                });
            });

    bus.add({"media.link", "Link files recorded together (a recording, its speakers file, its webcams): the media keeps them "
                           "together, and one dropped on the timeline brings the others, linked. `offsets` (seconds, one for each "
                           "file) say where each starts after the take's start",
             schema(R"({"type":"object","properties":{"media":{"type":"array","items":{"type":"string"},"minItems":2},
                        "offsets":{"type":"array","items":{"type":"number"}}},
                        "required":["media"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    if (a.contains("offsets") && a["offsets"].size() != a["media"].size()) refuse("give one offset for each file");
                    const std::string link = newId(p, 'k');
                    for (std::size_t i = 0; i < a["media"].size(); ++i) {
                        const std::string id = a["media"][i].get<std::string>();
                        auto m = std::find_if(p.media.begin(), p.media.end(), [&](const Media& x) { return x.id == id; });
                        if (m == p.media.end()) refuse("no media " + id);
                        m->link = link;
                        m->linkOffset = a.contains("offsets") ? toMicros(a["offsets"][i]) : 0;
                    }
                    return Json{{"link", link}};
                });
                r.label = "Link media";
                return r;
            });

    bus.add({"media.remove", "Take a file out of the project's media; refused while a clip uses it",
             schema(R"({"type":"object","properties":{"media":{"type":"string"}},"required":["media"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    const std::string id = a["media"].get<std::string>();
                    auto m = std::find_if(p.media.begin(), p.media.end(), [&](const Media& x) { return x.id == id; });
                    if (m == p.media.end()) refuse("no media " + id);
                    std::size_t uses = 0;
                    forEachClipDeep(p.tracks, [&](const Clip& c) {
                        if (c.media == id) ++uses;
                    });
                    if (uses > 0) refuse(id + " is used by " + std::to_string(uses) + (uses == 1 ? " clip" : " clips"));
                    Json out{{"id", m->id}, {"path", m->path}};
                    p.media.erase(m);
                    return out;
                });
            });

    bus.add({"track.add", "Add track",
             schema(R"({"type":"object","properties":{"kind":{"enum":["video","audio","overlay","mouse","zoom","caption","filter","composite"],"default":"video"},
                        "name":{"type":"string","default":""},"at":{"type":"integer","minimum":0}},"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Track t;
                    t.id = newId(p, 't');
                    t.kind = a["kind"].get<std::string>();
                    t.name = a["name"].get<std::string>();
                    const bool divider = t.kind == "composite";
                    if (divider && p.compositeIndex() < p.tracks.size()) refuse("the project already has a composite divider");
                    if (divider && t.name.empty()) t.name = "Composite";
                    // Without `at`: on top of the tracks that make the picture; the divider itself goes on top of all.
                    const auto at = a.contains("at") ? std::min(a["at"].get<std::size_t>(), p.tracks.size())
                                                     : divider ? p.tracks.size()
                                                     : (t.kind == "zoom" || t.kind == "caption") ? p.compositeIndex() : p.pictureTop();
                    const std::string id = t.id;
                    if (at < p.tracks.size()) freezeSlots(p);
                    p.tracks.insert(p.tracks.begin() + static_cast<std::ptrdiff_t>(at), std::move(t));
                    checkDivider(p);
                    return Json{{"id", id}, {"index", at}};
                });
            });

    bus.add({"track.set", "Rename a track, hide it (its pictures, callouts, captions or zooms are left out of the preview and "
                          "the export), mute it (its sound is left out) or collapse it (drawn as a thin strip on the timeline)",
             schema(R"({"type":"object","properties":{"track":{"type":"string"},"name":{"type":"string"},
                        "hidden":{"type":"boolean"},"muted":{"type":"boolean"},"collapsed":{"type":"boolean"}},
                        "required":["track"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    Track& t = trackById(p, a["track"].get<std::string>());
                    if (a.contains("name")) t.name = a["name"].get<std::string>();
                    if (a.contains("hidden")) t.hidden = a["hidden"].get<bool>();
                    if (a.contains("muted")) t.muted = a["muted"].get<bool>();
                    if (a.contains("collapsed")) t.collapsed = a["collapsed"].get<bool>();
                    return Json{{"id", t.id}, {"name", t.name}, {"hidden", t.hidden}, {"muted", t.muted}, {"collapsed", t.collapsed}};
                });
                r.label = a.contains("name")        ? "Rename track"
                          : a.contains("hidden")    ? (a["hidden"].get<bool>() ? "Hide track" : "Show track")
                          : a.contains("collapsed") ? (a["collapsed"].get<bool>() ? "Collapse track" : "Expand track")
                                                    : (a.value("muted", false) ? "Mute track" : "Unmute track");
                return r;
            });

    bus.add({"track.close-gaps", "Close the gaps between a track's clips: each clip moves earlier to start where the one "
                                 "before it ends. The first clip stays where it is; other tracks do not move, but for the "
                                 "clips pinned to one that does",
             schema(R"({"type":"object","properties":{"track":{"type":"string"}},"required":["track"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    Track& t = trackById(p, a["track"].get<std::string>());
                    std::vector<Clip*> order;
                    for (Clip& c : t.clips) order.push_back(&c);
                    std::stable_sort(order.begin(), order.end(), [](const Clip* x, const Clip* y) { return x->start < y->start; });
                    int moved = 0;
                    Micros before = 0; // where the track ended, so the time closed is how much earlier it ends now
                    for (const Clip* c : order) before = std::max(before, c->end());
                    Micros end = order.empty() ? 0 : order.front()->start;
                    // Clips on other tracks pinned to one that moves go with it, by as much.
                    std::map<std::string, Micros> follow;
                    for (Clip* c : order) {
                        if (c->start > end) {
                            keepPinned(*c);
                            const Micros by = end - c->start;
                            for (const auto& o : partnersOf(p, *c)) follow.try_emplace(o, by);
                            c->start = end;
                            ++moved;
                        }
                        end = std::max(end, c->end());
                    }
                    if (moved == 0) refuse("this track has no gaps between its clips");
                    std::vector<Taken> others;
                    for (const auto& [id, by] : follow) {
                        if (clipById(p, id).track == &t) continue; // already closed up with this track
                        keepPinned(clipById(p, id).clip());
                        others.push_back(takeOut(p, id));
                        others.back().clip.start = std::max<Micros>(0, others.back().clip.start + by);
                    }
                    for (Taken& o : others) place(*o.track, std::move(o.clip));
                    return Json{{"moved", moved}, {"closed", toSeconds(before - end)}};
                });
                r.label = "Close gaps";
                return r;
            });

    bus.add({"track.delete", "Delete a track and every clip on it",
             schema(R"({"type":"object","properties":{"track":{"type":"string"}},"required":["track"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    const std::string id = a["track"].get<std::string>();
                    const Track& t = trackById(p, id);
                    const auto it = std::find_if(p.tracks.begin(), p.tracks.end(), [&](const Track& x) { return &x == &t; });
                    const std::size_t clips = it->clips.size();
                    freezeSlots(p);
                    p.tracks.erase(std::find_if(p.tracks.begin(), p.tracks.end(), [&](const Track& x) { return x.id == id; }));
                    return Json{{"clipsDeleted", clips}};
                });
                r.label = "Delete track";
                return r;
            });

    bus.add({"track.move", "Move a track to index `to` (0 is drawn at the back), or one place `by` -1 (back) or 1 (front)",
             schema(R"({"type":"object","properties":{"track":{"type":"string"},"to":{"type":"integer","minimum":0},
                        "by":{"enum":[-1,1]}},"required":["track"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    const std::string id = a["track"].get<std::string>();
                    const Track& t = trackById(p, id);
                    const auto from = static_cast<std::size_t>(&t - p.tracks.data());
                    if (a.contains("to") == a.contains("by")) refuse("give either to or by");
                    std::int64_t to = a.contains("to") ? a["to"].get<std::int64_t>() : static_cast<std::int64_t>(from) + a["by"].get<int>();
                    to = std::clamp<std::int64_t>(to, 0, static_cast<std::int64_t>(p.tracks.size()) - 1);
                    if (static_cast<std::size_t>(to) == from) refuse("the track is already there");
                    freezeSlots(p);
                    Track moving = std::move(p.tracks[from]);
                    p.tracks.erase(p.tracks.begin() + static_cast<std::ptrdiff_t>(from));
                    p.tracks.insert(p.tracks.begin() + static_cast<std::ptrdiff_t>(to), std::move(moving));
                    checkDivider(p);
                    return Json{{"id", p.tracks[static_cast<std::size_t>(to)].id}, {"index", to}};
                });
                r.label = "Move track";
                return r;
            });

    bus.add({"clip.add", "Add clip",
             schema(R"({"type":"object","properties":{"track":{"type":"string"},"media":{"type":"string"},
                        "start":{"type":"number","minimum":0},"in":{"type":"number","minimum":0,"default":0},
                        "duration":{"type":"number","minimum":0.001}},"required":["track","media","start"],
                        "additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Track& t = trackById(p, a["track"].get<std::string>());
                    const Media* m = p.findMedia(a["media"].get<std::string>());
                    if (m == nullptr) refuse("no media " + a["media"].get<std::string>());
                    Clip c;
                    c.media = m->id;
                    c.start = toMicros(a["start"]);
                    c.in = toMicros(a["in"]);
                    if (c.in >= m->duration) refuse("in point is past the end of " + m->id);
                    c.duration = a.contains("duration") ? toMicros(a["duration"]) : m->duration - c.in;
                    if (c.in + c.duration > m->duration) refuse("clip runs past the end of " + m->id);
                    c.id = newId(p, 'c');
                    Json out = clipJson(c);
                    const std::string id = c.id;
                    place(t, std::move(c));
                    // A recording that saved its cursor brings its mouse actions, linked, on a track of their own.
                    if (const std::string mouse = addMouseClip(p, id); !mouse.empty()) {
                        out = clipJson(clipById(p, id).clip());
                        out["mouse"] = mouse;
                    }
                    return out;
                });
            });

    bus.add({"clip.move", "Move clip; the clips linked to it move by as much, each on its own track. Refused for a clip pinned "
                          "to the timeline (clip.pin), or linked to one",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"start":{"type":"number","minimum":0},
                        "track":{"type":"string"}},"required":["clip","start"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    const std::string id = a["clip"].get<std::string>();
                    if (const auto attached = findAttached(p, id)) {
                        // Along its clip: it starts somewhere in it.
                        const Clip& host = attached->host();
                        if (a.contains("track")) refuse(id + " is attached to " + host.id + ": it stays on that clip");
                        const Micros start = std::max<Micros>(0, toMicros(a["start"]) - host.start);
                        if (start > host.duration - kMinClip) refuse(id + " would start after " + host.id + " ends");
                        Json& e = attached->entry();
                        setAttachedTimes(e, start, attachedDuration(e));
                        return attachedJson(*attached);
                    }
                    const ClipRef ref = clipById(p, id);
                    const Micros delta = toMicros(a["start"]) - ref.clip().start;
                    const std::vector<std::string> partners = partnersOf(p, ref.clip());
                    Track& to = a.contains("track") ? trackById(p, a["track"].get<std::string>()) : *ref.track;
                    if (delta != 0 || &to != ref.track) keepPinned(ref.clip());
                    if (&to != ref.track) freezeSlots(p);
                    if (delta != 0)
                        for (const auto& o : partners) keepPinned(clipById(p, o).clip());
                    // All of them off their tracks first, so they cannot be in each other's way.
                    Taken self = takeOut(p, id);
                    std::vector<Taken> others;
                    for (const auto& o : partners) others.push_back(takeOut(p, o));
                    self.clip.start += delta;
                    Json out = clipJson(self.clip);
                    place(to, std::move(self.clip));
                    for (Taken& o : others) {
                        o.clip.start += delta;
                        if (o.clip.start < 0) refuse(o.clip.id + ", linked to this clip, would start before 0 s");
                        place(*o.track, std::move(o.clip));
                    }
                    return out;
                });
            });

    bus.add({"clip.duplicate", "Duplicate clip: a copy with everything the clip has (its keyframes, sound, callout text ...), "
                               "starting where the clip ends unless `start` says otherwise, on the same track unless `track` does",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"start":{"type":"number","minimum":0},
                        "track":{"type":"string"}},"required":["clip"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    const ClipRef ref = clipById(p, a["clip"].get<std::string>());
                    Clip c = ref.clip();
                    const Clip original = c;
                    Track& to = a.contains("track") ? trackById(p, a["track"].get<std::string>()) : *ref.track;
                    c.start = a.contains("start") ? toMicros(a["start"]) : c.end();
                    c.id = newId(p, 'c');
                    renewGroupIds(p, c);
                    renewAttached(p, c);
                    c.link.clear(); // a copy is linked to nothing
                    c.unlinked = false;
                    c.timePinned = false;
                    // A screen clip's copy gets a copy of its mouse actions (as they are drawn), linked to it.
                    const Clip* mouse = nullptr;
                    if (original.plugin.empty() && original.linked())
                        for (const Track& t : p.tracks)
                            for (const Clip& o : t.clips)
                                if (mouse == nullptr && o.plugin == kMousePlugin && o.linked() && o.link == original.link && o.media == original.media)
                                    mouse = &o;
                    std::optional<Clip> mouseCopy;
                    if (mouse != nullptr) {
                        mouseCopy = *mouse;
                        mouseCopy->id = newId(p, 'c');
                        mouseCopy->start = std::max<Micros>(0, mouse->start + (c.start - original.start));
                        mouseCopy->timePinned = false;
                        mouseCopy->unlinked = false;
                        c.link = mouseCopy->link = newId(p, 'k');
                    } else if (c.params.is_object()) {
                        c.params.erase("mouseTrack"); // its own mouse actions, if its recording saved them
                    }
                    Json out = clipJson(c);
                    const std::string id = c.id;
                    place(to, std::move(c));
                    const std::size_t at = trackIndex(p, &to);
                    if (mouseCopy) placeMouse(p, std::move(*mouseCopy), at);
                    else if (to.kind == "video") addMouseClip(p, id);
                    return out;
                });
                r.label = "Duplicate clip";
                return r;
            });

    bus.add({"clip.get", "A clip as the project file keeps it, and the id of the track it is on: what clip.paste takes, so a copy "
                         "can be put back after the clip itself is gone",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"}},"required":["clip"],"additionalProperties":false})"), false},
            [&p](const Json& a) {
                const ClipRef ref = clipById(p, a["clip"].get<std::string>());
                CommandResult r;
                r.value = {{"clip", clipJson(ref.clip())}, {"track", ref.track->id}};
                return r;
            });

    bus.add({"clip.paste", "Paste a clip from clip.get (a copy, or one cut away) on `track` at `start` (seconds; where it was unless "
                           "given). The copy gets a new id and keeps everything the clip had",
             schema(R"({"type":"object","properties":{"clip":{"type":"object"},"track":{"type":"string"},
                        "start":{"type":"number","minimum":0}},"required":["clip","track"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    Clip c;
                    try {
                        c = clipFromJson(a["clip"]);
                    } catch (const std::exception& e) {
                        refuse(std::string("not a clip from clip.get: ") + e.what());
                    }
                    if (c.duration < kMinClip) refuse("the clip is shorter than 1 ms");
                    if (mediaTimed(c)) {
                        const Media& m = mediaFor(p, c);
                        if (c.in < 0 || c.in >= m.duration) refuse("the clip starts past the end of " + m.id);
                    }
                    Track& to = trackById(p, a["track"].get<std::string>());
                    if (a.contains("start")) c.start = toMicros(a["start"]);
                    c.id = newId(p, 'c');
                    if (c.plugin == kGroupPlugin) {
                        std::vector<Track> inner;
                        try {
                            inner = groupTracks(c);
                        } catch (const std::exception& e) {
                            refuse(e.what());
                        }
                        forEachClipDeep(inner, [&](const Clip& x) {
                            if (x.plugin.empty()) (void)mediaFor(p, x);
                        });
                        renewGroupIds(p, c);
                    }
                    renewAttached(p, c);
                    c.link.clear(); // a pasted clip is linked to nothing
                    c.unlinked = false;
                    c.timePinned = false;
                    if (c.plugin.empty() && c.params.is_object()) c.params.erase("mouseTrack"); // gets mouse actions of its own
                    Json out = clipJson(c);
                    const std::string id = c.id;
                    const bool video = to.kind == "video";
                    place(to, std::move(c));
                    if (video) addMouseClip(p, id);
                    return out;
                });
                r.label = "Paste clip";
                return r;
            });

    bus.add({"clip.trim", "Trim clip; the clips linked to it have the same edge moved by as much (each as far as its media goes). "
                          "The start of a clip pinned to the timeline stays where it is",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"edge":{"enum":["start","end"]},
                        "to":{"type":"number","minimum":0}},"required":["clip","edge","to"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    const std::string id = a["clip"].get<std::string>();
                    const bool startEdge = a["edge"] == "start";
                    const Micros to = toMicros(a["to"]);
                    if (const auto attached = findAttached(p, id)) {
                        // Its start stays in its clip; its end may run past the clip's.
                        const Clip& host = attached->host();
                        Json& e = attached->entry();
                        const Micros start = host.start + attachedStart(e), end = start + attachedDuration(e);
                        const Micros from = startEdge ? std::clamp(to, host.start, host.end() - kMinClip) : start;
                        const Micros until = startEdge ? end : to;
                        if (until - from < kMinClip) refuse("trim would leave less than 1 ms");
                        setAttachedTimes(e, from - host.start, until - from);
                        return attachedJson(*attached);
                    }
                    const ClipRef ref = clipById(p, id);
                    const Micros delta = to - (startEdge ? ref.clip().start : ref.clip().end());
                    const std::vector<std::string> partners = partnersOf(p, ref.clip());
                    if (startEdge && delta != 0) {
                        keepPinned(ref.clip());
                        for (const auto& o : partners) keepPinned(clipById(p, o).clip());
                    }
                    Taken self = takeOut(p, id);
                    std::vector<Taken> others;
                    for (const auto& o : partners) others.push_back(takeOut(p, o));
                    trimClip(p, self.clip, startEdge, to, false);
                    Json out = clipJson(self.clip);
                    place(*self.track, std::move(self.clip));
                    for (Taken& o : others) {
                        trimClip(p, o.clip, startEdge, (startEdge ? o.clip.start : o.clip.end()) + delta, true);
                        place(*o.track, std::move(o.clip));
                    }
                    return out;
                });
            });

    bus.add({"clip.split", "Split clip; the clips linked to it that play at `at` split there too, and the right halves stay "
                           "linked to each other",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"at":{"type":"number","minimum":0}},
                        "required":["clip","at"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    const std::string id = a["clip"].get<std::string>();
                    const Micros at = toMicros(a["at"]);
                    const ClipRef ref = clipById(p, id);
                    {
                        const Clip& c = ref.clip();
                        if (at - c.start < kMinClip || c.end() - at < kMinClip) refuse("split point must be inside the clip");
                    }
                    std::vector<std::string> ids{id};
                    for (const auto& o : partnersOf(p, ref.clip())) {
                        const ClipRef partner = clipById(p, o);
                        const Clip& c = partner.clip();
                        if (at - c.start >= kMinClip && c.end() - at >= kMinClip) ids.push_back(o);
                    }
                    const std::string rightLink = ref.clip().linked() ? newId(p, 'k') : ref.clip().link;
                    Json out;
                    for (const auto& cid : ids) {
                        const ClipRef r = clipById(p, cid);
                        Clip& first = r.clip();
                        Clip second = first;
                        second.id = newId(p, 'c');
                        second.start = at;
                        second.in = first.sourceAt(at);
                        second.duration = first.end() - at;
                        second.fadeIn = 0;
                        renewGroupIds(p, second);
                        if (first.linked()) second.link = rightLink;
                        if (second.params.is_object()) second.params.erase("transition"); // it stays at the clip's start
                        divideAttached(first, &first, &second, at - first.start, at - first.start);
                        if (first.params.is_object()) first.params.erase("transitionOut"); // and this one at its end
                        // A caption's timed words go with the half they are spoken in.
                        if (const std::vector<CaptionWord> words = captionWords(first); !words.empty()) {
                            std::vector<CaptionWord> left, right;
                            for (const CaptionWord& w : words) (w.start < at ? left : right).push_back(w);
                            if (!left.empty() && !right.empty()) {
                                setCaptionWords(second, right);
                                setCaptionWords(first, left);
                            }
                        }
                        first.duration = at - first.start;
                        first.fadeOut = 0;
                        if (cid == id) out = {{"left", first.id}, {"right", second.id}};
                        place(*r.track, std::move(second));
                    }
                    return out;
                });
            });

    bus.add({"clip.delete", "Delete clip, and the clips linked to it; with ripple, the clips after each one on its track move "
                            "earlier to close the gap (refused when one of those is pinned to the timeline)",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"ripple":{"type":"boolean","default":false}},
                        "required":["clip"],"additionalProperties":false})")},
            [&p](const Json& a) {
                const bool ripple = a.value("ripple", false);
                CommandResult r = changing(p, [&] {
                    const std::string id = a["clip"].get<std::string>();
                    if (const auto attached = findAttached(p, id)) {
                        Clip& host = attached->host();
                        Json& list = host.params["attached"];
                        list.erase(list.begin() + static_cast<std::ptrdiff_t>(attached->index));
                        tidyAttached(host);
                        return Json{{"moved", 0}, {"deleted", 1}};
                    }
                    std::vector<std::string> ids{id};
                    for (const auto& o : partnersOf(p, clipById(p, id).clip())) ids.push_back(o);
                    int moved = 0;
                    // Every track closes up by the clip's own length, so what follows on the tracks of the clips
                    // pinned to it stays in step with what follows it.
                    const Micros length = clipById(p, id).clip().duration;
                    for (const auto& cid : ids) {
                        Taken gone = takeOut(p, cid);
                        if (!ripple) continue;
                        for (Clip& c : gone.track->clips) {
                            if (c.start < gone.clip.end()) continue;
                            keepPinned(c);
                            c.start -= length;
                            ++moved;
                            if (c.start < 0) refuse("the clips after " + cid + " would move before 0 s: unlink it to delete it alone");
                        }
                        for (std::size_t i = 1; i < gone.track->clips.size(); ++i) {
                            if (gone.track->clips[i].start < gone.track->clips[i - 1].end())
                                refuse("closing the gap would overlap clips on " + gone.track->id + ": unlink " + cid + " to delete it alone");
                        }
                    }
                    return Json{{"moved", moved}, {"deleted", static_cast<int>(ids.size())}};
                });
                if (ripple) r.label = "Ripple delete clip";
                return r;
            });

    // Links a clip to the rest of its take again, or unlinks it.
    const auto setLinked = [&p](const std::string& id, bool link) {
        CommandResult r = changing(p, [&] {
            Clip& c = clipById(p, id).clip();
            if (c.link.empty()) refuse(c.id + " is not linked to anything");
            if (c.unlinked == !link) refuse(c.id + (link ? " is already linked" : " is already unlinked"));
            c.unlinked = !link;
            return clipJson(c);
        });
        r.label = link ? "Link clip" : "Unlink clip";
        return r;
    };

    bus.add({"clip.set-link", "Link a clip to the rest of its take again (linked: true), or unlink it (false) so it moves, trims "
                              "and splits on its own. Only a clip that was linked (one with a link) can be",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"linked":{"type":"boolean"}},
                        "required":["clip","linked"],"additionalProperties":false})")},
            [setLinked](const Json& a) { return setLinked(a["clip"].get<std::string>(), a["linked"].get<bool>()); });

    bus.add({"clip.pin", "Pin a clip to the timeline (timeline: true), so its place in time is kept, or on the canvas (canvas: "
                         "true), so its place on the picture is kept; false unpins it. (`pinned` is the old name of "
                         "clip.set-link's `linked`, kept for scripts written before clips were linked)",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"timeline":{"type":"boolean"},
                        "canvas":{"type":"boolean"},"pinned":{"type":"boolean"}},
                        "required":["clip"],"additionalProperties":false})")},
            [&p, setLinked](const Json& a) {
                if (a.contains("pinned")) {
                    if (a.contains("timeline") || a.contains("canvas")) refuse("give timeline or canvas, not pinned");
                    return setLinked(a["clip"].get<std::string>(), a["pinned"].get<bool>());
                }
                if (!a.contains("timeline") && !a.contains("canvas")) refuse("give timeline, canvas or both");
                CommandResult r = changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (a.contains("timeline")) c.timePinned = a["timeline"].get<bool>();
                    if (a.contains("canvas")) c.canvasPinned = a["canvas"].get<bool>();
                    return clipJson(c);
                });
                const bool on = a.value("timeline", false) || a.value("canvas", false);
                const std::string where = a.contains("timeline") && a.contains("canvas") ? "" : a.contains("timeline") ? " to the timeline" : " on the canvas";
                r.label = (on ? "Pin clip" : "Unpin clip") + where;
                return r;
            });

    bus.add({"clip.link", "Link clips to each other (two or more, on different tracks): from then on moving, trimming, splitting, "
                          "deleting or changing the speed of one does the same to the others. Each leaves what it was linked to",
             schema(R"({"type":"object","properties":{"clips":{"type":"array","items":{"type":"string"},"minItems":2}},
                        "required":["clips"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    const std::string link = newId(p, 'k');
                    for (const auto& id : a["clips"]) {
                        Clip& c = clipById(p, id.get<std::string>()).clip();
                        c.link = link;
                        c.unlinked = false;
                    }
                    return Json{{"link", link}};
                });
                r.label = "Link clips";
                return r;
            });

    bus.add({"timeline.cut",
             "Cut a stretch of time out of the whole timeline and close the gap: on every track (video, sound, callouts, "
             "zooms, captions) what lies between from and to is removed and everything after moves earlier. Cutting "
             "out a caption's time is how to edit by transcript",
             schema(R"({"type":"object","properties":{"from":{"type":"number","minimum":0},"to":{"type":"number","minimum":0}},
                        "required":["from","to"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    const Micros from = toMicros(a["from"]);
                    const Micros to = toMicros(a["to"]);
                    if (to - from < kMinClip) refuse("to must be after from");
                    const Micros gap = to - from;
                    int cut = 0;
                    Relinker relink{p, {}};
                    for (auto& track : p.tracks) {
                        std::vector<Clip> kept;
                        for (Clip& c : track.clips) {
                            if (c.end() <= from) {
                                kept.push_back(std::move(c));
                                continue;
                            }
                            keepPinned(c);
                            if (c.start >= to) {
                                c.start -= gap;
                                kept.push_back(std::move(c));
                                continue;
                            }
                            ++cut;
                            // A caption with timed words stays one caption: the words spoken in the cut go, the
                            // rest close up, and its text follows. With no word left, it goes.
                            if (std::vector<CaptionWord> words = captionWords(c); !words.empty()) {
                                std::vector<CaptionWord> keep;
                                for (CaptionWord& w : words) {
                                    if (w.end <= from) {
                                        keep.push_back(std::move(w));
                                    } else if (w.start >= to) {
                                        w.start -= gap;
                                        w.end -= gap;
                                        keep.push_back(std::move(w));
                                    }
                                }
                                const Micros start = std::min(c.start, from);
                                const Micros end = c.end() > to ? c.end() - gap : std::min(c.end(), from);
                                if (keep.empty() || end - start < kMinClip) continue;
                                c.start = start;
                                c.duration = end - start;
                                setCaptionWords(c, keep);
                                kept.push_back(std::move(c));
                                continue;
                            }
                            const bool hasLeft = from - c.start >= kMinClip;
                            const bool hasRight = c.end() - to >= kMinClip;
                            if (hasRight) {
                                Clip right = c;
                                if (hasLeft) {
                                    right.id = newId(p, 'c');
                                    right.link = relink(c.link);
                                    renewGroupIds(p, right);
                                }
                                right.in = c.sourceAt(to);
                                right.start = from;
                                right.duration = c.end() - to;
                                right.fadeIn = 0;
                                if (right.params.is_object()) right.params.erase("transition");
                                divideAttached(c, hasLeft ? &c : nullptr, &right, from - c.start, to - c.start);
                                if (hasLeft) {
                                    Clip left = std::move(c);
                                    left.duration = from - left.start;
                                    left.fadeOut = 0;
                                    if (left.params.is_object()) left.params.erase("transitionOut");
                                    kept.push_back(std::move(left));
                                }
                                kept.push_back(std::move(right));
                            } else if (hasLeft) {
                                c.duration = from - c.start;
                                divideAttached(Clip(c), &c, nullptr, from - c.start, to - c.start);
                                c.fadeOut = 0;
                                if (c.params.is_object()) c.params.erase("transitionOut");
                                kept.push_back(std::move(c));
                            }
                        }
                        track.clips = std::move(kept);
                    }
                    // Markers in the cut land where it was; later ones move with the clips.
                    for (Marker& k : p.markers) {
                        if (k.at >= to) k.at -= gap;
                        else if (k.at > from) k.at = from;
                    }
                    return Json{{"removed", toSeconds(gap)}, {"clipsCut", cut}};
                });
            });

    bus.add({"timeline.insert",
             "Put time into the whole timeline at `at`: on every track what starts there or later moves later by "
             "`duration`; video and sound playing there are split around a gap, and callouts, captions and zooms "
             "showing there stay up longer. Markers there or later move too. The opposite of timeline.cut",
             schema(R"({"type":"object","properties":{"at":{"type":"number","minimum":0},
                        "duration":{"type":"number","minimum":0.01,"maximum":3600}},
                        "required":["at","duration"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    const Micros at = toMicros(a["at"]);
                    const Micros d = toMicros(a["duration"]);
                    if (at >= p.duration()) refuse("at is past the end of the timeline: there is nothing to move");
                    insertTime(p, at, d, false, nullptr);
                    return Json{{"inserted", toSeconds(d)}};
                });
                r.label = "Insert time";
                return r;
            });

    bus.add({"callout.add", "Add a callout (a speech bubble with an arrow) on an overlay track",
             schema((std::string(R"({"type":"object","properties":{"start":{"type":"number","minimum":0},
                        "duration":{"type":"number","minimum":0.001,"default":3},"track":{"type":"string"},)") +
                     kCalloutParams + R"(},"required":["start"],"additionalProperties":false})")
                        .c_str())},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip c;
                    c.plugin = "callout";
                    c.params = calloutParams(a);
                    if (!c.params.contains("text")) c.params["text"] = "Note";
                    c.start = toMicros(a["start"]);
                    c.duration = toMicros(a["duration"]);
                    Track& t = a.contains("track") ? trackById(p, a["track"].get<std::string>()) : overlayTrack(p, c.start, c.end());
                    c.id = newId(p, 'c');
                    Json out = clipJson(c);
                    out["track"] = t.id;
                    place(t, std::move(c));
                    return out;
                });
            });

    bus.add({"callout.set", "Change a callout's text, position, target, colours or size",
             schema((std::string(R"({"type":"object","properties":{"clip":{"type":"string"},)") + kCalloutParams +
                     R"(},"required":["clip"],"additionalProperties":false})")
                        .c_str())},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (c.plugin != "callout") refuse(c.id + " is not a callout");
                    keepPlaced(c, a, {"x", "y", "targetX", "targetY"});
                    c.params.update(calloutParams(a));
                    return clipJson(c);
                });
            });

    bus.add({"annotation.add",
             "Add an annotation on an overlay track: a step number (a numbered circle), a highlight (dims all but a rectangle), "
             "an arrow, a blur, a callout, a title card or a lower third (a name and a line under it). params are in 1920x1080 canvas pixels; leave any out for the plugin's default",
             schema(R"({"type":"object","properties":{"kind":{"type":"string","enum":["step","highlight","arrow","blur","callout","title","lower-third","model","template"]},
                        "start":{"type":"number","minimum":0},"duration":{"type":"number","minimum":0.001,"default":3},
                        "track":{"type":"string"},"params":{"type":"object"}},"required":["kind","start"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    const std::string kindName = a["kind"].get<std::string>();
                    const AnnotationKind& kind = annotationKind(kindName);
                    Clip c;
                    c.plugin = kind.plugin;
                    c.params = annotationParams(kind, a.value("params", Json::object()));
                    if (c.plugin == "callout" && !c.params.contains("text")) c.params["text"] = "Note";
                    if (c.plugin == "step" && !c.params.contains("number")) {
                        // The next number: one more than the step numbers already in the project.
                        int steps = 0;
                        for (const auto& t : p.tracks)
                            for (const auto& other : t.clips) steps += other.plugin == "step" ? 1 : 0;
                        c.params["number"] = std::to_string(steps + 1);
                    }
                    c.start = toMicros(a["start"]);
                    c.duration = toMicros(a.value("duration", Json(3.0)));
                    Track& t = a.contains("track") ? trackById(p, a["track"].get<std::string>()) : overlayTrack(p, c.start, c.end());
                    c.id = newId(p, 'c');
                    Json out = clipJson(c);
                    out["track"] = t.id;
                    place(t, std::move(c));
                    return out;
                });
            });

    bus.add({"overlay.add",
             "Add a clip of any plugin (a built-in one or one added with plugins.install) on an overlay track. params go "
             "to the plugin as they are; the plugin's manifest supplies defaults for the rest",
             schema(R"({"type":"object","properties":{"plugin":{"type":"string","minLength":1,"maxLength":64},
                        "start":{"type":"number","minimum":0},"duration":{"type":"number","minimum":0.001,"default":3},
                        "track":{"type":"string"},"params":{"type":"object"}},"required":["plugin","start"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    const std::string plugin = a["plugin"].get<std::string>();
                    if (plugin.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos)
                        refuse("a plugin name has only letters, digits, - and _");
                    if (plugin == "zoom" || plugin == "caption" || plugin == "filter" || plugin == kGroupPlugin) refuse(plugin + " has its own commands");
                    Clip c;
                    c.plugin = plugin;
                    c.params = a.value("params", Json::object());
                    if (c.params.dump().size() > 16384) refuse("params are too large");
                    c.start = toMicros(a["start"]);
                    c.duration = toMicros(a.value("duration", Json(3.0)));
                    Track& t = a.contains("track") ? trackById(p, a["track"].get<std::string>()) : overlayTrack(p, c.start, c.end());
                    c.id = newId(p, 'c');
                    Json out = clipJson(c);
                    out["track"] = t.id;
                    place(t, std::move(c));
                    return out;
                });
            });

    bus.add({"annotation.set", "Change an annotation's params (any step number, highlight, arrow or callout); the rest stay as they are",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"params":{"type":"object"}},
                        "required":["clip","params"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (c.plugin.empty() || c.plugin == "zoom" || c.plugin == "caption" || c.plugin == "filter") refuse(c.id + " is not an annotation");
                    keepPlaced(c, a["params"], {"x", "y", "targetX", "targetY", "endX", "endY"});
                    c.params.update(annotationParams(annotationKind(c.plugin), a["params"]));
                    return clipJson(c);
                });
            });

    bus.add({"clip.set-speed",
             "Play a media clip faster or slower: speed 2 plays it twice as fast, so it takes half as long on the "
             "timeline. It keeps its start and the part of the media it shows; the clips after it on its track move "
             "by the change in length, so they stay where they were relative to it. The media clips pinned to it get the "
             "same speed, so they stay in step",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"speed":{"type":"number","minimum":0.25,"maximum":16}},
                        "required":["clip","speed"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    const double speed = a["speed"].get<double>();
                    const std::string id = a["clip"].get<std::string>();
                    {
                        const ClipRef speedTarget = clipById(p, id);
                        const Clip& c = speedTarget.clip();
                        if (!mediaTimed(c)) refuse(c.id + " is not a media clip");
                        if (c.freeze) refuse(c.id + " is a freeze frame: it has no speed");
                    }
                    for (const auto& o : partnersOf(p, clipById(p, id).clip())) {
                        const ClipRef ref = clipById(p, o);
                        Clip& c = ref.clip();
                        if (!mediaTimed(c) || c.freeze) continue;
                        const Micros source = c.sourceSpan(c.duration);
                        const Micros oldEnd = c.end();
                        const Micros duration = std::max<Micros>(kMinClip, static_cast<Micros>(std::llround(static_cast<double>(source) / speed)));
                        const Micros change = duration - c.duration;
                        c.speed = speed;
                        c.duration = duration;
                        c.fadeIn = std::min(c.fadeIn, duration);
                        c.fadeOut = std::min(c.fadeOut, duration);
                        for (std::size_t i = ref.index + 1; i < ref.track->clips.size(); ++i) {
                            if (ref.track->clips[i].start >= oldEnd) ref.track->clips[i].start += change;
                        }
                    }
                    const ClipRef ref = clipById(p, id);
                    Clip& c = ref.clip();
                    const Micros source = c.sourceSpan(c.duration);
                    const Micros oldEnd = c.end();
                    const Micros duration = std::max<Micros>(kMinClip, static_cast<Micros>(std::llround(static_cast<double>(source) / speed)));
                    const Micros change = duration - c.duration;
                    c.speed = speed;
                    c.duration = duration;
                    // Fades and transitions are timeline lengths: keep them inside the clip.
                    c.fadeIn = std::min(c.fadeIn, duration);
                    c.fadeOut = std::min(c.fadeOut, duration);
                    for (std::size_t i = ref.index + 1; i < ref.track->clips.size(); ++i) {
                        if (ref.track->clips[i].start >= oldEnd) ref.track->clips[i].start += change;
                    }
                    return clipJson(ref.track->clips[ref.index]);
                });
            });

    bus.add({"clip.freeze",
             "Hold the picture of a video clip at `at` for `duration` seconds: time is put in at `at` on every track. "
             "Video clips playing there are split around a freeze frame of their picture; sound playing there is split "
             "around silence; callouts, captions and zooms showing there stay up longer; everything later moves later",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"at":{"type":"number","minimum":0},
                        "duration":{"type":"number","minimum":0.1,"maximum":60,"default":2}},
                        "required":["clip","at"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    const ClipRef ref = clipById(p, a["clip"].get<std::string>());
                    const Clip& target = ref.clip();
                    const Micros at = toMicros(a["at"]);
                    const Micros d = toMicros(a.value("duration", Json(2.0)));
                    const auto showsVideo = [&p](const Clip& c) {
                        const Media* m = c.plugin.empty() ? p.findMedia(c.media) : nullptr;
                        return m != nullptr && m->video;
                    };
                    if (!showsVideo(target)) refuse(target.id + " has no picture to freeze");
                    if (at <= target.start || at >= target.end()) refuse("at must be inside the clip, after its start");
                    const std::string frozen = insertTime(p, at, d, true, ref.track);
                    return Json{{"freeze", frozen}, {"duration", toSeconds(d)}};
                });
                r.label = "Freeze frame";
                return r;
            });

    bus.add({"clip.set-audio", "Change a clip's volume (1 as recorded, 0 silent, up to 4), its fade in and fade out (seconds), its noise removal (0 off, up to 1), "
                               "or whether transcriptions include it (transcribe)",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"volume":{"type":"number","minimum":0,"maximum":4},
                        "fadeIn":{"type":"number","minimum":0},"fadeOut":{"type":"number","minimum":0},
                        "denoise":{"type":"number","minimum":0,"maximum":1},"duck":{"type":"boolean"},
                        "clarity":{"type":"number","minimum":0,"maximum":1},"transcribe":{"type":"boolean"}},
                        "required":["clip"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (!c.plugin.empty()) refuse(c.id + " has no sound (it is a " + c.plugin + ")");
                    const Micros fadeIn = a.contains("fadeIn") ? toMicros(a["fadeIn"]) : c.fadeIn;
                    const Micros fadeOut = a.contains("fadeOut") ? toMicros(a["fadeOut"]) : c.fadeOut;
                    if (fadeIn + fadeOut > c.duration) refuse("the fades are longer than the clip (" + std::to_string(toSeconds(c.duration)) + " s)");
                    if (a.contains("volume")) c.volume = a["volume"].get<double>();
                    if (a.contains("denoise")) c.denoise = a["denoise"].get<double>();
                    if (a.contains("clarity")) c.clarity = a["clarity"].get<double>();
                    if (a.contains("duck")) c.duck = a["duck"].get<bool>();
                    // Left out of transcriptions (captions.transcribe over the timeline or a range).
                    if (a.contains("transcribe")) {
                        if (!c.params.is_object()) c.params = Json::object();
                        if (a["transcribe"].get<bool>()) c.params.erase("noTranscribe");
                        else c.params["noTranscribe"] = true;
                    }
                    c.fadeIn = fadeIn;
                    c.fadeOut = fadeOut;
                    return clipJson(c);
                });
            });

    bus.add({"clip.set-sound-fx",
             "Set a clip's sound effects, run in order on its whole sound: [{id, params, off}] with ids from the audio "
             "editor's effects (reverb, echo, eq10, ...; generators and effects that change the length are not used). "
             "Params left out take their defaults; off: kept but not heard. An empty list takes them all away",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},
                        "effects":{"type":"array","items":{"type":"object","properties":{"id":{"type":"string","minLength":1},
                          "params":{"type":"object"},"off":{"type":"boolean"}},"required":["id"]}}},
                        "required":["clip","effects"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (!c.plugin.empty()) refuse(c.id + " has no sound (it is a " + c.plugin + ")");
                    c.soundFx = soundFxFromJson(a["effects"]);
                    return clipJson(c);
                });
            });

    bus.add({"clip.add-sound-fx",
             "Add a sound effect to the end of a clip's effects (see clip.set-sound-fx)",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"effect":{"type":"string","minLength":1},
                        "params":{"type":"object"}},"required":["clip","effect"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (!c.plugin.empty()) refuse(c.id + " has no sound (it is a " + c.plugin + ")");
                    if (!c.soundFx.is_array()) c.soundFx = Json::array();
                    if (c.soundFx.size() >= 32) refuse(c.id + " already has 32 sound effects");
                    Json one = {{"id", a["effect"]}, {"params", a.value("params", Json::object())}};
                    Json list = c.soundFx;
                    list.push_back(std::move(one));
                    c.soundFx = soundFxFromJson(list);
                    return clipJson(c);
                });
            });

    bus.add({"clip.separate-audio",
             "Put a video clip's sound on an audio track of its own, as a clip at the same time that can be moved, trimmed "
             "and changed on its own; the video clip goes silent. The sound goes on the first audio track free there, or a "
             "new one",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"}},"required":["clip"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    const std::string id = a["clip"].get<std::string>();
                    const ClipRef ref = clipById(p, id);
                    if (ref.track->kind != "video") refuse(id + " is not on a video track");
                    Clip& video = ref.clip();
                    const Media& m = mediaFor(p, video);
                    if (!m.audio) refuse(id + " has no sound");
                    if (video.volume == 0) refuse(id + " is silent: its sound may already be on its own track");
                    // The picture and its sound stay pinned together (to the rest of the take, when pinned to one).
                    if (video.link.empty()) video.link = newId(p, 'k');
                    Clip sound = video;
                    sound.id = newId(p, 'c');
                    sound.params = Json::object(); // keyframes, cursor and transitions are the picture's
                    const std::string trackName = ref.track->name;
                    video.volume = 0;
                    video.fadeIn = 0;
                    video.fadeOut = 0;
                    video.denoise = 0;
                    video.clarity = 0;
                    video.soundFx = Json::array();
                    Track* target = nullptr;
                    for (auto& t : p.tracks) {
                        if (t.kind != "audio") continue;
                        const bool free = std::none_of(t.clips.begin(), t.clips.end(),
                                                       [&](const Clip& c) { return sound.start < c.end() && c.start < sound.end(); });
                        if (free) {
                            target = &t;
                            break;
                        }
                    }
                    if (target == nullptr) {
                        Track t;
                        t.id = newId(p, 't');
                        t.kind = "audio";
                        t.name = trackName.empty() ? "Sound" : trackName + " sound";
                        target = &insertBeforeDivider(p, std::move(t));
                    }
                    const Json out = {{"clip", sound.id}, {"track", target->id}};
                    place(*target, std::move(sound));
                    return out;
                });
                r.label = "Separate audio";
                return r;
            });

    bus.add({"clip.set-keyframe",
             "Set a keyframe on a video clip at timeline time `at`: where its picture is (x, y: canvas pixels its centre moves), "
             "its scale, opacity and rotation (degrees). Values not given are what the clip shows there now; a keyframe "
             "already at that time is changed. Between keyframes the picture eases from one to the next; `ease` says how it "
             "leaves this one (smooth, linear or hold). sx and sy stretch it across and down on top of scale; corners pulls "
             "each corner (top-left, top-right, bottom-right, bottom-left, x then y) off its place, as fractions of its size. "
             "With mode \"clip\" the change goes to the whole clip instead: without keyframes it holds for the whole clip "
             "(one keyframe); with them, every keyframe moves by the same change, so the animation is kept",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"at":{"type":"number","minimum":0},
                        "x":{"type":"number","minimum":-3840,"maximum":3840},"y":{"type":"number","minimum":-2160,"maximum":2160},
                        "scale":{"type":"number","minimum":0.05,"maximum":10},"opacity":{"type":"number","minimum":0,"maximum":1},
                        "rotation":{"type":"number","minimum":-360,"maximum":360},"ease":{"enum":["smooth","linear","hold"]},
                        "sx":{"type":"number","minimum":0.05,"maximum":20},"sy":{"type":"number","minimum":0.05,"maximum":20},
                        "corners":{"type":"array","items":{"type":"number","minimum":-0.45,"maximum":0.45}},
                        "mode":{"enum":["keyframe","clip"],"default":"keyframe"}},
                        "required":["clip","at"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (!c.plugin.empty()) refuse(c.id + " is a " + c.plugin + ", not a video clip");
                    keepPlaced(c, a, {"x", "y"});
                    const Micros at = toMicros(a["at"]);
                    if (at < c.start || at > c.end()) refuse("the keyframe must be inside the clip (" + std::to_string(toSeconds(c.start)) + " s to " +
                                                             std::to_string(toSeconds(c.end())) + " s)");
                    if (a.contains("corners") && a["corners"].size() != 8) refuse("corners takes 8 numbers: x and y for each of the 4 corners");
                    const Micros source = c.sourceAt(at);
                    std::vector<Keyframe> keys = keyframesOf(c);
                    const auto apply = [&a](Motion m) {
                        if (a.contains("x")) m.x = a["x"].get<double>();
                        if (a.contains("y")) m.y = a["y"].get<double>();
                        if (a.contains("scale")) m.scale = a["scale"].get<double>();
                        if (a.contains("opacity")) m.opacity = a["opacity"].get<double>();
                        if (a.contains("rotation")) m.rotation = a["rotation"].get<double>();
                        if (a.contains("sx")) m.sx = a["sx"].get<double>();
                        if (a.contains("sy")) m.sy = a["sy"].get<double>();
                        if (a.contains("corners"))
                            for (std::size_t i = 0; i < 8; ++i) m.corners[i] = a["corners"][i].get<double>();
                        return m;
                    };
                    if (a["mode"] == "clip") {
                        if (keys.empty()) {
                            Keyframe k{c.in, apply(Motion{})};
                            if (a.contains("ease")) k.ease = easeFrom(a["ease"].get<std::string>());
                            keys.push_back(k);
                        } else {
                            const Motion now = motionAt(keys, source);
                            const Motion wanted = apply(now);
                            for (Keyframe& k : keys) k.motion = shiftMotion(k.motion, now, wanted);
                        }
                        setKeyframes(c, std::move(keys));
                        return clipJson(c);
                    }
                    auto same = std::find_if(keys.begin(), keys.end(), [source](const Keyframe& k) { return std::llabs(k.at - source) < kKeyframeSnap; });
                    Keyframe k{source, motionAt(keys, source)};
                    if (same != keys.end()) {
                        k = *same;
                        keys.erase(same);
                    }
                    k.motion = apply(k.motion);
                    if (a.contains("ease")) k.ease = easeFrom(a["ease"].get<std::string>());
                    keys.push_back(k);
                    setKeyframes(c, std::move(keys));
                    return clipJson(c);
                });
                r.label = a["mode"] == "clip" ? "Transform clip" : "Set keyframe";
                return r;
            });

    bus.add({"clip.reset-motion",
             "Put a video clip's picture back where and how it was placed: with mode \"clip\" (the default), every keyframe "
             "and the crop go; with mode \"keyframe\", only the keyframe at timeline time `at` goes back to no move, size, "
             "stretch, turn or corner pull (and full opacity)",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"at":{"type":"number","minimum":0},
                        "mode":{"enum":["keyframe","clip"],"default":"clip"}},
                        "required":["clip"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (!c.plugin.empty()) refuse(c.id + " is a " + c.plugin + ", not a video clip");
                    if (!c.params.is_object()) c.params = Json::object();
                    if (a["mode"] == "clip") {
                        c.params.erase("keyframes");
                        c.params.erase("crop");
                        return clipJson(c);
                    }
                    if (!a.contains("at")) refuse("mode \"keyframe\" needs `at`");
                    const Micros at = toMicros(a["at"]);
                    if (at < c.start || at > c.end()) refuse("`at` must be inside the clip");
                    const Micros source = c.sourceAt(at);
                    std::vector<Keyframe> keys = keyframesOf(c);
                    auto same = std::find_if(keys.begin(), keys.end(), [source](const Keyframe& k) { return std::llabs(k.at - source) < kKeyframeSnap; });
                    if (same != keys.end()) {
                        same->motion = Motion{};
                    } else {
                        keys.push_back(Keyframe{source, Motion{}});
                    }
                    setKeyframes(c, std::move(keys));
                    return clipJson(c);
                });
                r.label = "Reset transform";
                return r;
            });

    bus.add({"clip.motion-preset",
             "Give a video clip a ready-made motion over its whole length, replacing its keyframes: zoom-in or zoom-out "
             "(slowly closer or further), pan-left or pan-right (drift across a slightly enlarged picture). `amount` is how "
             "far (0.15 = 15% larger at the close end)",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},
                        "preset":{"enum":["zoom-in","zoom-out","pan-left","pan-right"]},
                        "amount":{"type":"number","minimum":0.02,"maximum":1}},
                        "required":["clip","preset"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (!c.plugin.empty()) refuse(c.id + " is a " + c.plugin + ", not a video clip");
                    const std::string preset = a["preset"].get<std::string>();
                    const double amount = a.value("amount", 0.15);
                    Motion from;
                    Motion to;
                    if (preset == "zoom-in") {
                        to.scale = 1 + amount;
                    } else if (preset == "zoom-out") {
                        from.scale = 1 + amount;
                    } else {
                        // Enlarged so the picture's edges stay outside the frame while it drifts by half the extra width.
                        const double drift = kCanvasWidth * amount / 2;
                        from.scale = to.scale = 1 + amount;
                        from.x = preset == "pan-left" ? drift : -drift;
                        to.x = -from.x;
                    }
                    setKeyframes(c, {Keyframe{c.in, from}, Keyframe{c.sourceEnd(), to}});
                    return clipJson(c);
                });
            });

    bus.add({"clip.set-crop",
             "Cut away the edges of a video clip's picture: `left`, `top`, `right` and `bottom` are fractions of its width "
             "and height (0 to 0.9 each, leaving at least 0.05). What is left stays where it was; all four 0 removes the crop",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},
                        "left":{"type":"number","minimum":0,"maximum":0.9},"top":{"type":"number","minimum":0,"maximum":0.9},
                        "right":{"type":"number","minimum":0,"maximum":0.9},"bottom":{"type":"number","minimum":0,"maximum":0.9}},
                        "required":["clip"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (!c.plugin.empty()) refuse(c.id + " is a " + c.plugin + ", not a video clip");
                    Crop crop = cropOf(c.params);
                    crop.left = a.value("left", crop.left);
                    crop.top = a.value("top", crop.top);
                    crop.right = a.value("right", crop.right);
                    crop.bottom = a.value("bottom", crop.bottom);
                    if (!crop.valid()) refuse("the crop leaves less than 5% of the picture");
                    if (!c.params.is_object()) c.params = Json::object();
                    if (crop.none()) {
                        c.params.erase("crop");
                    } else {
                        c.params["crop"] = Json::array({crop.left, crop.top, crop.right, crop.bottom});
                    }
                    return clipJson(c);
                });
                r.label = "Crop clip";
                return r;
            });

    bus.add({"clip.set-flip",
             "Turn a video clip's picture over: `horizontal` mirrors it left to right (a webcam as in a mirror), "
             "`vertical` turns it upside down. Only the ones given change; both false removes the flip",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"horizontal":{"type":"boolean"},
                        "vertical":{"type":"boolean"}},"required":["clip"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (!c.plugin.empty()) refuse(c.id + " is a " + c.plugin + ", not a video clip");
                    if (!c.params.is_object()) c.params = Json::object();
                    const Crop now = cropOf(c.params);
                    const bool h = a.value("horizontal", now.flipH), v = a.value("vertical", now.flipV);
                    if (!h && !v) {
                        c.params.erase("flip");
                    } else {
                        c.params["flip"] = std::string(h ? "h" : "") + (v ? "v" : "");
                    }
                    return clipJson(c);
                });
                r.label = "Flip clip";
                return r;
            });

    bus.add({"clip.set-shape",
             "Draw a video clip's picture as it is (rect), with rounded corners (rounded), or as a circle cut from the "
             "middle of what its crop leaves (circle: a webcam bubble)",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"shape":{"enum":["rect","rounded","circle"]}},
                        "required":["clip","shape"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (!c.plugin.empty()) refuse(c.id + " is a " + c.plugin + ", not a video clip");
                    if (!c.params.is_object()) c.params = Json::object();
                    const std::string shape = a["shape"].get<std::string>();
                    if (shape == "rect") {
                        c.params.erase("shape");
                    } else {
                        c.params["shape"] = shape;
                    }
                    return clipJson(c);
                });
                r.label = "Change clip shape";
                return r;
            });

    bus.add({"clip.set-border",
             "Draw a line just inside the edge of a video clip's picture, following its shape (a ring round a webcam "
             "bubble): width is a fraction of the picture's shorter side (0 for none, up to 0.1), color is #rrggbb",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"width":{"type":"number","minimum":0,"maximum":0.1},
                        "color":{"type":"string","pattern":"^#[0-9A-Fa-f]{6}$","default":"#ffffff"}},
                        "required":["clip","width"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (!c.plugin.empty()) refuse(c.id + " is a " + c.plugin + ", not a video clip");
                    if (!c.params.is_object()) c.params = Json::object();
                    const double width = a["width"].get<double>();
                    const std::string color = a.value("color", std::string("#ffffff"));
                    std::array<float, 3> rgb{};
                    if (!parseHexColor(color, rgb)) refuse("color must be #rrggbb");
                    if (width <= 0) {
                        c.params.erase("border");
                    } else {
                        c.params["border"] = {{"width", width}, {"color", color}};
                    }
                    return clipJson(c);
                });
                r.label = "Change clip border";
                return r;
            });

    bus.add({"clip.set-key",
             "Take a colour out of a video clip's picture (a green screen behind a webcam): pixels near `color` in hue, "
             "however bright or dark, become see-through, so the tracks below show; greys stay. `tolerance` is how near "
             "counts (distance between hue directions, 0 to 2; 0.4, about 23 degrees), `softness` how wide the edge is "
             "(0.15). color none turns it off",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},
                        "color":{"type":"string","pattern":"^(#[0-9A-Fa-f]{6}|none)$"},
                        "tolerance":{"type":"number","minimum":0.01,"maximum":2},"softness":{"type":"number","minimum":0,"maximum":2}},
                        "required":["clip","color"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (!c.plugin.empty()) refuse(c.id + " is a " + c.plugin + ", not a video clip");
                    if (!c.params.is_object()) c.params = Json::object();
                    const std::string color = a["color"].get<std::string>();
                    if (color == "none") {
                        c.params.erase("key");
                    } else {
                        c.params["key"] = {{"color", color},
                                           {"tolerance", a.value("tolerance", kDefaultKeyTolerance)},
                                           {"softness", a.value("softness", kDefaultKeySoftness)}};
                    }
                    return clipJson(c);
                });
                r.label = "Change clip key";
                return r;
            });

    bus.add({"clip.set-color",
             "Adjust the colour of a video clip's picture: `brightness`, `contrast` and `saturation`, each -1 to 1, 0 as "
             "recorded (saturation -1 is black and white). Only the ones given change; all three 0 removes the adjustment",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},
                        "brightness":{"type":"number","minimum":-1,"maximum":1},"contrast":{"type":"number","minimum":-1,"maximum":1},
                        "saturation":{"type":"number","minimum":-1,"maximum":1}},
                        "required":["clip"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (!c.plugin.empty()) refuse(c.id + " is a " + c.plugin + ", not a video clip");
                    if (!c.params.is_object()) c.params = Json::object();
                    ColorAdjust adj = adjustOf(c.params);
                    adj.brightness = a.value("brightness", adj.brightness);
                    adj.contrast = a.value("contrast", adj.contrast);
                    adj.saturation = a.value("saturation", adj.saturation);
                    if (adj.none()) {
                        c.params.erase("adjust");
                    } else {
                        c.params["adjust"] = {{"brightness", adj.brightness}, {"contrast", adj.contrast}, {"saturation", adj.saturation}};
                    }
                    return clipJson(c);
                });
                r.label = "Adjust clip colour";
                return r;
            });

    bus.add({"clip.delete-keyframe", "Remove a video clip's keyframe at timeline time `at`; with `all`, every keyframe of the clip",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"at":{"type":"number","minimum":0},"all":{"type":"boolean"}},
                        "required":["clip"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    std::vector<Keyframe> keys = keyframesOf(c);
                    if (keys.empty()) refuse(c.id + " has no keyframes");
                    if (a.value("all", false)) {
                        keys.clear();
                    } else {
                        if (!a.contains("at")) refuse("give at, or all");
                        const Micros source = c.sourceAt(toMicros(a["at"]));
                        const auto it = std::find_if(keys.begin(), keys.end(), [source](const Keyframe& k) { return std::llabs(k.at - source) < kKeyframeSnap; });
                        if (it == keys.end()) refuse("no keyframe at " + std::to_string(toSeconds(toMicros(a["at"]))) + " s");
                        keys.erase(it);
                    }
                    setKeyframes(c, std::move(keys));
                    return clipJson(c);
                });
            });

    bus.add({"clip.set-cursor", "Change how a recording's mouse actions are drawn (a mouse clip, or the screen clip they were recorded "
                                "with): the cursor shown, its size (1 as recorded), smoothing (seconds averaged, 0 off), click marks, "
                                "right-click marks, a highlight behind the pointer, a click sound in the mix at each click, a spotlight "
                                "(the picture dimmed but round the pointer); the cursor's, clicks' and right clicks' colours (#rrggbb) "
                                "and shapes; or a picture (PNG or animated GIF; \"\" for none) in place of the cursor or of each click mark",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"show":{"type":"boolean"},
                        "scale":{"type":"number","minimum":0.25,"maximum":8},"smooth":{"type":"number","minimum":0,"maximum":1},
                        "clickRings":{"type":"boolean"},"rightClicks":{"type":"boolean"},"highlight":{"type":"boolean"},
                        "clickSound":{"type":"boolean"},"spotlight":{"type":"boolean"},
                        "cursorColor":{"type":"string"},"clickColor":{"type":"string"},"rightClickColor":{"type":"string"},
                        "cursorShape":{"enum":["arrow","dot","ring","crosshair","hand"]},
                        "clickShape":{"enum":["ring","ripple","burst","square","dot","mouse"]},
                        "rightClickShape":{"enum":["ring","ripple","burst","square","dot","mouse"]},
                        "cursorImage":{"type":"string"},"clickImage":{"type":"string"}},
                        "required":["clip"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip* target = &clipById(p, a["clip"].get<std::string>()).clip();
                    if (target->plugin.empty()) {
                        // A screen clip: its mouse actions, when they have a clip of their own.
                        std::string mouse;
                        for (const Track& t : p.tracks)
                            for (const Clip& o : t.clips)
                                if (mouse.empty() && o.plugin == kMousePlugin && !target->link.empty() && o.link == target->link &&
                                    o.media == target->media)
                                    mouse = o.id;
                        if (!mouse.empty()) target = &clipById(p, mouse).clip();
                    } else if (target->plugin != kMousePlugin) {
                        refuse(target->id + " has no cursor (it is a " + target->plugin + ")");
                    }
                    Clip& c = *target;
                    if (!c.params.is_object()) c.params = Json::object();
                    std::array<float, 3> rgb{};
                    for (const char* key : {"cursorColor", "clickColor", "rightClickColor"}) {
                        if (!a.contains(key)) continue;
                        if (!CursorStyle::parseHex(a[key].get<std::string>(), rgb)) refuse(std::string(key) + " is a colour as #rrggbb");
                        c.params[key] = a[key];
                    }
                    for (const char* key : {"cursorShape", "clickShape", "rightClickShape"})
                        if (a.contains(key)) c.params[key] = a[key];
                    // A picture in place of the cursor or the click marks: a path, or "" for none.
                    for (const char* key : {"cursorImage", "clickImage"}) {
                        if (!a.contains(key)) continue;
                        if (a[key].get<std::string>().empty()) c.params.erase(key);
                        else c.params[key] = a[key];
                    }
                    if (a.contains("show")) c.params["cursor"] = a["show"];
                    if (a.contains("scale")) c.params["cursorScale"] = a["scale"];
                    if (a.contains("smooth")) c.params["cursorSmooth"] = a["smooth"];
                    if (a.contains("clickRings")) c.params["clickRings"] = a["clickRings"];
                    if (a.contains("rightClicks")) c.params["rightClicks"] = a["rightClicks"];
                    if (a.contains("highlight")) c.params["cursorHighlight"] = a["highlight"];
                    if (a.contains("clickSound")) c.params["clickSound"] = a["clickSound"];
                    if (a.contains("spotlight")) c.params["cursorSpotlight"] = a["spotlight"];
                    return clipJson(c);
                });
            });

    bus.add({"clip.add-mouse", "Put the mouse actions (cursor, clicks, right clicks) a screen clip's recording saved on a mouse track of "
                               "their own, linked with the clip, again: for one whose mouse clip was deleted. Refused when the "
                               "recording saved no mouse actions",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"}},"required":["clip"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    const std::string id = a["clip"].get<std::string>();
                    const ClipRef ref = clipById(p, id);
                    if (!ref.clip().plugin.empty() || ref.track->kind != "video") refuse(id + " is not a screen clip on a video track");
                    const Media* m = p.findMedia(ref.clip().media);
                    if (m == nullptr || !hasInputLog(*m)) refuse("the recording under " + id + " saved no mouse actions");
                    const std::string mouse = addMouseClip(p, id, true);
                    const ClipRef made = clipById(p, mouse);
                    return Json{{"clip", mouse}, {"track", made.track->id}};
                });
                r.label = "Add mouse actions";
                return r;
            });

    bus.add({"clip.set-faces", "Keep the faces found in a video clip (faces.find fills this in; face effects follow them): "
                               "samples, each [seconds into the source, then 12 numbers a face: its box x, y, w, h and its eyes' and mouth corners' x, y, "
                               "all 0..1 of the picture]; [] forgets them",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"faces":{"type":"array","items":{"type":"array","items":{"type":"number"}}}},
                        "required":["clip","faces"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (!c.plugin.empty()) refuse(c.id + " is not a video clip");
                    if (!c.params.is_object()) c.params = Json::object();
                    const Json& f = a["faces"];
                    for (const auto& row : f)
                        if (row.empty() || (row.size() - 1) % kFaceNumbers != 0) refuse("each sample is a time, then 12 numbers a face");
                    if (f.empty()) c.params.erase("faces");
                    else c.params["faces"] = f;
                    return Json{{"clip", c.id}, {"samples", f.size()}};
                });
            });

    bus.add({"clip.set-transition", "Set the transition at a video clip's start: from the clip before it when they touch, else from what is below (none removes it). "
                                    "type is none, dissolve, fade, slide, push, zoom, cut (a straight cut halfway, for effect transitions), "
                                    "slide-left/up/down, push-right/up/down, whip, spin, stretch, flip, cube, swing, or a wipe: wipe-right/left/down/up, "
                                    "wipe-diagonal, iris, iris-box, iris-close, diamond, clock, barn-vertical, barn-horizontal, blinds, blinds-vertical, "
                                    "checker, star, heart, mosaic, panels, cross, spiral, fan, zigzag, ink, dither, peel, radial-out, triangle, split-diagonal",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},
                        "type":{"type":"string"},
                        "duration":{"type":"number","minimum":0.1,"maximum":5,"default":0.5},
                        "at":{"enum":["start","end"],"default":"start"}},
                        "required":["clip","type"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    const ClipRef ref = clipById(p, a["clip"].get<std::string>());
                    Clip& c = ref.clip();
                    if (ref.track->kind != "video" || !c.plugin.empty()) refuse(c.id + " is not a video clip: only video clips have transitions");
                    if (!c.params.is_object()) c.params = Json::object();
                    const std::string type = a["type"].get<std::string>();
                    if (type != "none" && std::find(transitionTypes().begin(), transitionTypes().end(), type) == transitionTypes().end())
                        refuse("no transition called \"" + type + "\"");
                    const char* key = a.value("at", std::string("start")) == "end" ? "transitionOut" : "transition";
                    if (type == "none") {
                        c.params.erase(key);
                    } else {
                        const double seconds = a.value("duration", 0.5);
                        if (toMicros(Json(seconds)) > c.duration) refuse("the transition is longer than " + c.id);
                        c.params[key] = {{"type", type}, {"duration", seconds}};
                    }
                    return clipJson(c);
                });
            });

    bus.add({"zoom.add", "Zoom in on a point of the picture for a while (the zoom track is made when needed)",
             schema((std::string(R"({"type":"object","properties":{"start":{"type":"number","minimum":0},
                        "duration":{"type":"number","minimum":0.1,"default":3},)") +
                     kZoomParams + R"(},"required":["start"],"additionalProperties":false})")
                        .c_str())},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip c;
                    c.plugin = "zoom";
                    c.params = {{"scale", 2.0}, {"x", 960.0}, {"y", 540.0}, {"ease", 0.4}};
                    c.params.update(zoomParams(a));
                    c.start = toMicros(a["start"]);
                    c.duration = toMicros(a["duration"]);
                    Track& t = zoomTrack(p);
                    c.id = newId(p, 'c');
                    Json out = clipJson(c);
                    out["track"] = t.id;
                    place(t, std::move(c));
                    return out;
                });
            });

    bus.add({"zoom.set", "Change a zoom's scale, point or ease",
             schema((std::string(R"({"type":"object","properties":{"clip":{"type":"string"},)") + kZoomParams +
                     R"(},"required":["clip"],"additionalProperties":false})")
                        .c_str())},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (c.plugin != "zoom") refuse(c.id + " is not a zoom");
                    c.params.update(zoomParams(a));
                    return clipJson(c);
                });
            });

    bus.add({"filter.types", "List the filters a filter clip can run (each one's type, name, group and params: name, kind, range, "
                             "default) and the ready-made presets",
             schema(R"({"type":"object","additionalProperties":false})"), false},
            [](const Json&) {
                CommandResult r;
                r.value = {{"filters", filterTypesJson()}, {"presets", filterPresets()}};
                return r;
            });

    bus.add({"filter.add",
             "Add a filter clip: while it plays, its filters run in order over `scope`: below (everything on the tracks "
             "under its track), above (everything over it), layer (only the nearest video track under it) or frame (the "
             "whole finished frame). Without a track it goes on the top filter track with room, made when needed. Each "
             "filter is {type, its params..., mix 0..1}; filter.types lists them. fade: seconds to fade in and out. preset: "
             "one of filter.types' presets by name (scope, filters and name from it unless given)",
             schema(R"({"type":"object","properties":{"start":{"type":"number","minimum":0},"duration":{"type":"number","minimum":0.05,"default":5},
                        "scope":{"enum":["below","above","layer","frame"]},"filters":{"type":"array","items":{"type":"object"}},
                        "fade":{"type":"number","minimum":0,"maximum":10},"fadeIn":{"type":"number","minimum":0},"fadeOut":{"type":"number","minimum":0},
                        "track":{"type":"string"},"name":{"type":"string","maxLength":80},
                        "preset":{"type":"string"}},
                        "required":["start"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip c;
                    c.plugin = "filter";
                    Json given = a;
                    if (a.contains("preset")) {
                        const Json* preset = findFilterPreset(a["preset"].get<std::string>());
                        if (preset == nullptr) refuse("no filter preset called \"" + a["preset"].get<std::string>() + "\"");
                        if (!given.contains("scope")) given["scope"] = (*preset)["scope"];
                        if (!given.contains("filters")) given["filters"] = (*preset)["filters"];
                        if (!given.contains("name")) given["name"] = (*preset)["name"];
                        for (const char* k : {"fade", "fadeIn", "fadeOut"})
                            if (!given.contains(k) && preset->contains(k)) given[k] = (*preset)[k];
                    }
                    c.params = filterClipParams(given, Json::object());
                    if (given.contains("name")) c.params["name"] = given["name"];
                    c.start = toMicros(a["start"]);
                    c.duration = toMicros(a["duration"]);
                    Track& t = a.contains("track") ? trackById(p, a["track"].get<std::string>()) : filterTrack(p, c.start, c.end());
                    c.id = newId(p, 'c');
                    Json out = clipJson(c);
                    out["track"] = t.id;
                    place(t, std::move(c));
                    return out;
                });
            });

    bus.add({"filter.attach",
             "Attach filters to a video clip: they run on its track only, from `start` (seconds on the timeline, in the clip) "
             "for `duration`, and move, trim, split and go with the clip. Past the clip's end they go on over whatever follows "
             "it on that track. Takes filter.add's filters, preset, fade and name. clip.move, clip.trim, clip.delete and "
             "filter.set take the id it returns",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"start":{"type":"number","minimum":0},
                        "duration":{"type":"number","minimum":0.05,"default":5},"filters":{"type":"array","items":{"type":"object"}},
                        "fade":{"type":"number","minimum":0,"maximum":10},"fadeIn":{"type":"number","minimum":0},"fadeOut":{"type":"number","minimum":0},
                        "name":{"type":"string","maxLength":80},"preset":{"type":"string"}},
                        "required":["clip","start"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    const ClipRef ref = clipById(p, a["clip"].get<std::string>());
                    Clip& host = ref.clip();
                    if (ref.track->kind != "video" || !host.plugin.empty()) refuse(host.id + " is not a video clip: filters attach to video clips");
                    Json given = a;
                    if (a.contains("preset")) {
                        const Json* preset = findFilterPreset(a["preset"].get<std::string>());
                        if (preset == nullptr) refuse("no filter preset called \"" + a["preset"].get<std::string>() + "\"");
                        if (!given.contains("filters")) given["filters"] = (*preset)["filters"];
                        if (!given.contains("name")) given["name"] = (*preset)["name"];
                        for (const char* k : {"fade", "fadeIn", "fadeOut"})
                            if (!given.contains(k) && preset->contains(k)) given[k] = (*preset)[k];
                    }
                    given["scope"] = "layer";
                    Json params = filterClipParams(given, Json::object());
                    if (given.contains("name")) params["name"] = given["name"];
                    const Micros start = std::max<Micros>(0, toMicros(a["start"]) - host.start);
                    if (start > host.duration - kMinClip) refuse("the filter would start after " + host.id + " ends");
                    Json e = {{"id", newId(p, 'c')}, {"params", std::move(params)}};
                    setAttachedTimes(e, start, toMicros(a["duration"]));
                    Json& list = attachedOf(host);
                    if (list.size() >= 32) refuse(host.id + " has 32 filters attached already");
                    list.push_back(std::move(e));
                    return attachedJson({ref.track, ref.index, list.size() - 1});
                });
                r.label = "Attach filter";
                return r;
            });

    bus.add({"filter.set", "Change a filter clip: its scope, its whole list of filters (in order), its fade or its name",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"scope":{"enum":["below","above","layer","frame"]},
                        "filters":{"type":"array","items":{"type":"object"}},"fade":{"type":"number","minimum":0,"maximum":10},
                        "fadeIn":{"type":"number","minimum":0},"fadeOut":{"type":"number","minimum":0},
                        "name":{"type":"string","maxLength":80}},"required":["clip"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    if (const auto attached = findAttached(p, a["clip"].get<std::string>())) {
                        Json& e = attached->entry();
                        Json params = filterClipParams(a, e.value("params", Json::object()));
                        params["scope"] = "layer"; // it runs on its clip's track
                        if (a.contains("name")) params["name"] = a["name"];
                        e["params"] = std::move(params);
                        return attachedJson(*attached);
                    }
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (c.plugin != "filter") refuse(c.id + " is not a filter clip");
                    c.params = filterClipParams(a, c.params);
                    if (a.contains("name")) c.params["name"] = a["name"];
                    return clipJson(c);
                });
            });

    bus.add({"caption.add", "Add a caption: text shown at the bottom of the picture (the caption track is made when needed)",
             schema(R"({"type":"object","properties":{"start":{"type":"number","minimum":0},
                        "duration":{"type":"number","minimum":0.1,"default":3},"text":{"type":"string","minLength":1}},
                        "required":["start","text"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip c;
                    c.plugin = "caption";
                    c.params = {{"text", a["text"]}};
                    c.start = toMicros(a["start"]);
                    c.duration = toMicros(a["duration"]);
                    Track& t = captionTrack(p);
                    c.id = newId(p, 'c');
                    Json out = clipJson(c);
                    out["track"] = t.id;
                    place(t, std::move(c));
                    return out;
                });
            });

    bus.add({"caption.set", "Change a caption's text",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"text":{"type":"string","minLength":1}},
                        "required":["clip","text"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (c.plugin != "caption") refuse(c.id + " is not a caption");
                    c.params["text"] = a["text"];
                    c.params.erase("words"); // typed text no longer matches the timed words
                    return clipJson(c);
                });
            });

    bus.add({"captions.import", "Add captions from SubRip (.srt) text, or as a list with each word's time (from a transcript), "
                                "shifted by `offset` seconds; with `replace`, the old captions go first",
             schema(R"({"type":"object","properties":{"srt":{"type":"string"},"offset":{"type":"number","default":0},
                        "captions":{"type":"array","items":{"type":"object","properties":{
                            "start":{"type":"number","minimum":0},"end":{"type":"number","minimum":0},"text":{"type":"string","minLength":1},
                            "words":{"type":"array","items":{"type":"object","properties":{"start":{"type":"number"},"end":{"type":"number"},
                                "text":{"type":"string"}},"required":["start","end","text"]}}},
                            "required":["start","end","text"]}},
                        "replace":{"type":"boolean","default":false}},
                        "additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    std::vector<Caption> captions;
                    if (a.contains("srt") == a.contains("captions")) refuse("give srt or captions");
                    if (a.contains("srt")) {
                        try {
                            captions = parseSrt(a["srt"].get<std::string>());
                        } catch (const std::invalid_argument& e) {
                            refuse(e.what());
                        }
                    }
                    for (const Json& j : a.value("captions", Json::array())) {
                        Caption k{toMicros(j["start"]), toMicros(j["end"]), j["text"].get<std::string>(), {}};
                        if (k.end <= k.start) refuse("a caption ends before it starts");
                        for (const Json& w : j.value("words", Json::array())) {
                            k.words.push_back({toMicros(w["start"]), toMicros(w["end"]), w["text"].get<std::string>()});
                        }
                        captions.push_back(std::move(k));
                    }
                    Track& t = captionTrack(p);
                    if (a.value("replace", false)) t.clips.clear();
                    const Micros offset = toMicros(a["offset"]);
                    int added = 0, skipped = 0;
                    for (const Caption& k : captions) {
                        Clip c;
                        c.plugin = "caption";
                        c.params = {{"text", k.text}};
                        c.start = k.start + offset;
                        c.duration = k.end - k.start;
                        if (c.start < 0) {
                            ++skipped;
                            continue;
                        }
                        // A caption over one already there (or an overlapping one in the file) is skipped.
                        bool clash = false;
                        for (const auto& o : t.clips) clash = clash || (c.start < o.end() && o.start < c.end());
                        if (clash) {
                            ++skipped;
                            continue;
                        }
                        if (!k.words.empty()) {
                            std::vector<CaptionWord> words = k.words;
                            for (CaptionWord& w : words) {
                                w.start = std::clamp(w.start + offset, c.start, c.end());
                                w.end = std::clamp(w.end + offset, w.start, c.end());
                            }
                            setCaptionWords(c, words, false);
                        }
                        c.id = newId(p, 'c');
                        place(t, std::move(c));
                        ++added;
                    }
                    return Json{{"added", added}, {"skipped", skipped}, {"track", t.id}};
                });
            });

    bus.add({"captions.srt", "Get the captions as SubRip (.srt) text", schema(R"({"type":"object","additionalProperties":false})"), false},
            [&p](const Json&) {
                CommandResult r;
                const auto captions = projectCaptions(p);
                r.value = {{"srt", toSrt(captions)}, {"count", captions.size()}};
                return r;
            });

    bus.add({"project.set-look",
             "Set the look of the whole video: padding (each side, 0 to 0.3 of the frame) puts the picture on a "
             "background (a preset: midnight, ocean, sunset, forest, graphite, paper; or #rrggbb), with rounded "
             "corners (radius, canvas pixels) and a shadow. Only the params given change; padding 0 and radius 0 "
             "leave the picture full frame. Captions: captionSize (24 to 96), captionPosition (bottom or top), captionBox "
             "(a dark box behind them, else a shadow) and captionColor (#rrggbb)",
             schema(R"({"type":"object","properties":{"padding":{"type":"number","minimum":0,"maximum":0.3},
                        "radius":{"type":"number","minimum":0,"maximum":200},"shadow":{"type":"boolean"},
                        "background":{"type":"string"},"captionSize":{"type":"number","minimum":24,"maximum":96},
                        "captionPosition":{"enum":["bottom","top"]},"captionBox":{"type":"boolean"},"captionColor":{"type":"string"}},
                        "additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    if (a.contains("background")) {
                        const std::string bg = a["background"].get<std::string>();
                        bool known = bg.size() == 7 && bg[0] == '#' && bg.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos;
                        for (const auto& preset : backgroundPresets()) known = known || bg == preset.name;
                        if (!known) refuse("no background called \"" + bg + "\" (a preset such as midnight, or #rrggbb)");
                    }
                    if (a.contains("captionColor")) {
                        const std::string c = a["captionColor"].get<std::string>();
                        if (c.size() != 7 || c[0] != '#' || c.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) {
                            refuse("captionColor is #rrggbb");
                        }
                    }
                    for (const auto& [name, value] : a.items()) p.look[name] = value;
                    return p.look;
                });
            });

    bus.add({"project.set-canvas",
             "Set the project's frame: its size in pixels (what Export makes by default) and so the part of the 1920x1080 "
             "canvas that is the picture. Another shape than 16:9 takes the part of the canvas it covers, placed by focusX "
             "and focusY (0 to 1, the middle by default); the rest is pasteboard, not exported. Only the params given change",
             schema(R"({"type":"object","properties":{"width":{"type":"integer","minimum":16,"maximum":7680},
                        "height":{"type":"integer","minimum":16,"maximum":4320},
                        "focusX":{"type":"number","minimum":0,"maximum":1},"focusY":{"type":"number","minimum":0,"maximum":1}},
                        "additionalProperties":false})")},
            [&p](const Json& a) {
                auto r = changing(p, [&] {
                    p.canvas.width = a.value("width", p.canvas.width);
                    p.canvas.height = a.value("height", p.canvas.height);
                    p.canvas.focusX = a.value("focusX", p.canvas.focusX);
                    p.canvas.focusY = a.value("focusY", p.canvas.focusY);
                    const Canvas::Rect f = p.canvas.frame();
                    return Json{{"width", p.canvas.width}, {"height", p.canvas.height}, {"focusX", p.canvas.focusX},
                                {"focusY", p.canvas.focusY}, {"frame", {{"x", f.x}, {"y", f.y}, {"width", f.w}, {"height", f.h}}}};
                });
                r.label = "Change canvas";
                return r;
            });

    bus.add({"marker.add", "Add a marker: a named point in time to jump to, exported as a chapter",
             schema(R"({"type":"object","properties":{"at":{"type":"number","minimum":0},"label":{"type":"string","default":""}},
                        "required":["at"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    Marker k{newId(p, 'k'), toMicros(a["at"]), a["label"].get<std::string>()};
                    p.markers.push_back(k);
                    sortMarkers(p);
                    return markerJson(k);
                });
            });

    bus.add({"marker.set", "Rename or move a marker",
             schema(R"({"type":"object","properties":{"marker":{"type":"string"},"at":{"type":"number","minimum":0},
                        "label":{"type":"string"}},"required":["marker"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    const std::string id = a["marker"].get<std::string>();
                    Marker& k = markerById(p, id);
                    if (a.contains("at")) k.at = toMicros(a["at"]);
                    if (a.contains("label")) k.label = a["label"].get<std::string>();
                    const Marker copy = k;
                    sortMarkers(p);
                    return markerJson(copy);
                });
                r.label = a.contains("at") ? "Move marker" : "Rename marker";
                return r;
            });

    bus.add({"marker.delete", "Delete a marker",
             schema(R"({"type":"object","properties":{"marker":{"type":"string"}},"required":["marker"],"additionalProperties":false})")},
            [&p](const Json& a) {
                return changing(p, [&] {
                    const std::string id = a["marker"].get<std::string>();
                    const Marker& k = markerById(p, id);
                    p.markers.erase(p.markers.begin() + (&k - p.markers.data()));
                    return Json();
                });
            });

    bus.add({"group.make",
             "Fold a part of the timeline into one element, a group: the clips between from and to on `tracks` (default: every "
             "video, sound and callout track with a clip there) go into it, split at from and to where they cross them. The group "
             "sits on the first of those tracks where they were, spans what it holds, and plays as they did. Open it "
             "(group.open) to work inside it; move, trim, split, copy or delete it as one clip",
             schema(R"({"type":"object","properties":{"from":{"type":"number","minimum":0},"to":{"type":"number","minimum":0},
                        "tracks":{"type":"array","items":{"type":"string"},"minItems":1},"name":{"type":"string","maxLength":200}},
                        "required":["from","to"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    const Micros from = toMicros(a["from"]);
                    const Micros to = toMicros(a["to"]);
                    if (to - from < kMinClip) refuse("to must be after from");
                    freezeSlots(p); // pictures stay where they are on the canvas, in the group and out of it
                    std::vector<std::size_t> members;
                    if (a.contains("tracks")) {
                        for (const auto& id : a["tracks"]) {
                            const std::string trackId = id.get<std::string>();
                            const Track& t = trackById(p, trackId);
                            if (!groupTrackKind(t.kind))
                                refuse("a group holds video, sound and callout tracks: " + t.id + " is a " + t.kind + " track");
                            members.push_back(static_cast<std::size_t>(&t - p.tracks.data()));
                        }
                    } else {
                        for (std::size_t i = 0; i < p.compositeIndex(); ++i) {
                            const Track& t = p.tracks[i];
                            if (!groupTrackKind(t.kind)) continue;
                            if (std::any_of(t.clips.begin(), t.clips.end(), [&](const Clip& c) { return c.start < to && from < c.end(); }))
                                members.push_back(i);
                        }
                    }
                    std::sort(members.begin(), members.end());
                    members.erase(std::unique(members.begin(), members.end()), members.end());
                    // Each clip that crosses from or to is split there; the parts in the group are pinned to each
                    // other, and the parts after it too, as the parts before it still are.
                    Relinker inside{p, {}};
                    Relinker after{p, {}};
                    std::vector<Track> content;
                    std::vector<std::string> origins; // the track each held track came from
                    Micros lo = to, hi = from;
                    for (const std::size_t i : members) {
                        Track& t = p.tracks[i];
                        Track held;
                        held.id = newId(p, 't');
                        held.kind = t.kind;
                        held.name = t.name;
                        std::vector<Clip> kept;
                        for (Clip& c : t.clips) {
                            if (c.end() <= from || c.start >= to) {
                                kept.push_back(std::move(c));
                                continue;
                            }
                            Clip left = c, middle = c, right = c;
                            const bool hasLeft = cutTo(left, c.start, from);
                            const bool hasRight = cutTo(right, to, c.end());
                            if (!cutTo(middle, from, to)) {
                                // Less than 1 ms of it in the group: it stays out.
                                kept.push_back(std::move(c));
                                continue;
                            }
                            if (hasLeft) {
                                middle.id = newId(p, 'c');
                                middle.link = inside(c.link);
                                kept.push_back(std::move(left));
                            }
                            if (hasRight) {
                                right.id = newId(p, 'c');
                                right.link = after(c.link);
                                kept.push_back(std::move(right));
                            }
                            lo = std::min(lo, middle.start);
                            hi = std::max(hi, middle.end());
                            held.clips.push_back(std::move(middle));
                        }
                        t.clips = std::move(kept);
                        std::sort(t.clips.begin(), t.clips.end(), [](const Clip& x, const Clip& y) { return x.start < y.start; });
                        if (!held.clips.empty()) {
                            content.push_back(std::move(held));
                            origins.push_back(t.id);
                        }
                    }
                    if (content.empty()) refuse("there are no clips between from and to to group");
                    Clip g;
                    g.id = newId(p, 'c');
                    g.plugin = kGroupPlugin;
                    int groups = 1;
                    forEachClipDeep(p.tracks, [&](const Clip& c) { groups += c.plugin == kGroupPlugin ? 1 : 0; });
                    groups += static_cast<int>(p.openGroups.size());
                    const std::string name = a.value("name", std::string());
                    g.params = Json{{"name", name.empty() ? "Group " + std::to_string(groups) : name}, {"tracks", Json::array()}};
                    // Where each held track came from, so ungrouping can put its clips back there.
                    for (std::size_t k = 0; k < content.size(); ++k) {
                        for (Clip& c : content[k].clips) c.start -= lo;
                        Json tj = trackJson(content[k]);
                        tj["from"] = origins[k];
                        g.params["tracks"].push_back(std::move(tj));
                    }
                    g.start = lo;
                    g.duration = hi - lo;
                    Track& host = p.tracks[members.front()];
                    const std::string hostId = host.id;
                    place(host, g);
                    return Json{{"clip", g.id}, {"track", hostId}, {"name", g.params["name"]}, {"tracks", content.size()},
                                {"start", toSeconds(g.start)}, {"duration", toSeconds(g.duration)}};
                });
                r.label = "Group";
                return r;
            });

    bus.add({"group.set", "Rename a group",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"},"name":{"type":"string","maxLength":200}},
                        "required":["clip","name"],"additionalProperties":false})")},
            [&p](const Json& a) {
                CommandResult r = changing(p, [&] {
                    Clip& c = clipById(p, a["clip"].get<std::string>()).clip();
                    if (c.plugin != kGroupPlugin) refuse(c.id + " is not a group");
                    c.params["name"] = a["name"];
                    return Json{{"clip", c.id}, {"name", c.params["name"]}};
                });
                r.label = "Rename group";
                return r;
            });

    // Lays group `id`'s content out on tracks of its own just in front of the track it is on, and takes the group
    // away. Returns the new tracks' ids; `fold` keeps what group.close needs to fold them back.
    const auto unfold = [&p](const std::string& id, bool fold) {
        const ClipRef ref = clipById(p, id);
        if (ref.clip().plugin != kGroupPlugin) refuse(id + " is not a group");
        const std::string hostId = ref.track->id;
        std::vector<Track> laid;
        Json raw;
        try {
            laid = laidOut(ref.clip());
            raw = ref.clip().params["tracks"];
        } catch (const std::exception& e) {
            refuse(e.what());
        }
        Taken g = takeOut(p, id);
        // Clips keep their ids unless the project has one already (the other half of a split group).
        std::set<std::string> used = clipIds(p);
        Json ids = Json::array();
        Json origins = Json::array(); // where each laid-out track's clips came from, for ungrouping later
        std::size_t at = static_cast<std::size_t>(g.track - p.tracks.data()) + 1;
        for (std::size_t k = 0; k < laid.size(); ++k) {
            Track& t = laid[k];
            for (Clip& c : t.clips) {
                if (!used.insert(c.id).second) {
                    c.id = newId(p, 'c');
                    used.insert(c.id);
                }
            }
            // Ungrouping: back on the track it came from, when that is still there and has room.
            if (!fold && k < raw.size() && raw[k].contains("from")) {
                const std::string origin = raw[k]["from"].get<std::string>();
                const auto o = std::find_if(p.tracks.begin(), p.tracks.end(), [&](const Track& x) { return x.id == origin; });
                if (o != p.tracks.end() && o->kind == t.kind) {
                    Track trial = *o;
                    bool fits = true;
                    try {
                        for (const Clip& c : t.clips) place(trial, c);
                    } catch (const std::exception&) {
                        fits = false;
                    }
                    if (fits) {
                        *o = std::move(trial);
                        continue;
                    }
                }
            }
            t.id = newId(p, 't');
            ids.push_back(t.id);
            origins.push_back(k < raw.size() ? raw[k].value("from", std::string()) : std::string());
            p.tracks.insert(p.tracks.begin() + static_cast<std::ptrdiff_t>(std::min(at, p.tracks.size())), std::move(t));
            ++at;
        }
        if (fold) {
            Json clip = clipJson(g.clip);
            clip["params"].erase("tracks");
            p.openGroups.push_back(Json{{"clip", std::move(clip)}, {"track", hostId}, {"tracks", ids}, {"from", origins}});
        }
        return Json{{"tracks", ids}, {"name", g.clip.params.value("name", std::string())}};
    };

    bus.add({"group.open",
             "Open a group to work inside it: what it shows is laid out on tracks of its own, in front of the track it is on, "
             "where it plays; the timeline shows just those tracks until group.close folds them back into the group. Its "
             "parts trimmed or split away are left behind",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"}},"required":["clip"],"additionalProperties":false})")},
            [&p, unfold](const Json& a) {
                CommandResult r = changing(p, [&] {
                    freezeSlots(p); // opened tracks go in between: pictures stay where they are
                    return unfold(a["clip"].get<std::string>(), true);
                });
                r.label = "Open group";
                return r;
            });

    bus.add({"group.ungroup",
             "Take a group apart: what it shows goes back on the tracks it came from when they have room, else on tracks "
             "of its own in front of the track the group is on",
             schema(R"({"type":"object","properties":{"clip":{"type":"string"}},"required":["clip"],"additionalProperties":false})")},
            [&p, unfold](const Json& a) {
                CommandResult r = changing(p, [&] {
                    freezeSlots(p);
                    return unfold(a["clip"].get<std::string>(), false);
                });
                r.label = "Ungroup";
                return r;
            });

    bus.add({"group.close",
             "Fold the group opened last back into one element: the clips on its tracks become its content again, and it spans "
             "them. A group left with no clips goes away",
             schema(R"({"type":"object","additionalProperties":false})")},
            [&p](const Json&) {
                CommandResult r = changing(p, [&] {
                    if (!p.openGroups.is_array() || p.openGroups.empty()) refuse("no group is open");
                    freezeSlots(p);
                    const Json e = p.openGroups.back();
                    p.openGroups.erase(p.openGroups.size() - 1);
                    Clip g = clipFromJson(e.at("clip"));
                    std::vector<Track> content;
                    std::vector<std::string> origins;
                    std::size_t insertAt = p.compositeIndex();
                    const Json& from = e.contains("from") && e["from"].is_array() ? e["from"] : Json::array();
                    for (std::size_t k = 0; k < e.at("tracks").size(); ++k) {
                        const std::string id = e["tracks"][k].get<std::string>();
                        const auto it = std::find_if(p.tracks.begin(), p.tracks.end(), [&](const Track& x) { return x.id == id; });
                        if (it == p.tracks.end()) continue; // deleted while open
                        insertAt = std::min(insertAt, static_cast<std::size_t>(it - p.tracks.begin()));
                        content.push_back(std::move(*it));
                        origins.push_back(k < from.size() && from[k].is_string() ? from[k].get<std::string>() : std::string());
                        p.tracks.erase(it);
                    }
                    Micros lo = std::numeric_limits<Micros>::max(), hi = 0;
                    for (const Track& t : content)
                        for (const Clip& c : t.clips) {
                            lo = std::min(lo, c.start);
                            hi = std::max(hi, c.end());
                        }
                    if (hi <= lo) return Json{{"clip", nullptr}, {"emptied", true}};
                    g.params["tracks"] = Json::array();
                    for (std::size_t k = 0; k < content.size(); ++k) {
                        for (Clip& c : content[k].clips) c.start -= lo;
                        Json tj = trackJson(content[k]);
                        if (!origins[k].empty()) tj["from"] = origins[k];
                        g.params["tracks"].push_back(std::move(tj));
                    }
                    g.start = lo;
                    g.in = 0;
                    g.duration = hi - lo;
                    const std::string hostId = e.value("track", std::string());
                    auto host = std::find_if(p.tracks.begin(), p.tracks.end(), [&](const Track& x) { return x.id == hostId; });
                    bool placed = false;
                    if (host != p.tracks.end()) {
                        try {
                            place(*host, g);
                            placed = true;
                        } catch (const std::exception&) {
                            // It grew into the clips beside it: a track of its own, where its content was.
                        }
                    }
                    std::string on = hostId;
                    if (!placed) {
                        Track t;
                        t.id = newId(p, 't');
                        t.kind = host != p.tracks.end() ? host->kind : "video";
                        t.name = g.params.value("name", std::string("Group"));
                        on = t.id;
                        place(t, g);
                        p.tracks.insert(p.tracks.begin() + static_cast<std::ptrdiff_t>(std::min(insertAt, p.compositeIndex())), std::move(t));
                    }
                    return Json{{"clip", g.id}, {"track", on}, {"start", toSeconds(g.start)}, {"duration", toSeconds(g.duration)}};
                });
                r.label = "Close group";
                return r;
            });

    bus.add({"project.get", "Get the project", schema(R"({"type":"object","additionalProperties":false})"), false},
            [&p](const Json&) {
                CommandResult r;
                r.value = p.toJson();
                r.value["duration"] = toSeconds(p.duration());
                return r;
            });
}

} // namespace canawesome::core
