// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The Modifiers palette's transitions and templates (ProjectController.hpp).

#include "ProjectController.hpp"

#include "UserShaders.hpp"

#include "canawesome/core/TransitionCatalog.hpp"
#include "canawesome/core/Transitions.hpp"
#include "canawesome/render/Layout.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cmath>
#include <exception>
#include <string>
#include <vector>

namespace canawesome::app {

namespace {

QVariant variantOf(const core::Json& j)
{
    const QByteArray text = QByteArray::fromStdString(core::Json{{"v", j}}.dump());
    return QJsonDocument::fromJson(text).object().value(QStringLiteral("v")).toVariant();
}

core::Json jsonOf(const QVariant& v)
{
    const QByteArray text = QJsonDocument(QJsonObject{{QStringLiteral("v"), QJsonValue::fromVariant(v)}}).toJson(QJsonDocument::Compact);
    return core::Json::parse(text.toStdString())["v"];
}

constexpr double kW = 1920, kH = 1080;

core::Json slot(double x, double y, double w, double h, const char* shape = "rect")
{
    return core::Json{{"x", std::round(x)}, {"y", std::round(y)}, {"w", std::round(w)}, {"h", std::round(h)}, {"track", ""}, {"shape", shape}};
}

// A grid of cols x rows pictures inside a margin, `gap` apart.
core::Json grid(int cols, int rows, double margin, double gap)
{
    core::Json out = core::Json::array();
    const double w = (kW - 2 * margin - (cols - 1) * gap) / cols, h = (kH - 2 * margin - (rows - 1) * gap) / rows;
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < cols; ++c) out.push_back(slot(margin + c * (w + gap), margin + r * (h + gap), w, h));
    return out;
}

// The layouts offered: slots are in canvas pixels; the first slot gets the bottom video track (usually the
// screen recording), the next the one above, and so on.
const core::Json& layouts()
{
    static const core::Json all = [] {
        core::Json l = core::Json::array();
        auto add = [&](const char* id, const char* name, const char* tip, core::Json places, const char* style = "plain",
                       const char* background = "#101418", double gap = 16) {
            l.push_back({{"layout", id}, {"name", name}, {"tip", tip}, {"slots", places}, {"style", style},
                         {"background", background}, {"gap", gap}, {"accent", "#e23b2e"}});
        };
        add("webcam", "Webcam overlay", "The screen fills the frame with the webcam in a rounded corner.",
            core::Json::array({slot(0, 0, kW, kH), slot(kW - 520, kH - 310, 480, 270, "rounded")}));
        add("webcam-bubble", "Webcam bubble", "The screen with the webcam in a circle at the bottom left.",
            core::Json::array({slot(0, 0, kW, kH), slot(40, kH - 340, 300, 300, "circle")}));
        add("webcam-side", "Screen and webcam side by side", "The screen large on the left, the webcam in a column on the right.",
            core::Json::array({slot(24, 135, 1440, 810), slot(1488, 270, 408, 540)}));
        add("two-webcams", "Two webcams", "Two people side by side, as in an interview.", grid(2, 1, 40, 24));
        add("three-webcams", "Three webcams", "Three people in a row.",
            core::Json::array({slot(24, 270, 608, 540), slot(656, 270, 608, 540), slot(1288, 270, 608, 540)}));
        add("four-webcams", "Four webcams", "Four people in a two by two grid.", grid(2, 2, 24, 16));
        add("screen-two-webcams", "Screen and two webcams", "The screen with two webcams stacked on the right.",
            core::Json::array({slot(24, 135, 1440, 810), slot(1488, 135, 408, 395), slot(1488, 550, 408, 395)}));
        add("split", "Split screen", "Two pictures side by side, each half the frame.", grid(2, 1, 0, 8));
        add("split-vertical", "Split screen (stacked)", "One picture above the other.", grid(1, 2, 0, 8));
        add("pip", "Picture in picture", "One picture full frame with a second one inset at the top right.",
            core::Json::array({slot(0, 0, kW, kH), slot(kW - 680, 40, 640, 360)}));
        add("comic", "Comic-book panels", "Inked panels on halftone paper, like a 1960s or 70s comic page.",
            core::Json::array({slot(60, 60, 1100, 560), slot(1200, 60, 660, 560), slot(60, 660, 660, 360), slot(760, 660, 1100, 360)}),
            "comic", "#f4ecd8", 40);
        add("comic-strip", "Comic strip", "Three panels in a row, as in a newspaper strip.",
            core::Json::array({slot(60, 200, 580, 680), slot(670, 200, 580, 680), slot(1280, 200, 580, 680)}), "comic", "#f4ecd8", 30);
        add("quad-film", "Quad film split", "Four frames of film stock in a two by two grid, with sprocket holes.",
            core::Json::array({slot(80, 80, 840, 400), slot(1000, 80, 840, 400), slot(80, 600, 840, 400), slot(1000, 600, 840, 400)}),
            "film", "#000000", 80);
        return l;
    }();
    return all;
}

const core::Json* layoutById(const std::string& id)
{
    for (const auto& l : layouts())
        if (l["layout"] == id) return &l;
    return nullptr;
}

QString userTransitionsDir() { return QFileInfo(userShadersDir()).dir().filePath(QStringLiteral("transitions")); }

// The user's own transitions: one .json file each ({name, group, tip, type, duration, effect or code, p1..p3}).
core::Json userTransitions()
{
    core::Json out = core::Json::array();
    const QDir dir(userTransitionsDir());
    for (const QFileInfo& f : dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile file(f.filePath());
        if (!file.open(QIODevice::ReadOnly) || file.size() > 256 * 1024) continue;
        try {
            core::Json e = core::Json::parse(file.readAll().toStdString());
            if (!e.is_object()) continue;
            const std::string type = e.value("type", std::string("dissolve"));
            if (std::find(core::transitionTypes().begin(), core::transitionTypes().end(), type) == core::transitionTypes().end()) continue;
            e["type"] = type;
            if (!e.contains("name") || !e["name"].is_string()) e["name"] = f.completeBaseName().toStdString();
            if (!e.contains("group") || !e["group"].is_string()) e["group"] = "Yours";
            e["duration"] = std::clamp(e.value("duration", 0.8), 0.1, 5.0);
            e["file"] = f.filePath().toStdString();
            out.push_back(std::move(e));
        } catch (const std::exception&) {
            // Not JSON: left out of the palette.
        }
    }
    return out;
}

} // namespace

QString ProjectController::userTransitionsFolder() const
{
    const QString dir = userTransitionsDir();
    QDir().mkpath(dir);
    return dir;
}

QVariantList ProjectController::transitionCatalog() const
{
    core::Json all = core::transitionCatalog();
    for (auto& e : userTransitions()) all.push_back(std::move(e));
    return variantOf(all).toList();
}

QVariantList ProjectController::templateLayouts()
{
    static const QVariantList list = variantOf(layouts()).toList();
    return list;
}

bool ProjectController::applyTransition(const QString& clipId, const QString& at, const QVariantMap& entry, double seconds)
{
    try {
        const core::Json e = jsonOf(entry);
        const std::string id = clipId.toStdString();
        const core::Clip* clip = nullptr;
        for (const auto& t : project_.tracks)
            for (const auto& c : t.clips)
                if (c.id == id) clip = &c;
        if (clip == nullptr) throw std::runtime_error("no clip " + id);
        const bool end = at == QStringLiteral("end");
        const double length = std::clamp(seconds > 0 ? seconds : e.value("duration", 0.8), 0.1,
                                         std::min(5.0, static_cast<double>(clip->duration) / 1e6));
        const core::Json effect = core::transitionEffectFilter(e, length);
        bus_.beginGroup("Add " + e.value("name", std::string("transition")));
        bool did = false; // something to take back if a later step is refused
        try {
            bus_.execute("clip.set-transition", {{"clip", id}, {"type", e.value("type", std::string("dissolve"))},
                                                 {"duration", length}, {"at", end ? "end" : "start"}});
            did = true;
            if (!effect.is_null()) {
                const double start = (static_cast<double>(end ? clip->end() : clip->start) / 1e6) - (end ? length : 0.0);
                bus_.execute("filter.add", {{"start", std::max(0.0, start)}, {"duration", length}, {"scope", "frame"},
                                            {"filters", core::Json::array({effect})}, {"name", e.value("name", std::string("Transition"))}});
            }
        } catch (...) {
            bus_.endGroup();
            if (did) undo();
            throw;
        }
        bus_.endGroup();
        setError({});
        return true;
    } catch (const std::exception& ex) {
        setError(QString::fromUtf8(ex.what()));
        return false;
    }
}

namespace {

// Fits the clips of each slot's track (those under the template clip) into the slot: crop to the slot's shape,
// then size and place. Assumes the pictures are 16:9, as recordings fill the canvas. Motion moves and sizes
// a picture from where its track puts it (render::placeTrack: the first track fills the frame, the others
// start as tiles), so the keyframe is worked out from that place.
void fitTemplate(core::CommandBus& bus, const core::Project& p, const core::Clip& tmpl)
{
    const core::Json places = tmpl.params.value("slots", core::Json::array());
    if (!places.is_array()) return;
    const std::string style = tmpl.params.value("style", std::string("plain"));
    for (const auto& s : places) {
        const std::string track = s.value("track", std::string());
        if (track.empty()) continue;
        const double sx = s.value("x", 0.0), sy = s.value("y", 0.0), sw = std::max(16.0, s.value("w", kW)), sh = std::max(16.0, s.value("h", kH));
        const double aspect = sw / sh, full = kW / kH;
        // The whole picture's width once fitted (before the crop takes its sides or top and bottom).
        double width = kW, cropX = 0, cropY = 0;
        if (aspect < full) {
            width = sh * full;
            cropX = std::clamp((1 - aspect / full) / 2, 0.0, 0.45);
        } else {
            width = sw;
            cropY = std::clamp((1 - full / aspect) / 2, 0.0, 0.45);
        }
        const std::string shape = s.value("shape", std::string("rect"));
        for (std::size_t index = 0; index < p.tracks.size(); ++index) {
            const auto& t = p.tracks[index];
            if (t.id != track || t.kind != "video") continue;
            for (const auto& c : t.clips) {
                if (!c.plugin.empty() || c.end() <= tmpl.start || c.start >= tmpl.end()) continue;
                const QRectF base = render::placeTrack(core::placementSlot(c, index), QSizeF(kW, kH)).rect;
                const double scale = width / base.width();
                bus.execute("clip.set-crop", {{"clip", c.id}, {"left", cropX}, {"right", cropX}, {"top", cropY}, {"bottom", cropY}});
                bus.execute("clip.set-keyframe", {{"clip", c.id}, {"at", static_cast<double>(c.start) / 1e6}, {"mode", "clip"},
                                                  {"x", sx + sw / 2 - base.center().x()}, {"y", sy + sh / 2 - base.center().y()},
                                                  {"scale", std::clamp(scale, 0.05, 10.0)}});
                bus.execute("clip.set-shape", {{"clip", c.id}, {"shape", shape == "circle" || shape == "rounded" ? shape : "rect"}});
                const bool ring = shape != "rect" && style == "plain";
                bus.execute("clip.set-border", {{"clip", c.id}, {"width", ring ? 0.012 : 0.0}, {"color", "#ffffff"}});
            }
        }
    }
}

const core::Clip* findClip(const core::Project& p, const std::string& id)
{
    for (const auto& t : p.tracks)
        for (const auto& c : t.clips)
            if (c.id == id) return &c;
    return nullptr;
}

} // namespace

QString ProjectController::addTemplate(const QString& layout, double at, double seconds)
{
    try {
        const core::Json* l = layoutById(layout.toStdString());
        if (l == nullptr) throw std::runtime_error("no template called \"" + layout.toStdString() + "\"");
        const auto atMicros = static_cast<core::Micros>(std::llround(at * 1e6));
        // The video tracks with a picture at `at`, bottom first.
        std::vector<std::string> tracks;
        for (const auto& t : project_.tracks) {
            if (t.kind != "video") continue;
            for (const auto& c : t.clips)
                if (c.plugin.empty() && c.start <= atMicros && atMicros < c.end()) {
                    tracks.push_back(t.id);
                    break;
                }
        }
        core::Json params = *l;
        params.erase("name");
        params.erase("tip");
        for (std::size_t i = 0; i < params["slots"].size() && i < tracks.size(); ++i) params["slots"][i]["track"] = tracks[i];
        bus_.beginGroup("Add template " + l->value("name", std::string()));
        std::string id;
        bool did = false;
        try {
            const core::Json track = bus_.execute("track.add", {{"kind", "overlay"}, {"name", l->value("name", std::string("Template"))}, {"at", 0}});
            did = true;
            const core::Json clip = bus_.execute("annotation.add", {{"kind", "template"}, {"start", std::max(0.0, at)},
                                                                    {"duration", std::max(0.1, seconds)}, {"track", track["id"]}, {"params", params}});
            id = clip.value("id", std::string());
            if (const core::Clip* c = findClip(project_, id)) fitTemplate(bus_, project_, *c);
        } catch (...) {
            bus_.endGroup();
            if (did) undo();
            throw;
        }
        bus_.endGroup();
        setError({});
        return QString::fromStdString(id);
    } catch (const std::exception& ex) {
        setError(QString::fromUtf8(ex.what()));
        return {};
    }
}

bool ProjectController::setTemplate(const QString& clipId, const QVariantMap& params)
{
    try {
        const std::string id = clipId.toStdString();
        const core::Clip* c = findClip(project_, id);
        if (c == nullptr || c->plugin != "template") throw std::runtime_error(id + " is not a template");
        bus_.beginGroup("Change template");
        bool did = false;
        try {
            bus_.execute("annotation.set", {{"clip", id}, {"params", jsonOf(params)}});
            did = true;
            if (const core::Clip* now = findClip(project_, id)) fitTemplate(bus_, project_, *now);
        } catch (...) {
            bus_.endGroup();
            if (did) undo();
            throw;
        }
        bus_.endGroup();
        setError({});
        return true;
    } catch (const std::exception& ex) {
        setError(QString::fromUtf8(ex.what()));
        return false;
    }
}

} // namespace canawesome::app
