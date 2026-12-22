// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ExportController.hpp"

#include "PortableMode.hpp"
#include "TaskbarProgress.hpp"

#include "canawesome/core/Captions.hpp"
#include "canawesome/core/Filters.hpp"
#include "canawesome/core/Crop.hpp"
#include "canawesome/plugins/Plugin.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMetaObject>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>
#include <chrono>

#include <stdexcept>

namespace canawesome::app {

namespace {

constexpr std::int64_t kNsPerUs = 1000;

} // namespace

ExportController::ExportController(QObject* parent) : QObject(parent)
{
    // The taskbar button follows the export.
    connect(this, &ExportController::stateChanged, this, [this] {
        if (running_) taskbar::setProgress(progress());
        else taskbar::clear();
    });
}

ExportController::~ExportController()
{
    cancel_ = true;
    join();
}

void ExportController::join()
{
    if (worker_.joinable()) worker_.join();
}

QString ExportController::pluginsDir()
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("plugins"));
}

QString ExportController::userPluginsDir()
{
    // With the settings: in the portable data folder, or the user's app data.
    const QString portable = portableRoot();
    return QDir(portable.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : portable + QStringLiteral("/data"))
        .filePath(QStringLiteral("plugins"));
}

std::vector<render::ExportClip> ExportController::clipsOf(const core::Project& project)
{
    std::vector<render::ExportClip> out;
    const auto transitions = core::clipTransitions(project);
    for (std::size_t t = 0; t < project.tracks.size(); ++t) {
        const auto& track = project.tracks[t];
        for (const auto& c : track.clips) {
            render::ExportClip e;
            if (c.plugin == "zoom") continue; // exported through ExportOptions::zooms
            if (c.plugin == core::kMousePlugin) {
                // A recording's mouse actions, drawn by us over its screen clip (recordings leave the cursor out).
                if (track.hidden) continue;
                const core::Media* m = project.findMedia(c.media);
                if (m == nullptr) continue;
                const QString log = ProjectController::inputLogFor(QString::fromStdString(m->path));
                if (!QFileInfo::exists(log)) continue;
                e.id = c.id;
                e.plugin = c.plugin;
                e.track = static_cast<int>(t);
                e.video = false;
                e.audio = false;
                e.muted = track.muted;
                e.startNs = c.start * kNsPerUs;
                e.inNs = c.in * kNsPerUs;
                e.durationNs = c.duration * kNsPerUs;
                e.speed = c.freeze ? 0.0 : c.speed;
                e.cursorLog = log.toStdString();
                e.cursor = core::CursorStyle::fromParams(c.params);
                e.hosts = core::mouseHosts(project, c);
                out.push_back(std::move(e));
                continue;
            }
            if (!c.plugin.empty()) {
                if (track.hidden) continue; // a hidden track's callouts and captions are left out
                e.plugin = c.plugin;
                e.paramsJson = c.params.dump();
                e.track = static_cast<int>(t);
                e.video = false;
                e.audio = false;
                e.startNs = c.start * kNsPerUs;
                e.inNs = c.in * kNsPerUs;
                e.durationNs = c.duration * kNsPerUs;
                out.push_back(std::move(e));
                continue;
            }
            const core::Media* m = project.findMedia(c.media);
            if (m == nullptr) continue;
            if (c.params.is_object() && c.params.contains("faces")) e.faces = core::Json{{"faces", c.params["faces"]}};
            e.path = m->path;
            e.id = c.id;
            e.track = static_cast<int>(t);
            e.slot = static_cast<int>(core::placementSlot(c, t));
            // A hidden track keeps its place in the length but draws nothing; a muted one is silent.
            e.video = track.kind == "video" && m->video && !track.hidden;
            // Projects saved before the probe looked for sound say audio: false; the exporter checks each file.
            e.audio = !track.muted && !c.freeze; // a freeze frame is silent
            e.startNs = c.start * kNsPerUs;
            e.inNs = c.in * kNsPerUs;
            e.durationNs = c.duration * kNsPerUs;
            e.speed = c.freeze ? 0.0 : c.speed; // one frame throughout
            e.volume = c.volume;
            e.duck = c.duck;
            e.fadeInNs = c.fadeIn * kNsPerUs;
            e.fadeOutNs = c.fadeOut * kNsPerUs;
            e.denoise = c.denoise;
            e.clarity = c.clarity;
            e.skipSpeakers = m->speakersApart;
            if (c.soundFx.is_array()) {
                for (const core::Json& fx : c.soundFx) {
                    if (fx.value("off", false) || !fx.contains("id")) continue;
                    media::MixEffect one{fx["id"].get<std::string>(), {}};
                    if (fx.contains("params") && fx["params"].is_object())
                        for (const auto& [k, v] : fx["params"].items())
                            if (v.is_number()) one.params[k] = v.get<double>();
                    e.soundFx.push_back(std::move(one));
                }
            }
            if (const auto tr = transitions.find(c.id); tr != transitions.end() && e.video) {
                e.transitionIn = tr->second.in.type;
                e.transitionInNs = tr->second.in.duration * kNsPerUs;
                e.extendNs = tr->second.extend * kNsPerUs;
                e.transitionOut = tr->second.outType;
                e.exitType = tr->second.exit.type;
                e.exitNs = tr->second.exit.duration * kNsPerUs;
            }
            if (e.video) e.keyframes = core::keyframesOf(c);
            if (e.video) e.crop = core::cropOf(c.params);
            if (e.video) e.shape = core::shapeOf(c.params);
            if (e.video) e.border = core::borderOf(c.params);
            if (e.video) e.chromaKey = core::keyOf(c.params);
            if (e.video) e.adjust = core::adjustOf(c.params);
            if (e.video || e.audio) out.push_back(std::move(e));
        }
    }
    // Filters attached to video clips: layer filters on their clip's track (core::AttachedFilter).
    for (const core::AttachedFilter& f : core::attachedFilters(project)) {
        if (project.tracks[f.track].hidden) continue;
        render::ExportClip e;
        e.plugin = "filter";
        e.paramsJson = f.params.dump();
        e.track = static_cast<int>(f.track);
        e.video = false;
        e.audio = false;
        e.startNs = f.start * kNsPerUs;
        e.durationNs = f.duration * kNsPerUs;
        out.push_back(std::move(e));
    }
    return out;
}

void ExportController::setProject(ProjectController* project)
{
    if (project == project_) return;
    if (project_ != nullptr || project == nullptr) return; // commands are registered once, on the first project
    project_ = project;
    emit projectChanged();
    core::CommandBus& bus = project->bus();
    // export.* change no project state: not undoable.
    bus.add({"export.start", "Render the timeline to a file (in the background; see export.status): a video (.mp4, .mkv), "
                             "an animation without sound (.gif, .webp, or .png with animated), the sound only (.wav) or one "
                             "picture of the frame at `from` (.png, .jpg)",
             core::Json::parse(R"({"type":"object","properties":{
                 "path":{"type":"string","minLength":1},
                 "width":{"type":"integer","minimum":16,"maximum":7680,"description":"default: the project's frame, as project.set-canvas sets it"},
                 "height":{"type":"integer","minimum":16,"maximum":4320,"description":"default: the project's frame"},
                 "fps":{"type":"integer","minimum":1,"maximum":240,"default":60},
                 "codec":{"enum":["h264","hevc"],"default":"h264"},
                 "quality":{"enum":["small","standard","high","size"],"default":"standard"},
                 "sizeMB":{"type":"number","minimum":1,"maximum":100000,"default":10},
                 "audio":{"type":"boolean","default":true},
                 "from":{"type":"number","minimum":0,"default":0},
                 "to":{"type":"number","minimum":0},
                 "captions":{"enum":["burn","file","both","none"],"default":"burn"},
                 "framing":{"enum":["fit","fill","follow"],"description":"default: fill at the project's frame size, else fit"},
                 "focusX":{"type":"number","minimum":0,"maximum":1,"description":"default: the project's frame's"},
                 "focusY":{"type":"number","minimum":0,"maximum":1,"description":"default: the project's frame's"},
                 "motionBlur":{"type":"boolean","default":false},
                 "chapters":{"type":"boolean","default":false},
                 "loudness":{"type":"number","minimum":-40,"maximum":-5},
                 "animated":{"type":"boolean","default":false,"description":"a .png is an animated PNG rather than one picture"},
                 "animation":{"type":"object","description":"how a GIF, animated PNG or WebP is written","properties":{
                     "colours":{"type":"integer","minimum":2,"maximum":256,"default":256,"description":"GIF: most colours a frame uses"},
                     "palette":{"enum":["frame","shared","gray"],"default":"frame","description":"GIF: a palette per frame, one for the whole GIF, or grays"},
                     "dither":{"enum":["none","ordered","floyd","sierra","atkinson"],"default":"none","description":"GIF: how missing colours are made up"},
                     "plays":{"type":"integer","minimum":0,"maximum":65535,"default":0,"description":"times it plays; 0 for ever"},
                     "transparentUnchanged":{"type":"boolean","default":true,"description":"GIF: leave out pixels that did not change"},
                     "tolerance":{"type":"integer","minimum":0,"maximum":255,"default":0,"description":"GIF: change per channel still counted as unchanged"},
                     "lossless":{"type":"boolean","default":false,"description":"WebP: exact pixels"},
                     "quality":{"type":"integer","minimum":0,"maximum":100,"default":80,"description":"WebP: lossy quality"}},
                     "additionalProperties":false}},
                 "required":["path"],"additionalProperties":false})"),
             false},
            [this](const core::Json& a) {
                render::ExportOptions o;
                o.path = QFileInfo(QString::fromStdString(a["path"].get<std::string>())).absoluteFilePath().toStdString();
                // The project's frame unless told otherwise: its size, and its part of the canvas.
                const core::Canvas frame = project_ != nullptr ? project_->rendered().canvas : core::Canvas{};
                const bool frameSize = !a.contains("width") && !a.contains("height");
                o.width = a.value("width", frame.width);
                o.height = a.value("height", frame.height);
                o.fps = a.value("fps", 60);
                o.codec = a.value("codec", std::string("h264"));
                o.bitrate = bitrateFor(a.value("quality", std::string("standard")), o.codec, o.width, o.height, o.fps);
                o.audio = a.value("audio", true);
                o.fromNs = static_cast<std::int64_t>(a.value("from", 0.0) * 1e9);
                if (a.contains("to")) o.toNs = static_cast<std::int64_t>(a["to"].get<double>() * 1e9);
                const std::string captions = a.value("captions", std::string("burn"));
                o.burnCaptions = captions == "burn" || captions == "both";
                const std::string framing = a.value("framing", std::string(frameSize ? "fill" : "fit"));
                o.fill = framing == "fill" || framing == "follow";
                o.followCursor = framing == "follow";
                o.focusX = a.value("focusX", frame.focusX);
                o.focusY = a.value("focusY", frame.focusY);
                o.motionBlur = a.value("motionBlur", false);
                o.loudness = a.value("loudness", 0.0);
                o.animated = a.value("animated", false);
                if (a.contains("animation")) {
                    QVariantMap settings;
                    for (const auto& [key, value] : a["animation"].items()) {
                        const QString k = QString::fromStdString(key);
                        if (value.is_string()) settings.insert(k, QString::fromStdString(value.get<std::string>()));
                        else if (value.is_boolean()) settings.insert(k, value.get<bool>());
                        else if (value.is_number()) settings.insert(k, value.get<double>());
                    }
                    o.animation = animationOptions(settings);
                }
                const bool fit = a.value("quality", std::string("standard")) == "size";
                QString why;
                if (!startParts(o, a.value("chapters", false) && !isStill(QString::fromStdString(o.path)), captions == "file" || captions == "both",
                                &why, fit ? a.value("sizeMB", 10.0) : 0.0))
                    throw std::runtime_error(why.toStdString());
                core::CommandResult r;
                r.value = {{"exporting", true}, {"path", lastOptions_.path}, {"frames", totalFrames_}, {"queued", queued_.size()}};
                if (fit) r.value["bitrate"] = bitrate_;
                if (!srt_.empty()) r.value["captionsFile"] = srtPathFor(QString::fromStdString(o.path)).toStdString();
                return r;
            });
    bus.add({"export.marker-frames",
             "Save the frame at every timeline marker as a PNG in a folder (\"01 <label>.png\", ...), in the background "
             "like an export (see export.status)",
             core::Json::parse(R"({"type":"object","properties":{
                 "folder":{"type":"string","minLength":1},
                 "width":{"type":"integer","minimum":16,"maximum":7680,"default":1920},
                 "height":{"type":"integer","minimum":16,"maximum":4320,"default":1080}},
                 "required":["folder"],"additionalProperties":false})"),
             false},
            [this](const core::Json& a) {
                const QString folder = QFileInfo(QString::fromStdString(a["folder"].get<std::string>())).absoluteFilePath();
                if (!saveMarkerFrames(folder, a.value("width", 1920), a.value("height", 1080)))
                    throw std::runtime_error(status_.toStdString());
                core::CommandResult r;
                r.value = {{"exporting", true}, {"folder", folder.toStdString()}, {"frames", totalFrames_}};
                return r;
            });
    bus.add({"export.status", "Export progress", core::Json::parse(R"({"type":"object","additionalProperties":false})"), false},
            [this](const core::Json&) {
                core::CommandResult r;
                r.value = {{"exporting", running_},
                           {"frames", frames_},
                           {"totalFrames", totalFrames_},
                           {"progress", progress()},
                           {"lastFile", lastFile_.toStdString()},
                           {"message", status_.toStdString()}};
                return r;
            });
    bus.add({"export.cancel", "Stop the running export (the file keeps what was rendered)",
             core::Json::parse(R"({"type":"object","additionalProperties":false})"), false},
            [this](const core::Json&) {
                if (!running_) throw std::runtime_error("not exporting");
                cancel_ = true;
                return core::CommandResult{};
            });
    bus.add({"export.queue-shapes", "While a video export runs, queue the same export again in other shapes, one after another: "
                                    "each is saved beside it with `suffix` added to the name; the bitrate scales with the area",
             core::Json::parse(R"({"type":"object","properties":{
                 "shapes":{"type":"array","minItems":1,"items":{"type":"object","properties":{
                     "width":{"type":"integer","minimum":16,"maximum":7680},
                     "height":{"type":"integer","minimum":16,"maximum":4320},
                     "framing":{"enum":["fit","fill"],"default":"fill"},
                     "suffix":{"type":"string","minLength":1}},
                     "required":["width","height","suffix"],"additionalProperties":false}}},
                 "required":["shapes"],"additionalProperties":false})"),
             false},
            [this](const core::Json& a) {
                QVariantList shapes;
                for (const auto& s : a["shapes"])
                    shapes.append(QVariantMap{{QStringLiteral("width"), s["width"].get<int>()},
                                              {QStringLiteral("height"), s["height"].get<int>()},
                                              {QStringLiteral("framing"), QString::fromStdString(s.value("framing", std::string("fill")))},
                                              {QStringLiteral("suffix"), QString::fromStdString(s["suffix"].get<std::string>())}});
                const int added = queueShapes(shapes);
                if (added == 0) throw std::runtime_error("no video export is running");
                core::CommandResult r;
                r.value = {{"queued", added}};
                return r;
            });

    // plugins.*: list, inspect, install (folder, .zip or GitHub), remove.
    plugins_.addCommands(bus);
}

QString ExportController::srtPathFor(const QString& videoPath)
{
    const QFileInfo f(videoPath);
    return f.dir().filePath(f.completeBaseName() + QStringLiteral(".srt"));
}

std::int64_t ExportController::bitrateFor(const std::string& quality, const std::string& codec, int width, int height, int fps)
{
    double bitsPerPixel = quality == "small" ? 0.04 : quality == "high" ? 0.16 : 0.08; // per frame; 0.08 is the encoder's own
    if (codec == "hevc") bitsPerPixel *= 2.0 / 3.0; // the same look in fewer bits
    return static_cast<std::int64_t>(bitsPerPixel * width * height * fps);
}

std::int64_t ExportController::bitrateForSize(double megabytes, double seconds, bool audio, std::int64_t cap)
{
    constexpr double kAudioBits = 256'000; // the AAC track's bitrate (render::exportTimeline)
    double bits = megabytes * 8e6 * 0.95 / std::max(seconds, 0.1);
    if (audio) bits -= kAudioBits;
    return std::clamp<std::int64_t>(static_cast<std::int64_t>(bits), 100'000, std::max<std::int64_t>(cap, 100'000));
}

media::AnimationOptions ExportController::animationOptions(const QVariantMap& settings)
{
    media::AnimationOptions a;
    a.colours = std::clamp(settings.value(QStringLiteral("colours"), a.colours).toInt(), 2, 256);
    const QString palette = settings.value(QStringLiteral("palette")).toString();
    if (palette == QStringLiteral("shared") || palette == QStringLiteral("gray")) a.palette = palette.toStdString();
    const QString dither = settings.value(QStringLiteral("dither")).toString();
    if (QStringList{QStringLiteral("ordered"), QStringLiteral("floyd"), QStringLiteral("sierra"), QStringLiteral("atkinson")}.contains(dither))
        a.dither = dither.toStdString();
    a.plays = std::clamp(settings.value(QStringLiteral("plays"), a.plays).toInt(), 0, 65535);
    a.transparentUnchanged = settings.value(QStringLiteral("transparentUnchanged"), a.transparentUnchanged).toBool();
    a.tolerance = std::clamp(settings.value(QStringLiteral("tolerance"), a.tolerance).toInt(), 0, 255);
    a.lossless = settings.value(QStringLiteral("lossless"), a.lossless).toBool();
    a.quality = std::clamp(settings.value(QStringLiteral("quality"), a.quality).toInt(), 0, 100);
    return a;
}

bool ExportController::start(const QString& path, int width, int height, int fps, const QString& captions, const QString& framing,
                             bool motionBlur, const QString& codec, const QString& quality)
{
    const render::ExportOptions o = optionsFor(path, width, height, fps, captions, framing, motionBlur, codec, quality);
    QString why;
    if (!startParts(o, splitChapters_ && !isStill(path), captions == QStringLiteral("file") || captions == QStringLiteral("both"), &why,
                    quality == QStringLiteral("size") ? targetMB_ : 0.0)) {
        status_ = why;
        emit stateChanged();
        return false;
    }
    return true;
}

bool ExportController::estimate(const QString& suffix, int width, int height, int fps, const QString& captions, const QString& framing,
                                bool motionBlur)
{
    if (running_) {
        status_ = tr("An export is already running");
        emit stateChanged();
        return false;
    }
    QString why = tr("Nothing to export: the timeline is empty");
    std::int64_t end = 0;
    if (project_ != nullptr)
        for (const auto& c : clipsOf(project_->rendered())) end = std::max(end, c.startNs + c.durationNs);
    const QString path = QDir(QDir::tempPath()).filePath(QStringLiteral("canawesome-size-%1.%2").arg(QCoreApplication::applicationPid()).arg(suffix));
    render::ExportOptions o = optionsFor(path, width, height, fps, captions, framing, motionBlur, QStringLiteral("h264"), QStringLiteral("standard"));
    if (o.toNs >= 0) end = std::min(end, o.toNs);
    const std::int64_t whole = end - o.fromNs;
    // Four seconds from the middle: long enough for what moves, short enough to come back quickly.
    constexpr std::int64_t kSampleNs = 4'000'000'000;
    const std::int64_t sample = std::min(whole, kSampleNs);
    if (sample > 0) {
        o.fromNs += (whole - sample) / 2;
        o.toNs = o.fromNs + sample;
        o.burnCaptions = captions != QStringLiteral("none");
        queued_.clear();
        estimating_ = true;
        estimateScale_ = static_cast<double>(whole) / static_cast<double>(sample);
        if (begin(o, false, &why)) {
            status_ = tr("Working out the file size…");
            emit stateChanged();
            emit estimateChanged();
            return true;
        }
        estimating_ = false;
    }
    status_ = why;
    emit stateChanged();
    return false;
}

render::ExportOptions ExportController::optionsFor(const QString& path, int width, int height, int fps, const QString& captions,
                                                   const QString& framing, bool motionBlur, const QString& codec, const QString& quality) const
{
    render::ExportOptions o;
    o.path = QFileInfo(path).absoluteFilePath().toStdString();
    o.width = width;
    o.height = height;
    o.fps = fps;
    o.codec = codec == QStringLiteral("hevc") ? "hevc" : "h264";
    o.bitrate = bitrateFor(quality.toStdString(), o.codec, width, height, fps);
    o.burnCaptions = captions == QStringLiteral("burn") || captions == QStringLiteral("both");
    o.fill = framing == QStringLiteral("fill") || framing == QStringLiteral("follow");
    o.followCursor = framing == QStringLiteral("follow");
    if (project_ != nullptr) { // a crop keeps the part of the canvas the project's frame shows
        o.focusX = project_->rendered().canvas.focusX;
        o.focusY = project_->rendered().canvas.focusY;
    }
    o.motionBlur = motionBlur;
    o.fromNs = static_cast<std::int64_t>(std::max(0.0, fromSeconds_) * 1e9);
    if (toSeconds_ > fromSeconds_) o.toNs = static_cast<std::int64_t>(toSeconds_ * 1e9);
    o.loudness = loudness_;
    o.animation = animationOptions(animation_);
    o.animated = animation_.value(QStringLiteral("animated")).toBool();
    return o;
}

bool ExportController::startParts(const render::ExportOptions& options, bool chapters, bool captionsFile, QString* why, double targetMB)
{
    if (running_) {
        *why = tr("An export is already running"); // and its queue stays as it is
        return false;
    }
    std::vector<render::ExportOptions> parts{options};
    if (chapters && project_ != nullptr) {
        std::int64_t end = options.toNs;
        if (end < 0) {
            end = 0;
            for (const auto& c : clipsOf(project_->rendered())) end = std::max(end, c.startNs + c.durationNs);
        }
        parts = chapterParts(options, end, project_->rendered().markers);
    }
    queued_.assign(parts.begin() + 1, parts.end());
    queueTargetMB_ = targetMB;
    if (!begin(parts.front(), captionsFile, why, targetMB)) {
        queued_.clear();
        return false;
    }
    return true;
}

QString ExportController::safeFileName(const QString& name)
{
    QString out;
    for (const QChar c : name) out += c.unicode() < 32 || QStringLiteral("\\/:*?\"<>|").contains(c) ? QLatin1Char(' ') : c;
    out = out.simplified();
    while (out.endsWith(QLatin1Char('.'))) out.chop(1);
    return out.left(80).trimmed();
}

std::vector<render::ExportOptions> ExportController::chapterParts(const render::ExportOptions& options, std::int64_t endNs,
                                                                  const std::vector<core::Marker>& markers)
{
    constexpr std::int64_t kShortest = 500'000'000; // a marker this close to an edge starts no chapter of its own
    struct Cut {
        std::int64_t at;
        QString name;
    };
    std::vector<Cut> cuts;
    QString firstName = tr("Intro");
    for (std::size_t i = 0; i < markers.size(); ++i) {
        const std::int64_t at = markers[i].at * 1000;
        const QString name = markers[i].label.empty() ? tr("Chapter %1").arg(i + 1) : QString::fromStdString(markers[i].label);
        if (at > options.fromNs - kShortest && at < options.fromNs + kShortest) firstName = name;
        else if (at > options.fromNs && at < endNs - kShortest && (cuts.empty() || at - cuts.back().at >= kShortest)) cuts.push_back({at, name});
    }
    if (cuts.empty()) return {options};
    cuts.insert(cuts.begin(), Cut{options.fromNs, firstName});
    const QFileInfo file(QString::fromStdString(options.path));
    const int digits = std::max(2, static_cast<int>(QString::number(cuts.size()).size()));
    std::vector<render::ExportOptions> parts;
    for (std::size_t i = 0; i < cuts.size(); ++i) {
        render::ExportOptions o = options;
        o.fromNs = cuts[i].at;
        o.toNs = i + 1 < cuts.size() ? cuts[i + 1].at : endNs;
        QString name = safeFileName(cuts[i].name);
        if (name.isEmpty()) name = tr("Chapter %1").arg(i + 1);
        o.path = file.dir()
                     .filePath(QStringLiteral("%1 - %2 %3.%4")
                                   .arg(file.completeBaseName())
                                   .arg(static_cast<int>(i + 1), digits, 10, QLatin1Char('0'))
                                   .arg(name, file.suffix()))
                     .toStdString();
        parts.push_back(std::move(o));
    }
    return parts;
}

bool ExportController::saveFrame(const QString& path, double seconds, int width, int height)
{
    render::ExportOptions o;
    o.path = QFileInfo(path).absoluteFilePath().toStdString();
    o.width = width;
    o.height = height;
    o.audio = false;
    o.fromNs = static_cast<std::int64_t>(std::max(0.0, seconds) * 1e9);
    QString why;
    if (!isStill(path) || !begin(o, false, &why)) {
        status_ = why.isEmpty() ? tr("Save the frame as .png or .jpg") : why;
        emit stateChanged();
        return false;
    }
    return true;
}

QString ExportController::markerFrameName(int index, int count, const QString& label)
{
    static const QRegularExpression bad(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]"));
    QString name = label.trimmed();
    name.replace(bad, QStringLiteral(" "));
    name = name.simplified();
    while (name.endsWith(QLatin1Char('.'))) name.chop(1); // Windows drops trailing dots
    name = name.left(80).trimmed();
    if (name.isEmpty()) name = tr("Marker %1").arg(index + 1);
    const int digits = std::max(2, static_cast<int>(QString::number(count).size()));
    return QStringLiteral("%1 %2.png").arg(index + 1, digits, 10, QLatin1Char('0')).arg(name);
}

bool ExportController::saveMarkerFrames(const QString& folder, int width, int height)
{
    const auto fail = [this](const QString& why) {
        status_ = why;
        emit stateChanged();
        return false;
    };
    if (running_) return fail(tr("An export is already running"));
    if (project_ == nullptr) return fail(tr("No project"));
    const auto markers = project_->rendered().markers;
    if (markers.empty()) return fail(tr("No markers: add one with Ctrl+M or the Marker button first"));
    std::vector<render::ExportClip> clips = clipsOf(project_->rendered());
    if (clips.empty()) return fail(tr("Nothing to export: the timeline is empty"));
    if (!QDir().mkpath(folder)) return fail(tr("Cannot create %1").arg(QDir::toNativeSeparators(folder)));
    join();

    render::ExportOptions base;
    base.width = width;
    base.height = height;
    base.audio = false;
    base.pluginsDir = pluginsDir().toStdString();
    base.userPluginsDir = userPluginsDir().toStdString();
    base.zooms = core::zoomRegions(project_->rendered());
    base.trackKinds = core::trackKinds(project_->rendered());
    base.look = core::lookOf(project_->rendered().look);
    base.markers = markers;
    std::vector<render::ExportOptions> jobs;
    for (std::size_t i = 0; i < markers.size(); ++i) {
        render::ExportOptions o = base;
        o.path = QDir(folder).filePath(markerFrameName(static_cast<int>(i), static_cast<int>(markers.size()),
                                                       QString::fromStdString(markers[i].label)))
                     .toStdString();
        o.fromNs = markers[i].at * 1000; // micros to nanoseconds
        jobs.push_back(std::move(o));
    }
    srt_.clear();
    cancel_ = false;
    running_ = true;
    frames_ = 0;
    totalFrames_ = static_cast<std::int64_t>(jobs.size());
    status_ = tr("Saving %1 marker frames to %2").arg(jobs.size()).arg(QDir::toNativeSeparators(folder));
    emit stateChanged();

    worker_ = std::thread([this, clips = std::move(clips), jobs = std::move(jobs), folder] {
        render::ExportResult result;
        QString error;
        std::int64_t saved = 0;
        const auto started = std::chrono::steady_clock::now();
        for (const auto& o : jobs) {
            if (cancel_) {
                result.cancelled = true;
                break;
            }
            try {
                render::exportTimeline(clips, o, {}, &cancel_);
            } catch (const std::exception& e) {
                error = QString::fromUtf8(e.what());
                break;
            }
            ++saved;
            QMetaObject::invokeMethod(this, [this, saved] {
                frames_ = saved;
                emit stateChanged();
            }, Qt::QueuedConnection);
        }
        result.path = folder.toStdString();
        result.frames = saved;
        result.elapsedS = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        QMetaObject::invokeMethod(this, [this, result, error] { done(result, error); }, Qt::QueuedConnection);
    });
    return true;
}

bool ExportController::isStill(const QString& path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QStringLiteral("png") || suffix == QStringLiteral("jpg") || suffix == QStringLiteral("jpeg");
}

bool ExportController::isAnimation(const QString& path, bool animatedPng)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QStringLiteral("gif") || suffix == QStringLiteral("webp") || suffix == QStringLiteral("apng") ||
           (animatedPng && suffix == QStringLiteral("png"));
}

bool ExportController::begin(const render::ExportOptions& options, bool captionsFile, QString* why, double targetMB)
{
    if (running_) {
        *why = tr("An export is already running");
        return false;
    }
    if (project_ == nullptr) {
        *why = tr("No project");
        return false;
    }
    std::vector<render::ExportClip> clips = clipsOf(project_->rendered());
    if (clips.empty()) {
        *why = tr("Nothing to export: the timeline is empty");
        return false;
    }
    std::int64_t end = options.toNs;
    if (end < 0) {
        end = 0;
        for (const auto& c : clips) end = std::max(end, c.startNs + c.durationNs);
    }
    if (end <= options.fromNs) {
        *why = tr("Nothing to export in that range");
        return false;
    }
    join(); // the last export's thread has finished; reap it
    render::ExportOptions withPlugins = options;
    const QString target = QString::fromStdString(options.path);
    if (targetMB > 0 && !isStill(target) && !isAnimation(target) && !target.endsWith(QStringLiteral(".wav"), Qt::CaseInsensitive)) {
        withPlugins.bitrate = bitrateForSize(targetMB, static_cast<double>(end - options.fromNs) / 1e9, options.audio,
                                             bitrateFor("high", options.codec, options.width, options.height, options.fps));
    }
    bitrate_ = withPlugins.bitrate;
    if (withPlugins.pluginsDir.empty()) withPlugins.pluginsDir = pluginsDir().toStdString();
    if (withPlugins.userPluginsDir.empty()) withPlugins.userPluginsDir = userPluginsDir().toStdString();
    withPlugins.zooms = core::zoomRegions(project_->rendered());
    withPlugins.trackKinds = core::trackKinds(project_->rendered());
    withPlugins.look = core::lookOf(project_->rendered().look);
    withPlugins.markers = project_->rendered().markers;
    // The captions file is written when the video is done, from the timeline as it is now.
    srt_.clear();
    if (captionsFile) {
        const auto captions = core::captionsInRange(core::projectCaptions(project_->rendered()), options.fromNs / 1000,
                                                    options.toNs < 0 ? -1 : options.toNs / 1000);
        if (!captions.empty()) srt_ = core::toSrt(captions);
    }
    cancel_ = false;
    running_ = true;
    frames_ = 0;
    totalFrames_ = isStill(QString::fromStdString(options.path)) && !isAnimation(QString::fromStdString(options.path), options.animated)
                       ? 1
                       : std::max<std::int64_t>(1, ((end - options.fromNs) * options.fps + 999'999'999) / 1'000'000'000);
    status_ = tr("Exporting %1").arg(QDir::toNativeSeparators(QString::fromStdString(options.path)));
    emit stateChanged();

    // The worker gets a copy of the timeline, so editing during an export changes nothing in the file.
    lastOptions_ = withPlugins;
    lastCaptionsFile_ = captionsFile;
    if (!queued_.empty()) status_ += tr(" (%1 more queued)").arg(queued_.size());
    worker_ = std::thread([this, clips = std::move(clips), options = std::move(withPlugins)] {
        render::ExportResult result;
        QString error;
        try {
            std::int64_t shown = -1;
            result = render::exportTimeline(
                clips, options,
                [this, &shown](const render::ExportProgress& p) {
                    // A few updates a second are plenty for a progress bar.
                    if (p.frames - shown < std::max<std::int64_t>(1, p.totalFrames / 200) && p.frames != p.totalFrames) return;
                    shown = p.frames;
                    QMetaObject::invokeMethod(this, [this, f = p.frames] {
                        frames_ = f;
                        emit stateChanged();
                    }, Qt::QueuedConnection);
                },
                &cancel_);
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
            result.path = options.path;
        }
        QMetaObject::invokeMethod(this, [this, result, error] { done(result, error); }, Qt::QueuedConnection);
    });
    return true;
}

void ExportController::done(const render::ExportResult& result, const QString& error)
{
    join();
    running_ = false;
    if (estimating_) { // estimate()'s sample: its size, scaled to the whole part; the file goes
        estimating_ = false;
        const QString sample = QString::fromStdString(result.path);
        const qint64 bytes = QFileInfo(sample).size();
        QFile::remove(sample);
        if (error.isEmpty() && !result.cancelled && bytes > 0) {
            estimateBytes_ = static_cast<double>(bytes) * estimateScale_;
            status_ = tr("About %1 at these settings").arg(QLocale().formattedDataSize(static_cast<qint64>(estimateBytes_)));
        } else {
            estimateBytes_ = -1;
            status_ = error.isEmpty() ? tr("Stopped working out the file size") : tr("Could not work out the file size: %1").arg(error);
        }
        emit stateChanged();
        emit estimateChanged();
        return;
    }
    const QString path = QDir::toNativeSeparators(QString::fromStdString(result.path));
    if (error.isEmpty() && !srt_.empty()) {
        QFile f(srtPathFor(QString::fromStdString(result.path)));
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(QByteArray::fromStdString(srt_)) < 0) {
            status_ = tr("Exported, but could not write %1").arg(QDir::toNativeSeparators(f.fileName()));
        }
    }
    srt_.clear();
    if (error.isEmpty()) {
        frames_ = result.frames;
        lastFile_ = path;
        if (QFileInfo(path).isDir())
            status_ = (result.cancelled ? tr("Stopped after %1 marker frames, in %2") : tr("Saved %1 marker frames to %2"))
                          .arg(result.frames)
                          .arg(path);
        else if (isStill(path) && result.encoder != "apng" && !result.cancelled)
            status_ = tr("Saved the frame: %1").arg(path);
        else
            status_ = (result.cancelled ? tr("Export cancelled after %1 s: %2 (%4)") : tr("Exported %1 s in %3 s: %2 (%4)"))
                          .arg(result.durationS, 0, 'f', 1)
                          .arg(path)
                          .arg(result.elapsedS, 0, 'f', 1)
                          .arg(QLocale().formattedDataSize(QFileInfo(path).size()));
    } else {
        status_ = tr("Export failed: %1").arg(error);
    }
    emit stateChanged();
    if (result.elapsedS > 10 || !error.isEmpty()) taskbar::flashIfInBack(); // a long one, or a failure, while in the back
    emit finished(path, error);
    // The next shape of queueShapes, unless this one failed or was cancelled.
    if (!error.isEmpty() || result.cancelled) queued_.clear();
    if (!queued_.empty()) {
        const render::ExportOptions next = queued_.front();
        queued_.erase(queued_.begin());
        QString why;
        if (!begin(next, lastCaptionsFile_, &why, queueTargetMB_)) {
            queued_.clear();
            status_ = why;
            emit stateChanged();
        }
    }
}

int ExportController::queueShapes(const QVariantList& shapes)
{
    const QString main = QString::fromStdString(lastOptions_.path);
    if (!running_ || isStill(main) || isAnimation(main) || main.endsWith(QStringLiteral(".wav"), Qt::CaseInsensitive)) return 0;
    // Every export already lined up (the running one and its chapters) again in each shape.
    std::vector<render::ExportOptions> jobs{lastOptions_};
    jobs.insert(jobs.end(), queued_.begin(), queued_.end());
    int added = 0;
    for (const QVariant& v : shapes) {
        const QVariantMap s = v.toMap();
        for (const render::ExportOptions& job : jobs) {
            render::ExportOptions o = job;
            o.width = s.value(QStringLiteral("width"), 1920).toInt();
            o.height = s.value(QStringLiteral("height"), 1080).toInt();
            if (o.width < 16 || o.height < 16) continue;
            o.fill = s.value(QStringLiteral("framing")).toString() == QStringLiteral("fill");
            const double area = static_cast<double>(job.width) * job.height;
            if (o.bitrate > 0 && area > 0) o.bitrate = static_cast<std::int64_t>(static_cast<double>(o.bitrate) * o.width * o.height / area);
            const QFileInfo file(QString::fromStdString(job.path));
            o.path = file.dir()
                         .filePath(file.completeBaseName() + s.value(QStringLiteral("suffix")).toString() + QStringLiteral(".") + file.suffix())
                         .toStdString();
            queued_.push_back(std::move(o));
            ++added;
        }
    }
    if (added > 0) {
        status_ += tr(" (%1 more queued)").arg(queued_.size());
        emit stateChanged();
    }
    return added;
}

} // namespace canawesome::app
