// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ProjectController.hpp"

#include "AudioEditor.hpp"
#include "PortableMode.hpp"
#include "UserShaders.hpp"

#include "canawesome/core/AutoZoom.hpp"
#include "canawesome/core/Keys.hpp"
#include "canawesome/core/Cursor.hpp"
#include "canawesome/core/Crop.hpp"
#include "canawesome/core/Fillers.hpp"
#include "canawesome/core/Filters.hpp"
#include "canawesome/core/Keyframes.hpp"
#include "canawesome/core/Pauses.hpp"
#include "canawesome/core/Transitions.hpp"
#include "canawesome/media/AudioReader.hpp"
#include "canawesome/media/Repair.hpp"
#include "canawesome/media/VideoDecoder.hpp"
#include "canawesome/render/Effects.hpp"
#include "canawesome/media/GifWriter.hpp"
#include "canawesome/vision/Depth.hpp"
#include "canawesome/vision/Faces.hpp"
#include "canawesome/render/Layout.hpp"
#include "canawesome/render/Models.hpp"

#include <QClipboard>
#include <QColor>
#include <QCryptographicHash>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <exception>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace canawesome::app {

namespace {

// A clip's keyframes for QML and the preview: [{at (s in the file), x, y, scale, opacity, rotation, ease}].
QVariantList keyframeList(const core::Clip& c)
{
    QVariantList out;
    for (const core::Keyframe& k : core::keyframesOf(c)) {
        out.append(QVariantMap{{QStringLiteral("at"), static_cast<double>(k.at) / 1e6},
                               {QStringLiteral("x"), k.motion.x},
                               {QStringLiteral("y"), k.motion.y},
                               {QStringLiteral("scale"), k.motion.scale},
                               {QStringLiteral("opacity"), k.motion.opacity},
                               {QStringLiteral("rotation"), k.motion.rotation},
                               {QStringLiteral("sx"), k.motion.sx},
                               {QStringLiteral("sy"), k.motion.sy},
                               {QStringLiteral("corners"), QVariantList(k.motion.corners.begin(), k.motion.corners.end())},
                               {QStringLiteral("ease"), QString::fromLatin1(core::easeName(k.ease))}});
    }
    return out;
}

QVariant toVariant(const core::Json& j)
{
    if (j.is_null()) return QVariant::fromValue(nullptr);
    // Wrap scalars so QJsonDocument can carry them, then unwrap.
    const QByteArray text = QByteArray::fromStdString(core::Json{{"v", j}}.dump());
    return QJsonDocument::fromJson(text).object().value(QStringLiteral("v")).toVariant();
}

core::Json toJson(const QVariantMap& map)
{
    return core::Json::parse(QJsonDocument(QJsonObject::fromVariantMap(map)).toJson(QJsonDocument::Compact).toStdString());
}

// A saved project keeps each media file's absolute path and, next to it, the path relative to the project
// file's folder. Opening uses the relative path when that file exists, else the absolute one, so a project
// folder moved or copied together with its media opens with the media next to it (decision 0022).
void addRelativePaths(core::Json& project, const QString& projectFile)
{
    const QDir folder = QFileInfo(projectFile).absoluteDir();
    for (auto& m : project["media"]) {
        const QString path = QString::fromStdString(m.value("path", std::string()));
        if (path.isEmpty()) continue;
        const QString relative = folder.relativeFilePath(path);
        // A file on another drive has no relative path; Qt then returns it absolute.
        if (QDir::isRelativePath(relative)) m["relative"] = QDir::fromNativeSeparators(relative).toStdString();
    }
}

int resolveRelativePaths(core::Json& project, const QString& projectFile)
{
    const QDir folder = QFileInfo(projectFile).absoluteDir();
    int moved = 0;
    if (!project.contains("media")) return 0;
    for (auto& m : project["media"]) {
        const QString path = QString::fromStdString(m.value("path", std::string()));
        const QString relative = QString::fromStdString(m.value("relative", std::string()));
        m.erase("relative");
        if (relative.isEmpty()) continue;
        // The file next to the project wins when it is there (a copied project folder uses its own copies);
        // otherwise the absolute path stands.
        const QString candidate = QDir::cleanPath(folder.absoluteFilePath(relative));
        if (!QFileInfo::exists(candidate)) continue;
        if (QFileInfo(candidate) == QFileInfo(path)) continue; // the same file
        m["path"] = candidate.toStdString();
        ++moved;
    }
    return moved;
}

// How long a picture's clip is when it is added; trim it to taste.
constexpr double kStillSeconds = 5.0;

// clip.add's params, plus a length for a picture (its media is a day long).
QVariantMap clipParams(const QString& path, QVariantMap params)
{
    if (media::isStillImage(path.toStdString()) || media::isAnimatedPicture(path.toStdString())) params.insert(QStringLiteral("duration"), kStillSeconds);
    return params;
}

double seconds(core::Micros us)
{
    return static_cast<double>(us) / 1e6;
}

// A clip's attached filters for the strip: [{id, start (on the timeline), duration, name}].
QVariantList attachedList(const core::Clip& c)
{
    QVariantList out;
    if (!c.params.is_object() || !c.params.contains("attached") || !c.params["attached"].is_array()) return out;
    for (const core::Json& e : c.params["attached"]) {
        out.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(e.value("id", std::string()))},
                               {QStringLiteral("start"), seconds(c.start) + e.value("start", 0.0)},
                               {QStringLiteral("duration"), e.value("duration", 0.0)},
                               {QStringLiteral("name"), QString::fromStdString(core::filterClipName(e.value("params", core::Json::object())))}});
    }
    return out;
}

// A video clip's transition at its start ("transition") or end ("transitionOut"): {type, duration}, or null.
QVariant transitionMap(const core::Clip& c, const char* key)
{
    const core::Transition t = core::transitionOf(c, key);
    if (t.type.empty()) return {};
    return QVariantMap{{QStringLiteral("type"), QString::fromStdString(t.type)}, {QStringLiteral("duration"), seconds(t.duration)}};
}

ProjectController::Probe probeWithFfmpeg(const QString& path)
{
    // Opening the decoders reads the container header; nothing is decoded.
    ProjectController::Probe p;
    std::unique_ptr<media::AudioReader> sound;
    try {
        sound = media::AudioReader::open(path.toStdString());
        p.audio = sound->streams() > 0;
    } catch (const std::exception&) {
        p.audio = false;
    }
    media::DecoderOptions opts;
    opts.hardware = "none";
    try {
        const auto decoder = media::VideoDecoder::open(path.toStdString(), opts);
        p.seconds = static_cast<double>(decoder->info().durationNs) / 1e9;
    } catch (const std::exception&) {
        // Sound only (music, a voice-over): fine, if it says how long it is.
        if (!p.audio || sound->durationNs() <= 0) throw;
        p.video = false;
        p.seconds = static_cast<double>(sound->durationNs()) / 1e9;
    }
    return p;
}

// A command's summary can run on ("Change a clip's volume (1 as recorded...), its fade..."): its first phrase.
std::string shortStepLabel(const std::string& label)
{
    std::string s = label.substr(0, std::min({label.find(" ("), label.find(": "), label.find(", "), label.find(". "), label.find("; ")}));
    if (s.size() > 80) s = s.substr(0, 77) + "...";
    return s;
}

} // namespace

ProjectController::ProjectController(QObject* parent) : QObject(parent), prober_(probeWithFfmpeg)
{
    core::addTimelineCommands(bus_, project_);
    bus_.setObserver([this](const std::string& kind, const std::string& name, const core::Json& params) {
        // Any command may have changed the project. The lists go before the signal, because QML reads the
        // properties again before any slot connected to it runs.
        forgetLists();
        if (name.empty()) {
            // The bus's own: a trial begun, kept or dropped, or undone steps committed. Journalled, so a
            // recovery replays them; a dropped trial puts the project back as it was.
            if (!replaying_) journal_.append(kind, name, params);
            if (kind != "trial") emit changed();
            return;
        }
        if (!bus_.undoable(name)) return; // queries and record.* change nothing in the project
        if (!replaying_) journal_.append(kind, name, params);
        modified_ = true;
        emit changed();
    });
    // Every undo step, undo and redo goes in the project's history log, saved with it.
    bus_.setStepObserver([this](const std::string& kind, const std::string& label) {
        const std::string shortLabel = kind == "commit" ? label : shortStepLabel(label);
        core::Json entry = {{"at", QDateTime::currentDateTime().toString(Qt::ISODate).toStdString()}, {"kind", kind}, {"label", shortLabel}};
        if (bus_.source() == "agent") entry["agent"] = true;
        if (!actingAgent_.empty()) entry["agentName"] = actingAgent_; // which agent (its MCP client, canawesome-cli)
        project_.history.push_back(std::move(entry));
        if (project_.history.size() > core::Project::kMaxHistory)
            project_.history.erase(project_.history.begin(), project_.history.begin() + static_cast<std::ptrdiff_t>(project_.history.size() - core::Project::kMaxHistory));
        emit historyChanged();
    });
    connect(this, &ProjectController::changed, this, &ProjectController::historyChanged); // a new or opened project

    // Journals live with the settings: in the portable data folder, or the user's app data.
    const QString portable = portableRoot();
    autosaveDir_ = (portable.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : portable + QStringLiteral("/data")) +
                   QStringLiteral("/autosave");
    QDir().mkpath(autosaveDir_);
    journalPath_ = QDir(autosaveDir_).filePath(QStringLiteral("session-%1-%2.journal")
                                                   .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")))
                                                   .arg(QCoreApplication::applicationPid()));
    lock_ = std::make_unique<QLockFile>(journalPath_ + QStringLiteral(".lock"));
    lock_->setStaleLockTime(0); // only a lock whose process is gone is stale, however old
    if (!lock_->tryLock(0)) qWarning("autosave: cannot lock %s", qPrintable(journalPath_));
    scanRecoverable();
    restartJournal();
    addProjectCommands();
    connect(&waveforms_, &Waveforms::ready, this, [this] {
        ++waveformVersion_;
        emit waveformsChanged();
    });
    connect(&transcription_, &Transcription::changed, this, &ProjectController::transcribeChanged);
    connect(&speechModels_, &SpeechModels::changed, this, &ProjectController::speechChanged);
    connect(&speechModels_, &SpeechModels::finished, this, [this](bool ok) {
        setError(ok ? QString() : tr("Speech model download failed: %1").arg(speechModels_.lastError()));
    });
}

// Commands that need the app (FFmpeg probing, files on disk): for agents, the CLI and the socket. None is
// undoable itself; project.add-files and project.append run undoable timeline commands as one step.
void ProjectController::addProjectCommands()
{
    const auto schema = [](const char* text) { return core::Json::parse(text); };
    const auto fail = [this](const QString& fallback) { throw std::runtime_error((error_.isEmpty() ? fallback : error_).toStdString()); };
    // Not undoable and not saved: what the editor shows in its inspector.
    bus_.add({"editor.select", "Select a clip in the editor, as a click on the timeline does, so the inspector shows its "
                               "settings; an empty or missing clip clears the selection",
              core::Json::parse(R"({"type":"object","properties":{"clip":{"type":"string"}},"additionalProperties":false})"), false},
             [this](const core::Json& a) {
                 const std::string id = a.value("clip", std::string());
                 bool found = id.empty();
                 for (const auto& t : project_.tracks)
                     for (const auto& c : t.clips) found = found || c.id == id;
                 if (!found) throw std::runtime_error("no clip " + id);
                 emit selectRequested(QString::fromStdString(id));
                 return core::CommandResult{};
             });
    bus_.add({"media.probe", "Read a media file's duration and streams",
              schema(R"({"type":"object","properties":{"path":{"type":"string","minLength":1}},"required":["path"],"additionalProperties":false})"),
              false},
             [this](const core::Json& a) {
                 const QString path = QFileInfo(QString::fromStdString(a["path"].get<std::string>())).absoluteFilePath();
                 const Probe p = prober_(path); // throws: reported as failed
                 core::CommandResult r;
                 r.value = {{"path", path.toStdString()}, {"duration", p.seconds}, {"video", p.video}, {"audio", p.audio}};
                 return r;
             });
    bus_.add({"project.add-files", "Add files, each on a new track from 0 s",
              schema(R"({"type":"object","properties":{"paths":{"type":"array","items":{"type":"string"}}},"required":["paths"],
                        "additionalProperties":false})"),
              false},
             [this, fail](const core::Json& a) {
                 QStringList paths;
                 for (const auto& p : a["paths"]) paths << QString::fromStdString(p.get<std::string>());
                 if (paths.isEmpty()) throw std::runtime_error("no paths");
                 if (!addFiles(paths)) fail(QStringLiteral("could not add the files"));
                 core::CommandResult r;
                 r.value = project_.toJson();
                 return r;
             });
    bus_.add({"project.append", "Put a file at the end of the first video track",
              schema(R"({"type":"object","properties":{"path":{"type":"string","minLength":1}},"required":["path"],"additionalProperties":false})"),
              false},
             [this, fail](const core::Json& a) {
                 const QString clip = appendFile(QString::fromStdString(a["path"].get<std::string>()));
                 if (clip.isEmpty()) fail(QStringLiteral("could not add the file"));
                 core::CommandResult r;
                 r.value = {{"clip", clip.toStdString()}};
                 return r;
             });
    bus_.add({"project.save", "Save the project (to path, or where it was last saved)",
              schema(R"({"type":"object","properties":{"path":{"type":"string","minLength":1}},"additionalProperties":false})"), false},
             [this, fail](const core::Json& a) {
                 const QString path = a.contains("path") ? QFileInfo(QString::fromStdString(a["path"].get<std::string>())).absoluteFilePath() : filePath_;
                 if (path.isEmpty()) throw std::runtime_error("the project has no file yet: give a path");
                 if (!save(path)) fail(QStringLiteral("could not save"));
                 core::CommandResult r;
                 r.value = {{"path", path.toStdString()}};
                 return r;
             });
    bus_.add({"project.open", "Open a project file, replacing the open project and its history",
              schema(R"({"type":"object","properties":{"path":{"type":"string","minLength":1}},"required":["path"],"additionalProperties":false})"),
              false},
             [this, fail](const core::Json& a) {
                 const QString path = QFileInfo(QString::fromStdString(a["path"].get<std::string>())).absoluteFilePath();
                 if (!load(path)) fail(QStringLiteral("could not open"));
                 core::CommandResult r;
                 r.value = {{"path", path.toStdString()}};
                 return r;
             });
    bus_.add({"project.new", "Start an empty project, discarding the open one and its history",
              schema(R"({"type":"object","additionalProperties":false})"), false},
             [this](const core::Json&) {
                 newProject();
                 return core::CommandResult{};
             });
    bus_.add({"clip.key-callouts", "Show the keyboard shortcuts and game controller buttons pressed during the recording under a "
                                   "clip (its .input.jsonl) as "
                                   "key-cap callouts on an overlay track, each up to `duration` seconds or until the next one, "
                                   "as one undo step",
              schema(R"({"type":"object","properties":{"clip":{"type":"string"},
                         "duration":{"type":"number","minimum":0.3,"maximum":10,"default":1.5}},
                         "required":["clip"],"additionalProperties":false})"),
              false},
             [this](const core::Json& a) {
                 const std::string id = a["clip"].get<std::string>();
                 const core::Clip* clip = nullptr;
                 for (const auto& t : project_.tracks)
                     for (const auto& c : t.clips)
                         if (c.id == id) clip = &c;
                 if (clip == nullptr) throw std::runtime_error("no clip " + id);
                 const core::Media* m = project_.findMedia(clip->media);
                 if (m == nullptr) throw std::runtime_error(id + " is not a recording");
                 const QString logPath = inputLogFor(QString::fromStdString(m->path));
                 QFile f(logPath);
                 if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error("no input saved with " + QFileInfo(logPath).fileName().toStdString());
                 const core::Clip c = *clip;
                 std::vector<core::KeyPress> keys;
                 for (core::KeyPress& k : core::parseKeyPresses(f.readAll().toStdString())) // throws for a bad log
                     if (k.t >= c.in && k.t < c.sourceEnd()) keys.push_back(std::move(k));
                 const auto onTimeline = [&c](core::Micros t) { return c.start + static_cast<core::Micros>(std::llround(static_cast<double>(t - c.in) / c.speed)); };
                 if (keys.empty()) throw std::runtime_error("no keyboard shortcuts or controller buttons were pressed in this part of the recording");
                 const auto longest = static_cast<core::Micros>(std::llround(a.value("duration", 1.5) * 1e6));
                 core::Json ids = core::Json::array();
                 bus_.beginGroup("Key callouts");
                 for (std::size_t i = 0; i < keys.size(); ++i) {
                     const core::Micros start = onTimeline(keys[i].t);
                     core::Micros end = std::min(start + longest, c.end());
                     if (i + 1 < keys.size()) end = std::min(end, onTimeline(keys[i + 1].t)); // the next one takes over
                     if (end - start < 100'000) continue; // pressed too fast after another to read
                     const QVariant r = run(QStringLiteral("overlay.add"),
                                            {{QStringLiteral("plugin"), QStringLiteral("keys")},
                                             {QStringLiteral("start"), seconds(start)},
                                             {QStringLiteral("duration"), seconds(end - start)},
                                             {QStringLiteral("params"), QVariantMap{{QStringLiteral("keys"), QString::fromStdString(keys[i].label)}}}});
                     if (r.isValid()) ids.push_back(r.toMap().value(QStringLiteral("id")).toString().toStdString());
                 }
                 bus_.endGroup();
                 setError({});
                 core::CommandResult r;
                 r.value = {{"keys", keys.size()}, {"added", ids.size()}, {"callouts", ids}};
                 return r;
             });
    bus_.add({"zoom.auto", "Add zooms where the recording under a clip was clicked (its .input.jsonl), as one undo step",
              schema(R"({"type":"object","properties":{"clip":{"type":"string"},"scale":{"type":"number","minimum":1.1,"maximum":8}},
                         "required":["clip"],"additionalProperties":false})"),
              false},
             [this](const core::Json& a) {
                 const std::string id = a["clip"].get<std::string>();
                 const core::Clip* clip = nullptr;
                 for (const auto& t : project_.tracks)
                     for (const auto& c : t.clips)
                         if (c.id == id) clip = &c;
                 if (clip == nullptr) throw std::runtime_error("no clip " + id);
                 const core::Media* m = project_.findMedia(clip->media);
                 if (m == nullptr) throw std::runtime_error(id + " is not a recording");
                 const QString logPath = inputLogFor(QString::fromStdString(m->path));
                 QFile f(logPath);
                 if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error("no clicks saved with " + QFileInfo(logPath).fileName().toStdString());
                 core::AutoZoomOptions o;
                 if (a.contains("scale")) o.scale = a["scale"].get<double>();
                 const core::Clip c = *clip;
                 std::vector<core::Click> clicks;
                 for (const core::Click& k : core::parseClicks(f.readAll().toStdString())) // throws for a bad log
                     if (k.t >= c.in && k.t < c.sourceEnd()) clicks.push_back(k);
                 // Recording time to timeline time.
                 const auto onTimeline = [&c](core::Micros t) { return c.start + static_cast<core::Micros>(std::llround(static_cast<double>(t - c.in) / c.speed)); };
                 int added = 0, skipped = 0;
                 core::Json ids = core::Json::array();
                 bus_.beginGroup("Auto zoom");
                 for (const core::PlannedZoom& z : core::planZooms(clicks, o)) {
                     const core::Micros start = std::max(onTimeline(z.start), c.start);
                     const core::Micros end = std::min(onTimeline(z.end), c.end());
                     if (end - start < 500'000) {
                         ++skipped;
                         continue;
                     }
                     // Refused where a zoom is already there: that one stays.
                     const QVariant r = run(QStringLiteral("zoom.add"), {{QStringLiteral("start"), seconds(start)},
                                                                         {QStringLiteral("duration"), seconds(end - start)},
                                                                         {QStringLiteral("scale"), o.scale},
                                                                         {QStringLiteral("x"), std::round(z.x)},
                                                                         {QStringLiteral("y"), std::round(z.y)},
                                                                         {QStringLiteral("ease"), o.ease}});
                     if (r.isValid()) {
                         ++added;
                         ids.push_back(r.toMap().value(QStringLiteral("id")).toString().toStdString());
                     } else {
                         ++skipped;
                     }
                 }
                 bus_.endGroup();
                 setError({});
                 core::CommandResult r;
                 r.value = {{"clicks", clicks.size()}, {"added", added}, {"skipped", skipped}, {"zooms", ids}};
                 return r;
             });
    bus_.add({"captions.cut-fillers",
              "Find filler words (um, uh, erm ...) in the captions' word timings and cut each out of the whole timeline, "
              "with the short pause after it, as one undo step. `words` replaces the list of fillers. With dryRun, only "
              "lists them. Needs captions with word timings (captions.transcribe)",
              schema(R"({"type":"object","properties":{"words":{"type":"array","items":{"type":"string","minLength":1},"minItems":1},
                         "dryRun":{"type":"boolean"}},"additionalProperties":false})"),
              false},
             [this](const core::Json& a) {
                 std::vector<std::string> fillers = core::defaultFillers();
                 if (a.contains("words")) fillers = a["words"].get<std::vector<std::string>>();
                 const auto found = core::fillerCuts(project_, fillers);
                 core::Json list = core::Json::array();
                 core::Micros total = 0;
                 int count = 0;
                 for (const core::FillerCut& f : found) {
                     list.push_back({{"from", seconds(f.from)}, {"to", seconds(f.to)}, {"words", f.words}});
                     total += f.to - f.from;
                     count += static_cast<int>(f.words.size());
                 }
                 core::CommandResult r;
                 r.value = {{"cuts", list}, {"count", count}, {"seconds", seconds(total)}};
                 if (a.value("dryRun", false) || found.empty()) return r;
                 // Last first, so the earlier ones stay where they were found.
                 bus_.beginGroup("Cut filler words");
                 int cut = 0;
                 for (auto it = found.rbegin(); it != found.rend(); ++it) {
                     const QVariant done = run(QStringLiteral("timeline.cut"), {{QStringLiteral("from"), seconds(it->from)},
                                                                               {QStringLiteral("to"), seconds(it->to)}});
                     if (done.isValid()) ++cut;
                 }
                 bus_.endGroup();
                 setError({});
                 r.value["cut"] = cut;
                 return r;
             });
    bus_.add({"project.missing-media", "List media whose file is not where the project says",
              schema(R"({"type":"object","additionalProperties":false})"), false},
             [this](const core::Json&) {
                 core::CommandResult r;
                 r.value = core::Json::array();
                 for (const QVariant& v : missingMedia()) r.value.push_back(toJson(v.toMap()));
                 return r;
             });
    bus_.add({"clip.cut-pauses",
              "Find the pauses in a clip's sound (quiet for minPause seconds or more) and cut each out of the whole "
              "timeline, keeping `margin` seconds at each side, as one undo step. With dryRun, only lists them. The "
              "quiet level is picked from the sound unless threshold (dBFS) is given",
              schema(R"({"type":"object","properties":{"clip":{"type":"string"},"minPause":{"type":"number","minimum":0.2,"maximum":10},
                         "margin":{"type":"number","minimum":0,"maximum":1},"threshold":{"type":"number","minimum":-90,"maximum":-1},
                         "dryRun":{"type":"boolean"}},"required":["clip"],"additionalProperties":false})"),
              false},
             [this](const core::Json& a) {
                 const std::string id = a["clip"].get<std::string>();
                 const core::Clip* clip = nullptr;
                 for (const auto& t : project_.tracks)
                     for (const auto& c : t.clips)
                         if (c.id == id) clip = &c;
                 if (clip == nullptr) throw std::runtime_error("no clip " + id);
                 const core::Media* m = project_.findMedia(clip->media);
                 if (m == nullptr || !m->audio) throw std::runtime_error(id + " has no sound");
                 const auto peaks = waveforms_.all(QString::fromStdString(m->path), seconds(m->duration));
                 if (peaks == nullptr) throw std::runtime_error("still reading the clip's sound: try again in a moment");
                 if (peaks->empty()) throw std::runtime_error(id + " has no sound that can be read");
                 core::PauseOptions o;
                 if (a.contains("minPause")) o.minPause = a["minPause"].get<double>();
                 if (a.contains("margin")) o.margin = a["margin"].get<double>();
                 if (a.contains("threshold")) o.thresholdDb = a["threshold"].get<double>();
                 const core::Clip c = *clip;
                 // Found in the file, timed on the timeline: a clip at 200% shows a 1 s pause in 0.5 s, so the
                 // lengths asked for are scaled to the file first.
                 o.minPause *= c.speed;
                 o.margin *= c.speed;
                 const auto onTimeline = [&c](core::Micros source) {
                     return c.start + static_cast<core::Micros>(std::llround(static_cast<double>(source - c.in) / c.speed));
                 };
                 const auto found = core::findPauses(*peaks, Waveforms::kPeaksPerSecond, c.in, c.sourceEnd(), o);
                 core::Json list = core::Json::array();
                 core::Micros total = 0;
                 for (const core::Pause& p : found) {
                     list.push_back({{"from", seconds(onTimeline(p.from))}, {"to", seconds(onTimeline(p.to))}});
                     total += onTimeline(p.to) - onTimeline(p.from);
                 }
                 core::CommandResult r;
                 r.value = {{"pauses", list}, {"count", found.size()}, {"seconds", seconds(total)}};
                 if (a.value("dryRun", false) || found.empty()) return r;
                 // Last first, so the earlier ones stay where they were found.
                 bus_.beginGroup("Cut pauses");
                 int cut = 0;
                 for (auto it = found.rbegin(); it != found.rend(); ++it) {
                     const QVariant done = run(QStringLiteral("timeline.cut"), {{QStringLiteral("from"), seconds(onTimeline(it->from))},
                                                                               {QStringLiteral("to"), seconds(onTimeline(it->to))}});
                     if (done.isValid()) ++cut;
                 }
                 bus_.endGroup();
                 setError({});
                 r.value["cut"] = cut;
                 return r;
             });
    bus_.add({"clip.normalize",
              "Set a clip's volume so its loudest moment reaches `peak` dBFS (default -1): quiet recordings come up, "
              "loud ones come down. One undo step",
              schema(R"({"type":"object","properties":{"clip":{"type":"string"},"peak":{"type":"number","minimum":-24,"maximum":0,"default":-1}},
                         "required":["clip"],"additionalProperties":false})"),
              false},
             [this](const core::Json& a) {
                 const std::string id = a["clip"].get<std::string>();
                 const core::Clip* clip = nullptr;
                 for (const auto& t : project_.tracks)
                     for (const auto& c : t.clips)
                         if (c.id == id) clip = &c;
                 if (clip == nullptr) throw std::runtime_error("no clip " + id);
                 const core::Media* m = project_.findMedia(clip->media);
                 if (m == nullptr || !m->audio) throw std::runtime_error(id + " has no sound");
                 const auto peaks = waveforms_.all(QString::fromStdString(m->path), seconds(m->duration));
                 if (peaks == nullptr) throw std::runtime_error("still reading the clip's sound: try again in a moment");
                 const float loudest = core::loudestPeak(*peaks, Waveforms::kPeaksPerSecond, clip->in, clip->sourceEnd());
                 const double volume = core::normalizeGain(loudest, a.value("peak", -1.0));
                 if (volume <= 0) throw std::runtime_error(id + " is silent: there is nothing to bring up");
                 core::CommandResult r;
                 r.value = {{"volume", volume}, {"loudestDb", core::peakDb(loudest)}};
                 bus_.beginGroup("Normalize volume");
                 const QVariant done = run(QStringLiteral("clip.set-audio"), {{QStringLiteral("clip"), QString::fromStdString(id)},
                                                                              {QStringLiteral("volume"), volume}});
                 bus_.endGroup();
                 if (!done.isValid()) throw std::runtime_error("could not set the volume");
                 setError({});
                 return r;
             });
    bus_.add({"captions.open", "Add the captions of a SubRip (.srt) file, shifted by `offset` seconds; with `replace`, the old captions go first",
              schema(R"({"type":"object","properties":{"path":{"type":"string","minLength":1},"offset":{"type":"number","default":0},
                         "replace":{"type":"boolean","default":false}},
                         "required":["path"],"additionalProperties":false})"),
              false},
             [this](const core::Json& a) {
                 QFile f(QString::fromStdString(a["path"].get<std::string>()));
                 if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error("could not read " + a["path"].get<std::string>());
                 core::CommandResult r;
                 // One undoable step, refused with the reason when the file has no captions.
                 r.value = bus_.execute("captions.import", {{"srt", f.readAll().toStdString()}, {"offset", a["offset"]}, {"replace", a["replace"]}});
                 return r;
             });
    bus_.add({"faces.find",
              "Find the faces in video clips on this computer (YuNet), in the background, for the face effects (Face blur, Eye replacement, "
              "Big eyes, Lip colour): the clip given, or every video clip with from and to (seconds of the timeline) only that part. "
              "Each clip keeps what was found (clip.set-faces), as one undo step when all are done. faces.cancel stops it",
              schema(R"({"type":"object","properties":{"clip":{"type":"string"},"from":{"type":"number","minimum":0},"to":{"type":"number","minimum":0}},
                         "additionalProperties":false})"),
              false},
             [this](const core::Json& a) {
                 if (!vision::facesAvailable()) throw std::runtime_error(vision::facesUnavailableReason());
                 if (findingFaces()) throw std::runtime_error("faces are already being found");
                 const std::string only = a.value("clip", std::string());
                 const core::Micros from = a.contains("from") ? static_cast<core::Micros>(std::llround(a["from"].get<double>() * 1e6)) : 0;
                 const core::Micros to = a.contains("to") ? static_cast<core::Micros>(std::llround(a["to"].get<double>() * 1e6))
                                                          : std::numeric_limits<core::Micros>::max();
                 std::vector<FaceJob> jobs;
                 for (const auto& t : project_.tracks) {
                     if (t.kind != "video") continue;
                     for (const auto& c : t.clips) {
                         if (!only.empty() && c.id != only) continue;
                         const core::Media* m = project_.findMedia(c.media);
                         if (m == nullptr || !c.plugin.empty() || !m->video) continue;
                         const core::Micros s = std::max(c.start, from), e = std::min(c.end(), to);
                         if (e <= s) continue;
                         const double in = static_cast<double>(c.in) / 1e6;
                         jobs.push_back({c.id, m->path, in + static_cast<double>(s - c.start) / 1e6 * c.speed,
                                         in + static_cast<double>(e - c.start) / 1e6 * c.speed});
                     }
                 }
                 if (jobs.empty()) throw std::runtime_error(only.empty() ? "no video there to find faces in" : only + " is not a video clip");
                 const std::size_t n = jobs.size();
                 startFaces(std::move(jobs));
                 return core::CommandResult{core::Json{{"clips", n}}, {}, {}, {}};
             });
    bus_.add({"depth.download",
              "Download the depth model (Depth Anything V2 Small, Apache-2.0, 27 MB, checked by SHA-256) into the user's models folder, "
              "in the background, for depth.make",
              schema(R"({"type":"object"})"), false},
             [this](const core::Json&) {
                 if (depthBusy()) throw std::runtime_error("the depth model is busy");
                 if (depthModelInstalled()) return core::CommandResult{core::Json{{"installed", true}, {"path", depthModelPath().toStdString()}}, {}, {}, {}};
                 startDepthDownload();
                 return core::CommandResult{core::Json{{"started", true}}, {}, {}, {}};
             });
    bus_.add({"depth.make",
              "Make a depth map (light near, dark far) of the picture at a moment of the timeline, on this computer (Depth Anything V2 "
              "Small), in the background: a PNG in the user's data folder, for the Depth of field (depth map) filter's image. "
              "Needs depth.download once. With `to`, a depth video instead (an animated GIF from `at` to `to`, `fps` frames a second, "
              "at most 600 frames) for moving shots: it plays from the start of the filter clip that uses it",
              schema(R"({"type":"object","properties":{"at":{"type":"number","minimum":0},"to":{"type":"number","minimum":0},"fps":{"type":"integer","enum":[5,10,20,25]},"clip":{"type":"string"}},"required":["at"],"additionalProperties":false})"),
              false},
             [this](const core::Json& a) {
                 if (depthBusy()) throw std::runtime_error("a depth map is already being made");
                 const QString model = depthModelPath();
                 if (model.isEmpty()) throw std::runtime_error("the depth model is not installed yet (depth.download)");
                 const auto at = static_cast<core::Micros>(std::llround(a["at"].get<double>() * 1e6));
                 const std::string only = a.value("clip", std::string());
                 // The video on top at a moment (the last video track with a clip there): its file and the
                 // second of it shown.
                 const auto videoAt = [&](core::Micros when, std::string& path, std::string& clip, double& seconds) {
                     path.clear();
                     for (const auto& t : project_.tracks) {
                         if (t.kind != "video") continue;
                         for (const auto& c : t.clips) {
                             if ((!only.empty() && c.id != only) || when < c.start || when >= c.end()) continue;
                             const core::Media* m = project_.findMedia(c.media);
                             if (m == nullptr || !c.plugin.empty() || !m->video) continue;
                             path = m->path;
                             clip = c.id;
                             seconds = static_cast<double>(c.in) / 1e6 + static_cast<double>(when - c.start) / 1e6 * c.speed;
                         }
                     }
                     return !path.empty();
                 };
                 std::string path, clip;
                 double seconds = 0;
                 if (!videoAt(at, path, clip, seconds)) throw std::runtime_error("no video at that moment");
                 const QString dir = QFileInfo(SpeechModels::downloadFolder()).dir().filePath(QStringLiteral("depth"));
                 QDir().mkpath(dir);
                 if (a.contains("to")) {
                     // A depth video: one map every 1/fps seconds of the timeline, as an animated GIF.
                     const int fps = a.value("fps", 10);
                     const auto to = static_cast<core::Micros>(std::llround(a["to"].get<double>() * 1e6));
                     if (to <= at) throw std::runtime_error("`to` must be after `at`");
                     std::vector<std::pair<std::string, double>> samples; // file, second; an empty file: no video then
                     for (core::Micros t = at; t < to && samples.size() < 600; t = at + static_cast<core::Micros>(samples.size()) * 1'000'000 / fps) {
                         std::string p, ignored;
                         double s = 0;
                         videoAt(t, p, ignored, s);
                         samples.emplace_back(p, s);
                     }
                     const QString out = QDir(dir).filePath(QStringLiteral("%1-%2-%3.gif").arg(QString::fromStdString(clip)).arg(at / 1000).arg(to / 1000));
                     if (depthThread_.joinable()) depthThread_.join();
                     depthRunning_ = true;
                     depthStop_ = false;
                     depthProgress_ = 0;
                     depthMessage_ = tr("Making a depth video…");
                     emit depthChanged();
                     depthThread_ = std::thread([this, model, samples, fps, out] {
                         QString error;
                         try {
                             vision::DepthEstimator estimator(model.toStdString(), 8, true);
                             vision::FrameReader reader;
                             std::unique_ptr<media::AnimationWriter> gif;
                             QSize size;
                             QImage last;
                             for (std::size_t i = 0; i < samples.size() && !depthStop_; ++i) {
                                 QImage frame = last;
                                 if (!samples[i].first.empty()) {
                                     std::vector<std::uint8_t> bgr;
                                     int w = 0, h = 0;
                                     reader.read(samples[i].first, samples[i].second, bgr, w, h);
                                     const vision::DepthMap d = estimator.estimate(bgr.data(), w, h);
                                     frame = QImage(d.gray.data(), d.width, d.height, d.width, QImage::Format_Grayscale8).convertToFormat(QImage::Format_RGB32);
                                 }
                                 if (frame.isNull()) continue; // no video yet, and nothing before it
                                 if (!gif) {
                                     // Depth is smooth: 640 across keeps the file small and loses little.
                                     size = frame.width() > 640 ? QSize(640, std::max(1, frame.height() * 640 / frame.width())) : frame.size();
                                     gif = media::GifWriter::open(out.toStdString(), size.width(), size.height(), fps);
                                 }
                                 if (frame.size() != size) frame = frame.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                                 gif->write(frame.constBits(), static_cast<int>(frame.bytesPerLine()));
                                 last = frame;
                                 const int pct = static_cast<int>((i + 1) * 100 / samples.size());
                                 QMetaObject::invokeMethod(this, [this, pct] {
                                     depthProgress_ = pct;
                                     emit depthChanged();
                                 }, Qt::QueuedConnection);
                             }
                             if (!gif) error = tr("no video in that span");
                             else gif->finish();
                             if (depthStop_ && error.isEmpty()) error = tr("Stopped.");
                         } catch (const std::exception& e) {
                             error = QString::fromUtf8(e.what());
                         }
                         QMetaObject::invokeMethod(this, [this, error, out] {
                             if (depthThread_.joinable()) depthThread_.join();
                             depthRunning_ = false;
                             depthMessage_ = error.isEmpty() ? tr("Depth video made.") : error;
                             if (error.isEmpty()) depthPath_ = out;
                             emit depthChanged();
                         }, Qt::QueuedConnection);
                     });
                     return core::CommandResult{core::Json{{"started", true}, {"path", out.toStdString()}, {"frames", samples.size()}}, {}, {}, {}};
                 }
                 const QString out = QDir(dir).filePath(QStringLiteral("%1-%2.png").arg(QString::fromStdString(clip)).arg(std::llround(seconds * 1000)));
                 if (depthThread_.joinable()) depthThread_.join();
                 depthRunning_ = true;
                 depthMessage_ = tr("Making a depth map…");
                 emit depthChanged();
                 depthThread_ = std::thread([this, model, path, seconds, out] {
                     QString error;
                     try {
                         std::vector<std::uint8_t> bgr;
                         int w = 0, h = 0;
                         vision::decodeFrameBgr(path, seconds, bgr, w, h);
                         const vision::DepthMap d = vision::estimateDepth(model.toStdString(), bgr.data(), w, h);
                         QImage img(d.gray.data(), d.width, d.height, d.width, QImage::Format_Grayscale8);
                         if (!img.save(out)) error = tr("cannot save %1").arg(out);
                     } catch (const std::exception& e) {
                         error = QString::fromUtf8(e.what());
                     }
                     QMetaObject::invokeMethod(this, [this, error, out] {
                         if (depthThread_.joinable()) depthThread_.join();
                         depthRunning_ = false;
                         depthMessage_ = error.isEmpty() ? tr("Depth map made.") : error;
                         if (error.isEmpty()) depthPath_ = out;
                         emit depthChanged();
                     }, Qt::QueuedConnection);
                 });
                 return core::CommandResult{core::Json{{"started", true}, {"path", out.toStdString()}}, {}, {}, {}};
             });
    bus_.add({"depth.status", "The depth model and depth maps: installed, busy, progress (a download, 0 to 100), message, the last map's path",
              schema(R"({"type":"object"})"), false},
             [this](const core::Json&) {
                 return core::CommandResult{core::Json{{"installed", depthModelInstalled()}, {"busy", depthBusy()}, {"progress", depthProgress_},
                                                       {"message", depthMessage_.toStdString()}, {"path", depthPath_.toStdString()}},
                                            {}, {}, {}};
             });
    bus_.add({"faces.status", "Whether faces are being found, how far along (0 to 100), and the last message", schema(R"({"type":"object"})"), false},
             [this](const core::Json&) {
                 return core::CommandResult{core::Json{{"running", findingFaces()}, {"progress", facesProgress()}, {"message", facesMessage_.toStdString()}}, {}, {}, {}};
             });
    bus_.add({"faces.cancel", "Stop finding faces; what was found so far is kept", schema(R"({"type":"object"})"), false},
             [this](const core::Json&) {
                 facesCancel_ = true;
                 return core::CommandResult{core::Json{{"running", findingFaces()}}, {}, {}, {}};
             });
    bus_.add({"captions.transcribe",
              "Turn speech into captions on this computer (whisper.cpp), in the background (see captions.transcribe-status): "
              "the clip given, the clips given, or else every clip with sound on a track that is heard; with from and to "
              "(seconds), only that part of the timeline. Clips set to be left out (clip.set-audio transcribe: false) are "
              "skipped. The captions are added as one undo step when all are done",
              schema(R"({"type":"object","properties":{"clip":{"type":"string"},"clips":{"type":"array","items":{"type":"string"}},
                         "from":{"type":"number","minimum":0},"to":{"type":"number","minimum":0},"model":{"type":"string"},
                         "language":{"type":"string","default":"auto"}},
                         "additionalProperties":false})"),
              false},
             [this](const core::Json& a) {
                 if (!transcribe::available()) throw std::runtime_error("this build has no speech recognition (built without whisper.cpp)");
                 if (transcribing()) throw std::runtime_error("a transcription is already running");
                 std::vector<std::string> wanted;
                 if (a.contains("clip")) wanted.push_back(a["clip"].get<std::string>());
                 for (const auto& id : a.value("clips", core::Json::array())) wanted.push_back(id.get<std::string>());
                 const bool named = !wanted.empty();
                 const core::Micros from = a.contains("from") ? static_cast<core::Micros>(std::llround(a["from"].get<double>() * 1e6)) : 0;
                 const core::Micros to = a.contains("to") ? static_cast<core::Micros>(std::llround(a["to"].get<double>() * 1e6))
                                                          : std::numeric_limits<core::Micros>::max();
                 std::vector<TranscribeJob> jobs;
                 for (const auto& t : project_.tracks) {
                     for (const auto& c : t.clips) {
                         const bool asked = std::find(wanted.begin(), wanted.end(), c.id) != wanted.end();
                         if (named && !asked) continue;
                         const core::Media* m = project_.findMedia(c.media);
                         if (m == nullptr || !c.plugin.empty()) {
                             if (asked) throw std::runtime_error(c.id + " has no sound (it is a " + c.plugin + ")");
                             continue;
                         }
                         if (!named && (t.muted || !m->audio)) continue;
                         if (c.params.is_object() && c.params.value("noTranscribe", false)) {
                             if (asked && wanted.size() == 1) throw std::runtime_error(c.id + " is set to be left out of transcriptions");
                             continue;
                         }
                         if (c.speed != 1.0) {
                             if (asked && wanted.size() == 1) throw std::runtime_error(c.id + " plays at another speed: set it back to 100% to transcribe it");
                             continue;
                         }
                         const core::Micros s = std::max(c.start, from), e = std::min(c.end(), to);
                         if (e - s < 300'000) continue; // under 0.3 s of it in range
                         jobs.push_back({QString::fromStdString(m->path), c.in + (s - c.start), e - s, s, c.id});
                     }
                 }
                 for (const auto& id : wanted) {
                     bool found = false;
                     for (const auto& t : project_.tracks)
                         for (const auto& c : t.clips) found = found || c.id == id;
                     if (!found) throw std::runtime_error("no clip " + id);
                 }
                 if (jobs.empty()) throw std::runtime_error(named || a.contains("from") || a.contains("to") ? "nothing with sound to transcribe there"
                                                                                                            : "no clips with sound to transcribe");
                 const QString model = Transcription::findModel(QString::fromStdString(a.value("model", std::string())));
                 if (model.isEmpty() && a.contains("model")) throw std::runtime_error("no model file " + a["model"].get<std::string>());
                 if (model.isEmpty()) {
                     throw std::runtime_error(("no speech model found: put a whisper.cpp model (such as ggml-base.en.bin) in " +
                                               Transcription::modelFolders().join(QStringLiteral(" or ")))
                                                  .toStdString());
                 }
                 transcribeOptions_ = {};
                 transcribeOptions_.model = model.toStdString();
                 transcribeOptions_.language = a["language"].get<std::string>();
                 transcribeJobs_ = std::move(jobs);
                 transcribeNext_ = 0;
                 transcribeCancelled_ = false;
                 transcribed_ = core::Json::array();
                 core::Json ids = core::Json::array();
                 for (const auto& j : transcribeJobs_) ids.push_back(j.clip);
                 lastTranscription_ = {{"running", true}, {"clips", ids}, {"model", transcribeOptions_.model}};
                 if (ids.size() == 1) lastTranscription_["clip"] = ids[0];
                 startNextTranscription();
                 core::CommandResult r;
                 r.value = {{"started", true}, {"model", transcribeOptions_.model}, {"clips", ids}};
                 return r;
             });
    bus_.add({"captions.transcribe-status", "How the last captions.transcribe went: {running, progress, added, skipped, error}",
              schema(R"({"type":"object","additionalProperties":false})"), false},
             [this](const core::Json&) {
                 core::CommandResult r;
                 r.value = lastTranscription_;
                 r.value["progress"] = transcribeProgress();
                 return r;
             });
    bus_.add({"captions.transcribe-cancel", "Stop the running transcription (the captions found so far are added)",
              schema(R"({"type":"object","additionalProperties":false})"), false},
             [this](const core::Json&) {
                 transcribeCancelled_ = true;
                 transcription_.cancel();
                 core::CommandResult r;
                 r.value = {{"running", transcription_.running()}};
                 return r;
             });
    bus_.add({"speech.models", "The speech models offered for transcription, and which are installed",
              schema(R"({"type":"object","properties":{"folder":{"type":"string"}},"additionalProperties":false})"), false},
             [this](const core::Json& a) {
                 core::CommandResult r;
                 r.value = {{"models", toJson(QVariantMap{{QStringLiteral("m"), speechModels_.list(QString::fromStdString(a.value("folder", std::string())))}})["m"]},
                            {"folder", SpeechModels::downloadFolder().toStdString()},
                            {"using", Transcription::findModel({}).toStdString()}};
                 return r;
             });
    bus_.add({"speech.download", "Download a speech model (see speech.models) in the background; see speech.download-status",
              schema(R"({"type":"object","properties":{"name":{"type":"string"},"folder":{"type":"string"}},
                         "required":["name"],"additionalProperties":false})"),
              false},
             [this](const core::Json& a) {
                 QString why;
                 if (!speechModels_.download(QString::fromStdString(a["name"].get<std::string>()),
                                             QString::fromStdString(a.value("folder", std::string())), &why)) {
                     throw std::runtime_error(why.toStdString());
                 }
                 core::CommandResult r;
                 r.value = {{"started", true}, {"path", speechModels_.lastPath().toStdString()}};
                 return r;
             });
    bus_.add({"speech.download-status", "How the last speech.download is going: {running, name, progress, path, error}",
              schema(R"({"type":"object","additionalProperties":false})"), false},
             [this](const core::Json&) {
                 core::CommandResult r;
                 r.value = {{"running", speechModels_.running()},
                            {"name", speechModels_.current().toStdString()},
                            {"progress", speechModels_.progress()},
                            {"path", speechModels_.lastPath().toStdString()},
                            {"error", speechModels_.lastError().toStdString()}};
                 return r;
             });
    bus_.add({"speech.download-cancel", "Stop the speech model download", schema(R"({"type":"object","additionalProperties":false})"), false},
             [this](const core::Json&) {
                 speechModels_.cancel();
                 core::CommandResult r;
                 r.value = {{"running", speechModels_.running()}};
                 return r;
             });
    bus_.add({"captions.save", "Write the captions to a SubRip (.srt) file",
              schema(R"({"type":"object","properties":{"path":{"type":"string","minLength":1}},"required":["path"],"additionalProperties":false})"),
              false},
             [this](const core::Json& a) {
                 const core::Json srt = bus_.execute("captions.srt", core::Json::object());
                 if (srt["count"].get<int>() == 0) throw std::runtime_error("there are no captions to save");
                 QFile f(QString::fromStdString(a["path"].get<std::string>()));
                 if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) throw std::runtime_error("could not write " + a["path"].get<std::string>());
                 f.write(QByteArray::fromStdString(srt["srt"].get<std::string>()));
                 core::CommandResult r;
                 r.value = {{"path", a["path"]}, {"count", srt["count"]}};
                 return r;
             });
    bus_.add({"project.relink", "Point missing media at a file (probed first); other missing files found by name in its folder follow",
              schema(R"({"type":"object","properties":{"media":{"type":"string"},"path":{"type":"string","minLength":1}},
                         "required":["media","path"],"additionalProperties":false})"),
              false},
             [this, fail](const core::Json& a) {
                 if (!relink(QString::fromStdString(a["media"].get<std::string>()), QString::fromStdString(a["path"].get<std::string>()))) {
                     fail(QStringLiteral("could not relink"));
                 }
                 core::CommandResult r;
                 r.value = {{"missing", static_cast<int>(missingMedia().size())}};
                 return r;
             });
}

ProjectController::~ProjectController()
{
    facesCancel_ = true;
    if (facesThread_.joinable()) facesThread_.join();
    if (depthReply_ != nullptr) depthReply_->abort();
    depthStop_ = true;
    if (depthThread_.joinable()) depthThread_.join();
    journal_.close(true); // a clean exit leaves nothing to recover
    if (lock_) lock_->unlock();
}

void ProjectController::restartJournal()
{
    try {
        journal_.start(journalPath_.toStdWString(), project_.toJson(),
                       {{"file", filePath_.toStdString()},
                        {"pid", QCoreApplication::applicationPid()},
                        {"started", QDateTime::currentDateTime().toString(Qt::ISODate).toStdString()}});
    } catch (const std::exception& e) {
        qWarning("autosave: %s", e.what());
    }
}

void ProjectController::scanRecoverable()
{
    QVariantList found;
    const QDir dir(autosaveDir_);
    for (const QFileInfo& fi : dir.entryInfoList({QStringLiteral("*.journal")}, QDir::Files, QDir::Time)) {
        const QString path = fi.absoluteFilePath();
        if (path == QFileInfo(journalPath_).absoluteFilePath()) continue;
        QLockFile owner(path + QStringLiteral(".lock"));
        owner.setStaleLockTime(0);
        if (!owner.tryLock(0)) continue; // its run is still going
        owner.unlock();
        try {
            const auto summary = core::Journal::peek(path.toStdWString());
            if (summary.entries == 0) { // nothing changed after the last save: nothing to recover
                QFile::remove(path);
                continue;
            }
            found.append(QVariantMap{{QStringLiteral("path"), path},
                                     {QStringLiteral("file"), QString::fromStdString(summary.meta.value("file", std::string()))},
                                     {QStringLiteral("entries"), static_cast<qulonglong>(summary.entries)},
                                     {QStringLiteral("modified"), fi.lastModified()}});
        } catch (const std::exception& e) {
            qWarning("autosave: skipping %s: %s", qPrintable(path), e.what());
        }
    }
    recoverable_ = found;
    emit recoverableChanged();
}

bool ProjectController::recover(const QString& journal)
{
    core::Journal::Replayed r;
    replaying_ = true;
    try {
        r = core::Journal::replay(journal.toStdWString(), project_, bus_);
    } catch (const std::exception& e) {
        replaying_ = false;
        setError(tr("Could not recover %1: %2").arg(QFileInfo(journal).fileName(), QString::fromUtf8(e.what())));
        return false;
    }
    replaying_ = false;
    filePath_ = QString::fromStdString(r.meta.value("file", std::string()));
    modified_ = true;
    // Carry on in the recovered journal, so a second crash keeps both sessions' changes and history. If
    // part of it could not be replayed, start afresh from what was recovered instead.
    journal_.close(true);
    bool resumed = false;
    if (r.skipped == 0 && QFile::rename(journal, journalPath_)) {
        try {
            journal_.resume(journalPath_.toStdWString());
            resumed = true;
        } catch (const std::exception& e) {
            qWarning("autosave: %s", e.what());
        }
    }
    if (!resumed) {
        bus_.clearHistory();
        restartJournal();
    }
    QFile::remove(journal);
    QFile::remove(journal + QStringLiteral(".lock"));
    setError(r.skipped == 0 ? QString() : tr("Recovered %1 change(s); %2 could not be replayed.").arg(r.applied).arg(r.skipped));
    forgetLists();
    emit changed();
    scanRecoverable();
    return true;
}

void ProjectController::discardRecovery(const QString& journal)
{
    QFile::remove(journal);
    QFile::remove(journal + QStringLiteral(".lock"));
    scanRecoverable();
}

QVariantList ProjectController::clips() const
{
    auto& slot = lists_[0]; // clips
    if (!slot) slot = clipsNow();
    return *slot;
}

QVariantList ProjectController::clipsNow() const
{
    const core::Project& p = rendered();
    QVariantList out;
    const auto transitions = core::clipTransitions(p);
    for (std::size_t t = 0; t < p.tracks.size(); ++t) {
        const auto& track = p.tracks[t];
        if (track.kind != "video") continue;
        for (const auto& c : track.clips) {
            const core::Media* m = p.findMedia(c.media);
            if (m == nullptr || !m->video) continue;
            QVariantMap clip{{QStringLiteral("id"), QString::fromStdString(c.id)},
                             {QStringLiteral("path"), QString::fromStdString(m->path)},
                             {QStringLiteral("track"), static_cast<int>(t)},
                             {QStringLiteral("slot"), static_cast<int>(core::placementSlot(c, t))},
                             {QStringLiteral("canvasPinned"), c.canvasPinned},
                             {QStringLiteral("hidden"), track.hidden},
                             {QStringLiteral("start"), seconds(c.start)},
                             {QStringLiteral("in"), seconds(c.in)},
                             {QStringLiteral("duration"), seconds(c.duration)},
                             {QStringLiteral("speed"), c.freeze ? 0.0 : c.speed}};
            if (const QVariantList keys = keyframeList(c); !keys.isEmpty()) clip.insert(QStringLiteral("keyframes"), keys);
            if (const core::Crop flip = core::cropOf(c.params); flip.flipH || flip.flipV)
                clip.insert(QStringLiteral("flip"), QString(flip.flipH ? "h" : "") + (flip.flipV ? "v" : ""));
            if (const core::Crop crop = core::cropOf(c.params); !crop.none()) {
                clip.insert(QStringLiteral("crop"), QVariantList{crop.left, crop.top, crop.right, crop.bottom});
            }
            if (const std::string shape = core::shapeOf(c.params); shape != "rect") clip.insert(QStringLiteral("shape"), QString::fromStdString(shape));
            if (const core::ChromaKey k = core::keyOf(c.params); !k.none()) {
                clip.insert(QStringLiteral("key"), QVariantList{k.rgb[0], k.rgb[1], k.rgb[2], k.tolerance, k.softness});
                clip.insert(QStringLiteral("keyColor"), QString::fromStdString(c.params["key"].value("color", std::string())).toLower());
            }
            if (const core::ColorAdjust adj = core::adjustOf(c.params); !adj.none())
                clip.insert(QStringLiteral("adjust"), QVariantList{adj.brightness, adj.contrast, adj.saturation});
            if (const core::Border b = core::borderOf(c.params); !b.none()) {
                clip.insert(QStringLiteral("border"), QVariantList{b.rgb[0], b.rgb[1], b.rgb[2], b.width});
                clip.insert(QStringLiteral("borderColor"), QString::fromStdString(c.params["border"].value("color", std::string("#ffffff"))));
            }
            if (const auto tr = transitions.find(c.id); tr != transitions.end()) {
                // As set (for the toolbar), and as drawn (a fade from nothing is drawn as a plain fade).
                clip.insert(QStringLiteral("transition"), QString::fromStdString(core::transitionOf(c).type));
                clip.insert(QStringLiteral("transitionDrawn"), QString::fromStdString(tr->second.in.type));
                clip.insert(QStringLiteral("transitionDuration"), seconds(tr->second.in.duration));
                clip.insert(QStringLiteral("extend"), seconds(tr->second.extend));
                clip.insert(QStringLiteral("transitionOut"), QString::fromStdString(tr->second.outType));
                clip.insert(QStringLiteral("exit"), QString::fromStdString(tr->second.exit.type));
                clip.insert(QStringLiteral("exitDuration"), seconds(tr->second.exit.duration));
            }
            // What the clip asks for at its end, shown on the toolbar even while a touching next clip's
            // transition takes its place.
            if (const core::Transition own = core::transitionOf(c, "transitionOut"); !own.type.empty()) {
                clip.insert(QStringLiteral("outSetting"), QString::fromStdString(own.type));
                clip.insert(QStringLiteral("outSettingDuration"), seconds(own.duration));
            }
            out.append(clip);
        }
    }
    return out;
}

QVariantList ProjectController::sounds() const
{
    auto& slot = lists_[1]; // sounds
    if (!slot) slot = soundsNow();
    return *slot;
}

QVariantList ProjectController::soundsNow() const
{
    const core::Project& p = rendered();
    QVariantList out;
    for (const auto& track : p.tracks) {
        for (const auto& c : track.clips) {
            if (!c.plugin.empty() || c.freeze) continue; // a freeze frame is silent
            const core::Media* m = p.findMedia(c.media);
            if (m == nullptr) continue;
            // Projects saved before the probe looked for sound say audio: false, so every file is offered;
            // the mixer leaves out files with no sound.
            out.append(QVariantMap{{QStringLiteral("path"), QString::fromStdString(m->path)},
                                   {QStringLiteral("start"), seconds(c.start)},
                                   {QStringLiteral("in"), seconds(c.in)},
                                   {QStringLiteral("duration"), seconds(c.duration)},
                                   {QStringLiteral("speed"), c.speed},
                                   {QStringLiteral("volume"), c.volume},
                                   {QStringLiteral("fadeIn"), seconds(c.fadeIn)},
                                   {QStringLiteral("duck"), c.duck},
                                   {QStringLiteral("fadeOut"), seconds(c.fadeOut)},
                                   {QStringLiteral("denoise"), c.denoise},
                                   {QStringLiteral("clarity"), c.clarity},
                                   {QStringLiteral("soundFx"), toVariant(c.soundFx)},
                                   {QStringLiteral("skipSpeakers"), m->speakersApart},
                                   {QStringLiteral("muted"), track.muted}});
        }
    }
    return out;
}

QVariantList ProjectController::zooms() const
{
    auto& slot = lists_[5]; // zooms
    if (!slot) slot = zoomsNow();
    return *slot;
}

QVariantList ProjectController::zoomsNow() const
{
    const core::Project& p = rendered();
    QVariantList out;
    for (const auto& track : p.tracks) {
        if (track.kind != "zoom") continue;
        for (const auto& c : track.clips) {
            if (c.plugin != "zoom") continue;
            out.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(c.id)},
                                   {QStringLiteral("start"), seconds(c.start)},
                                   {QStringLiteral("duration"), seconds(c.duration)},
                                   {QStringLiteral("scale"), c.params.value("scale", 2.0)},
                                   {QStringLiteral("x"), c.params.value("x", 960.0)},
                                   {QStringLiteral("y"), c.params.value("y", 540.0)},
                                   {QStringLiteral("ease"), c.params.value("ease", 0.4)},
                                   {QStringLiteral("hidden"), track.hidden}});
        }
    }
    return out;
}

QVariantList ProjectController::cursors() const
{
    auto& slot = lists_[6]; // cursors
    if (!slot) slot = cursorsNow();
    return *slot;
}

QVariantList ProjectController::cursorsNow() const
{
    const core::Project& p = rendered();
    QVariantList out;
    const auto hex = [](const std::array<float, 3>& c) {
        return QColor::fromRgbF(c[0], c[1], c[2]).name(QColor::HexRgb);
    };
    for (std::size_t t = 0; t < p.tracks.size(); ++t) {
        const auto& track = p.tracks[t];
        if (track.kind != "mouse") continue;
        for (const auto& c : track.clips) {
            if (c.plugin != core::kMousePlugin) continue;
            const core::Media* m = p.findMedia(c.media);
            if (m == nullptr || !m->video) continue;
            const QString log = inputLogFor(QString::fromStdString(m->path));
            if (!QFileInfo::exists(log)) continue;
            const core::CursorStyle s = core::CursorStyle::fromParams(c.params);
            QStringList hosts;
            for (const std::string& h : core::mouseHosts(p, c)) hosts << QString::fromStdString(h);
            out.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(c.id)},
                                   {QStringLiteral("log"), log},
                                   {QStringLiteral("track"), static_cast<int>(t)},
                                   {QStringLiteral("hosts"), hosts},
                                   {QStringLiteral("start"), seconds(c.start)},
                                   {QStringLiteral("in"), seconds(c.in)},
                                   {QStringLiteral("duration"), seconds(c.duration)},
                                   {QStringLiteral("speed"), c.freeze ? 0.0 : c.speed},
                                   {QStringLiteral("show"), s.show},
                                   {QStringLiteral("scale"), s.scale},
                                   {QStringLiteral("highlight"), s.highlight},
                                   {QStringLiteral("clickSound"), s.clickSound},
                                   {QStringLiteral("spotlight"), s.spotlight},
                                   {QStringLiteral("muted"), track.muted},
                                   {QStringLiteral("smooth"), s.smooth},
                                   {QStringLiteral("clickRings"), s.rings},
                                   {QStringLiteral("rightClicks"), s.rightClicks},
                                   {QStringLiteral("cursorColor"), hex(s.cursorRgb)},
                                   {QStringLiteral("clickColor"), hex(s.clickRgb)},
                                   {QStringLiteral("rightClickColor"), hex(s.rightRgb)},
                                   {QStringLiteral("cursorShape"), QString::fromStdString(s.cursorShape)},
                                   {QStringLiteral("clickShape"), QString::fromStdString(s.clickShape)},
                                   {QStringLiteral("rightClickShape"), QString::fromStdString(s.rightShape)},
                                   {QStringLiteral("cursorImage"), QString::fromStdString(s.cursorImage)},
                                   {QStringLiteral("clickImage"), QString::fromStdString(s.clickImage)},
                                   {QStringLiteral("hidden"), track.hidden}});
        }
    }
    return out;
}

QVariantMap ProjectController::look() const
{
    return QJsonDocument::fromJson(QByteArray::fromStdString(project_.look.dump())).object().toVariantMap();
}

QVariantMap ProjectController::teleprompter() const
{
    return QJsonDocument::fromJson(QByteArray::fromStdString(project_.teleprompter.dump())).object().toVariantMap();
}

void ProjectController::setTeleprompter(const QVariantMap& settings)
{
    const core::Json next = core::Json::parse(QJsonDocument(QJsonObject::fromVariantMap(settings)).toJson(QJsonDocument::Compact).toStdString());
    if (next == project_.teleprompter) return;
    project_.teleprompter = next;
    if (!modified_) {
        modified_ = true;
        emit changed();
    }
}

QVariantMap ProjectController::editorWindow() const
{
    return QJsonDocument::fromJson(QByteArray::fromStdString(project_.editorWindow.dump())).object().toVariantMap();
}

void ProjectController::setEditorWindow(int width, int height)
{
    if (width < 200 || height < 150) return;
    project_.editorWindow = core::Json{{"width", width}, {"height", height}};
}

QVariantMap ProjectController::canvas() const
{
    const core::Canvas& c = project_.canvas;
    const core::Canvas::Rect f = c.frame();
    return {{QStringLiteral("width"), c.width},
            {QStringLiteral("height"), c.height},
            {QStringLiteral("focusX"), c.focusX},
            {QStringLiteral("focusY"), c.focusY},
            {QStringLiteral("frame"), QVariantMap{{QStringLiteral("x"), f.x}, {QStringLiteral("y"), f.y},
                                                  {QStringLiteral("width"), f.w}, {QStringLiteral("height"), f.h}}}};
}

QString ProjectController::chaptersText() const
{
    const auto stamp = [](core::Micros us) {
        const qint64 total = us / 1'000'000;
        const qint64 h = total / 3600;
        const qint64 m = total / 60 % 60;
        const qint64 s = total % 60;
        return h > 0 ? QStringLiteral("%1:%2:%3").arg(h).arg(m, 2, 10, QLatin1Char('0')).arg(s, 2, 10, QLatin1Char('0'))
                     : QStringLiteral("%1:%2").arg(m).arg(s, 2, 10, QLatin1Char('0'));
    };
    QStringList lines;
    if (project_.markers.empty()) return {};
    if (project_.markers.front().at >= 1'000'000) lines << QStringLiteral("0:00 ") + tr("Intro");
    int n = 0;
    for (const auto& k : project_.markers) {
        ++n;
        const QString name = k.label.empty() ? tr("Chapter %1").arg(n) : QString::fromStdString(k.label);
        lines << stamp(lines.isEmpty() ? 0 : k.at) + QLatin1Char(' ') + name;
    }
    return lines.join(QLatin1Char('\n'));
}

void ProjectController::copyChapters() const
{
    if (QClipboard* clipboard = QGuiApplication::clipboard()) clipboard->setText(chaptersText());
}

QVariantList ProjectController::markers() const
{
    auto& slot = lists_[8]; // markers
    if (!slot) slot = markersNow();
    return *slot;
}

QVariantList ProjectController::markersNow() const
{
    QVariantList out;
    for (const auto& k : project_.markers) {
        out.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(k.id)},
                               {QStringLiteral("at"), seconds(k.at)},
                               {QStringLiteral("label"), QString::fromStdString(k.label)}});
    }
    return out;
}

QVariantList ProjectController::captions() const
{
    auto& slot = lists_[7]; // captions
    if (!slot) slot = captionsNow();
    return *slot;
}

QVariantList ProjectController::captionsNow() const
{
    const core::Project& p = rendered();
    QVariantList out;
    for (const auto& track : p.tracks) {
        if (track.kind != "caption") continue;
        for (const auto& c : track.clips) {
            if (c.plugin != "caption") continue;
            QVariantList words;
            for (const core::CaptionWord& w : core::captionWords(c)) {
                words.append(QVariantMap{{QStringLiteral("start"), seconds(w.start)},
                                         {QStringLiteral("end"), seconds(w.end)},
                                         {QStringLiteral("text"), QString::fromStdString(w.text)}});
            }
            out.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(c.id)},
                                   {QStringLiteral("start"), seconds(c.start)},
                                   {QStringLiteral("duration"), seconds(c.duration)},
                                   {QStringLiteral("text"), QString::fromStdString(c.params.value("text", std::string()))},
                                   {QStringLiteral("words"), words},
                                   {QStringLiteral("hidden"), track.hidden}});
        }
    }
    return out;
}

QVariantList ProjectController::filters() const
{
    auto& slot = lists_[4]; // filters
    if (!slot) slot = filtersNow();
    return *slot;
}

QVariantList ProjectController::filtersNow() const
{
    const core::Project& p = rendered();
    QVariantList out;
    for (std::size_t t = 0; t < p.tracks.size(); ++t) {
        const auto& track = p.tracks[t];
        if (track.kind != "filter") continue;
        for (const auto& c : track.clips) {
            if (c.plugin != "filter") continue;
            out.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(c.id)},
                                   {QStringLiteral("track"), static_cast<int>(t)},
                                   {QStringLiteral("trackId"), QString::fromStdString(track.id)},
                                   {QStringLiteral("params"), QJsonDocument::fromJson(QByteArray::fromStdString(c.params.dump())).object().toVariantMap()},
                                   {QStringLiteral("start"), seconds(c.start)},
                                   {QStringLiteral("duration"), seconds(c.duration)},
                                   {QStringLiteral("hidden"), track.hidden}});
        }
    }
    // Filters attached to video clips: layer filters on their clip's track.
    for (const core::AttachedFilter& f : core::attachedFilters(project_)) {
        const auto& track = project_.tracks[f.track];
        out.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(f.id)},
                               {QStringLiteral("track"), static_cast<int>(f.track)},
                               {QStringLiteral("trackId"), QString::fromStdString(track.id)},
                               {QStringLiteral("host"), QString::fromStdString(f.host)},
                               {QStringLiteral("params"), QJsonDocument::fromJson(QByteArray::fromStdString(f.params.dump())).object().toVariantMap()},
                               {QStringLiteral("start"), seconds(f.start)},
                               {QStringLiteral("duration"), seconds(f.duration)},
                               {QStringLiteral("hidden"), track.hidden}});
    }
    return out;
}

bool ProjectController::facesAvailable() { return vision::facesAvailable(); }

QString ProjectController::depthModelPath()
{
    const QString file = QString::fromLatin1(vision::depthModel().file);
    for (const QString& dir : {QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("models")), SpeechModels::downloadFolder()}) {
        const QString p = QDir(dir).filePath(file);
        if (QFileInfo::exists(p)) return p;
    }
    return {};
}

void ProjectController::startDepthDownload()
{
    if (depthNet_ == nullptr) depthNet_ = new QNetworkAccessManager(this);
    const auto& info = vision::depthModel();
    QDir().mkpath(SpeechModels::downloadFolder());
    depthFile_ = std::make_unique<QSaveFile>(QDir(SpeechModels::downloadFolder()).filePath(QString::fromLatin1(info.file)));
    if (!depthFile_->open(QIODevice::WriteOnly)) {
        depthFile_.reset();
        throw std::runtime_error("cannot write to the models folder");
    }
    QNetworkRequest request{QUrl(QString::fromLatin1(info.url))};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("CanAwesome"));
    auto hash = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
    depthReply_ = depthNet_->get(request);
    depthProgress_ = 0;
    depthMessage_ = tr("Downloading the depth model…");
    emit depthChanged();
    connect(depthReply_, &QNetworkReply::readyRead, this, [this, hash] {
        const QByteArray data = depthReply_->readAll();
        hash->addData(data);
        depthFile_->write(data);
    });
    connect(depthReply_, &QNetworkReply::downloadProgress, this, [this](qint64 got, qint64 total) {
        const int p = total > 0 ? static_cast<int>(got * 100 / total) : 0;
        if (p == depthProgress_) return;
        depthProgress_ = p;
        emit depthChanged();
    });
    connect(depthReply_, &QNetworkReply::finished, this, [this, hash] {
        QNetworkReply* reply = depthReply_;
        const QByteArray rest = reply->readAll();
        hash->addData(rest);
        depthFile_->write(rest);
        const bool ok = reply->error() == QNetworkReply::NoError;
        const bool good = ok && hash->result().toHex() == QByteArray(vision::depthModel().sha256);
        if (good) depthFile_->commit();
        else depthFile_->cancelWriting();
        depthFile_.reset();
        depthMessage_ = good ? tr("Depth model installed.") : ok ? tr("The download did not match the depth model; nothing was kept.") : reply->errorString();
        depthProgress_ = good ? 100 : 0;
        reply->deleteLater();
        depthReply_ = nullptr;
        emit depthChanged();
    });
}

void ProjectController::startFaces(std::vector<FaceJob> jobs)
{
    if (facesThread_.joinable()) facesThread_.join();
    facesRunning_ = true;
    facesCancel_ = false;
    facesProgress_ = 0;
    facesMessage_ = tr("Finding faces…");
    emit facesChanged();
    const std::string model =
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("models/face_detection_yunet_2023mar.onnx")).toStdString();
    facesThread_ = std::thread([this, jobs = std::move(jobs), model] {
        std::vector<std::pair<std::string, core::Json>> results;
        std::string error;
        try {
            for (std::size_t j = 0; j < jobs.size() && !facesCancel_; ++j) {
                const FaceJob& job = jobs[j];
                // Ten looks a second: enough for faces that move, and quick on the CPU.
                const auto samples = vision::findFacesInVideo(model, job.path, job.from, job.to, 0.1, [&](double f) {
                    facesProgress_ = static_cast<int>((static_cast<double>(j) + f) * 100.0 / static_cast<double>(jobs.size()));
                    QMetaObject::invokeMethod(this, &ProjectController::facesChanged, Qt::QueuedConnection);
                    return !facesCancel_.load();
                });
                core::Json rows = core::Json::array();
                for (const auto& s : samples) {
                    core::Json row = core::Json::array({std::round(s.at * 1000) / 1000});
                    for (const auto& f : s.faces) {
                        const float v[12] = {f.x, f.y, f.w, f.h, f.eyeA[0], f.eyeA[1], f.eyeB[0], f.eyeB[1], f.mouthA[0], f.mouthA[1], f.mouthB[0], f.mouthB[1]};
                        for (float x : v) row.push_back(std::round(static_cast<double>(x) * 10000) / 10000);
                    }
                    rows.push_back(std::move(row));
                }
                results.emplace_back(job.clip, core::Json{{"rows", std::move(rows)}, {"from", job.from}, {"to", job.to}});
            }
        } catch (const std::exception& e) {
            error = e.what();
        }
        QMetaObject::invokeMethod(this, [this, results = std::move(results), error] {
            std::size_t found = 0;
            if (!results.empty()) {
                bus_.beginGroup("Find faces");
                for (const auto& [clip, r] : results) {
                    // Keep what was found before outside the part looked at now.
                    core::Json merged = core::Json::array();
                    const double from = r["from"].get<double>(), to = r["to"].get<double>();
                    for (const auto& t : project_.tracks)
                        for (const auto& c : t.clips)
                            if (c.id == clip && c.params.is_object() && c.params.contains("faces"))
                                for (const auto& row : c.params["faces"])
                                    if (row[0].get<double>() < from || row[0].get<double>() > to) merged.push_back(row);
                    for (const auto& row : r["rows"]) {
                        merged.push_back(row);
                        if (row.size() > 1) ++found;
                    }
                    std::stable_sort(merged.begin(), merged.end(), [](const core::Json& x, const core::Json& y) { return x[0].get<double>() < y[0].get<double>(); });
                    try {
                        bus_.execute("clip.set-faces", {{"clip", clip}, {"faces", merged}});
                    } catch (const std::exception&) {
                        // The clip went while faces were found.
                    }
                }
                bus_.endGroup();
            }
            if (facesThread_.joinable()) facesThread_.join();
            facesRunning_ = false;
            facesProgress_ = 100;
            facesMessage_ = !error.empty() ? QString::fromStdString(error)
                            : found == 0     ? tr("No faces found.")
                                             : tr("Faces found in %n moment(s).", nullptr, static_cast<int>(found));
            emit facesChanged();
            forgetLists();
            emit changed();
        }, Qt::QueuedConnection);
    });
}

QString ProjectController::checkShader(const QString& code) const
{
    return QString::fromStdString(render::checkUserShader(code.toStdString()));
}

QVariantList ProjectController::shaderPresets() const { return app::shaderPresets(); }

QString ProjectController::saveShaderPreset(const QString& name, const QString& code) const { return app::saveShaderPreset(name, code); }

bool ProjectController::removeShaderPreset(const QString& path) const { return app::removeShaderPreset(path); }

QString ProjectController::userShadersFolder() const { return app::userShadersDir(); }

QVariantList ProjectController::soundEffects()
{
    return AudioEditor::effectList(true);
}

QVariantList ProjectController::filterTypes()
{
    static const QVariantList types = QJsonDocument::fromJson(QByteArray::fromStdString(core::filterTypesJson().dump())).array().toVariantList();
    return types;
}

QVariantList ProjectController::filterPresets()
{
    static const QVariantList presets = QJsonDocument::fromJson(QByteArray::fromStdString(core::filterPresets().dump())).array().toVariantList();
    return presets;
}

QVariantList ProjectController::overlays() const
{
    auto& slot = lists_[3]; // overlays
    if (!slot) slot = overlaysNow();
    return *slot;
}

QVariantList ProjectController::overlaysNow() const
{
    const core::Project& p = rendered();
    QVariantList out;
    for (std::size_t ti = 0; ti < p.tracks.size(); ++ti) {
        const auto& track = p.tracks[ti];
        if (track.kind != "overlay") continue;
        for (const auto& c : track.clips) {
            if (c.plugin.empty()) continue;
            out.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(c.id)},
                                   {QStringLiteral("plugin"), QString::fromStdString(c.plugin)},
                                   {QStringLiteral("params"), QJsonDocument::fromJson(QByteArray::fromStdString(c.params.dump()))
                                                                  .object()
                                                                  .toVariantMap()},
                                   {QStringLiteral("start"), seconds(c.start)},
                                   {QStringLiteral("in"), seconds(c.in)},
                                   {QStringLiteral("duration"), seconds(c.duration)},
                                   {QStringLiteral("track"), static_cast<int>(ti)},
                                   {QStringLiteral("canvasPinned"), c.canvasPinned},
                                   {QStringLiteral("hidden"), track.hidden}});
        }
    }
    return out;
}

QVariantList ProjectController::peaks(const QString& mediaId, double from, double to, int count)
{
    const core::Media* m = project_.findMedia(mediaId.toStdString());
    if (m == nullptr || !m->audio) return {};
    return waveforms_.peaks(QString::fromStdString(m->path), seconds(m->duration), from, to, count);
}

QVariantList ProjectController::tracks() const
{
    auto& slot = lists_[2]; // tracks
    if (!slot) slot = tracksNow();
    return *slot;
}

QVariantList ProjectController::tracksNow() const
{
    QVariantList out;
    for (const auto& track : project_.tracks) {
        QVariantList clips;
        for (const auto& c : track.clips) {
            const core::Media* m = project_.findMedia(c.media);
            clips.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(c.id)},
                                     {QStringLiteral("name"), c.plugin == "zoom" ? QStringLiteral("Zoom %1×").arg(c.params.value("scale", 2.0), 0, 'g', 3)
                                                                  : c.plugin == "step" ? tr("Step %1").arg(QString::fromStdString(c.params.value("number", std::string())))
                                                                  : c.plugin == "highlight" ? tr("Highlight")
                                                                  : c.plugin == "arrow" ? tr("Arrow")
                                                                  : c.plugin == "blur" ? tr("Blur")
                                                                  : c.plugin == "filter" ? QString::fromStdString(core::filterClipName(c.params))
                                                                  : c.plugin == "keys" ? QString::fromStdString(c.params.value("keys", std::string()))
                                                                  : c.plugin == core::kMousePlugin ? tr("Mouse: %1").arg(m != nullptr ? QFileInfo(QString::fromStdString(m->path)).fileName() : QString())
                                                                  : c.plugin == "model" ? tr("3D model: %1").arg(QFileInfo(QString::fromStdString(c.params.value("model", std::string()))).fileName())
                                                                  : c.plugin == "template" ? tr("Template: %1").arg(QString::fromStdString(c.params.value("layout", std::string())))
                                                                  : c.plugin == core::kGroupPlugin ? QString::fromStdString(c.params.value("name", tr("Group").toStdString()))
                                                                  : !c.plugin.empty()
                                                                  ? QStringLiteral("\u201c%1\u201d").arg(QString::fromStdString(c.params.value("text", std::string())))
                                                                  : m != nullptr ? QFileInfo(QString::fromStdString(m->path)).fileName() : QString()},
                                     {QStringLiteral("plugin"), QString::fromStdString(c.plugin)},
                                     {QStringLiteral("text"), QString::fromStdString(c.params.value("text", std::string()))},
                                     {QStringLiteral("media"), QString::fromStdString(c.media)},
                                     {QStringLiteral("audio"), m != nullptr && m->audio && !c.freeze && c.plugin.empty()},
                                     {QStringLiteral("video"), m != nullptr && m->video && c.plugin.empty()},
                                     {QStringLiteral("path"), m != nullptr ? QString::fromStdString(m->path) : QString()},
                                     {QStringLiteral("clicks"), m != nullptr && QFileInfo::exists(inputLogFor(QString::fromStdString(m->path)))},
                                     {QStringLiteral("in"), seconds(c.in)},
                                     {QStringLiteral("speed"), c.speed},
                                     {QStringLiteral("freeze"), c.freeze},
                                     {QStringLiteral("volume"), c.volume},
                                     {QStringLiteral("fadeIn"), seconds(c.fadeIn)},
                                     {QStringLiteral("duck"), c.duck},
                                     {QStringLiteral("fadeOut"), seconds(c.fadeOut)},
                                     {QStringLiteral("denoise"), c.denoise},
                                     {QStringLiteral("clarity"), c.clarity},
                                     {QStringLiteral("soundFx"), toVariant(c.soundFx.is_array() ? c.soundFx : core::Json::array())},
                                     {QStringLiteral("transcribe"), !(c.params.is_object() && c.params.value("noTranscribe", false))},
                                     {QStringLiteral("start"), seconds(c.start)},
                                     {QStringLiteral("duration"), seconds(c.duration)},
                                     {QStringLiteral("link"), QString::fromStdString(c.link)},
                                     // A mouse clip's clicks and right clicks (recording seconds), marked along it.
                                     {QStringLiteral("clickTimes"), c.plugin == core::kMousePlugin && m != nullptr ? clicksOf(inputLogFor(QString::fromStdString(m->path))).clicks : QVariantList()},
                                     {QStringLiteral("rightClickTimes"), c.plugin == core::kMousePlugin && m != nullptr ? clicksOf(inputLogFor(QString::fromStdString(m->path))).rightClicks : QVariantList()},
                                     {QStringLiteral("linked"), c.linked()},
                                     {QStringLiteral("timePinned"), c.timePinned},
                                     {QStringLiteral("canvasPinned"), c.canvasPinned},
                                     // A group: how many tracks it holds.
                                     {QStringLiteral("groupTracks"), c.plugin == core::kGroupPlugin && c.params.contains("tracks")
                                                                         ? static_cast<int>(c.params["tracks"].size()) : 0},
                                     {QStringLiteral("keyframes"), keyframeList(c)},
                                     {QStringLiteral("attached"), attachedList(c)},
                                     {QStringLiteral("transitionIn"), transitionMap(c, "transition")},
                                     {QStringLiteral("transitionOut"), transitionMap(c, "transitionOut")}});
        }
        out.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(track.id)},
                               {QStringLiteral("name"), QString::fromStdString(track.name)},
                               {QStringLiteral("kind"), QString::fromStdString(track.kind)},
                               {QStringLiteral("whole"), track.whole},
                               {QStringLiteral("hidden"), track.hidden},
                               {QStringLiteral("muted"), track.muted},
                               {QStringLiteral("collapsed"), track.collapsed},
                               {QStringLiteral("clips"), clips}});
    }
    return out;
}

QVariantList ProjectController::openGroups() const
{
    QVariantList out;
    if (!project_.openGroups.is_array()) return out;
    for (const core::Json& e : project_.openGroups) {
        QStringList ids;
        for (const core::Json& id : e.value("tracks", core::Json::array()))
            if (id.is_string()) ids << QString::fromStdString(id.get<std::string>());
        const core::Json clip = e.value("clip", core::Json::object());
        const core::Json params = clip.value("params", core::Json::object());
        out.append(QVariantMap{{QStringLiteral("clip"), QString::fromStdString(clip.value("id", std::string()))},
                               {QStringLiteral("name"), QString::fromStdString(params.value("name", tr("Group").toStdString()))},
                               {QStringLiteral("start"), clip.contains("start") ? clip["start"].get<double>() : 0.0},
                               {QStringLiteral("duration"), clip.contains("duration") ? clip["duration"].get<double>() : 0.0},
                               {QStringLiteral("tracks"), ids}});
    }
    return out;
}

double ProjectController::duration() const
{
    return seconds(project_.duration());
}

QString ProjectController::undoText() const
{
    return QString::fromStdString(bus_.undoLabel());
}

QString ProjectController::redoText() const
{
    return QString::fromStdString(bus_.redoLabel());
}

void ProjectController::setError(const QString& e)
{
    if (e == error_) return;
    error_ = e;
    emit errorChanged();
}

QVariant ProjectController::run(const QString& name, const QVariantMap& params)
{
    try {
        const core::Json result = bus_.execute(name.toStdString(), toJson(params));
        setError({});
        return toVariant(result);
    } catch (const std::exception& e) {
        setError(QString::fromUtf8(e.what()));
        return {};
    }
}

void ProjectController::undo()
{
    if (!bus_.canUndo()) return;
    bus_.undo();
    setError({});
}

void ProjectController::redo()
{
    if (!bus_.canRedo()) return;
    bus_.redo();
    setError({});
}

QString ProjectController::inputLogFor(const QString& mediaPath)
{
    return mediaPath + QStringLiteral(".input.jsonl");
}

const ProjectController::LogClicks& ProjectController::clicksOf(const QString& log) const
{
    const QDateTime modified = QFileInfo(log).lastModified();
    auto [it, fresh] = logClicks_.try_emplace(log);
    if (!fresh && it->second.modified == modified) return it->second;
    it->second = LogClicks{modified, {}, {}};
    QFile f(log);
    if (!f.open(QIODevice::ReadOnly)) return it->second;
    try {
        const core::CursorPath path = core::parseCursorPath(f.readAll().toStdString());
        for (const core::Click& c : path.clicks) it->second.clicks.append(seconds(c.t));
        for (const core::Click& c : path.rightClicks) it->second.rightClicks.append(seconds(c.t));
    } catch (const std::exception&) {
        // Not an input log: no marks.
    }
    return it->second;
}

QVariantList ProjectController::missingMedia() const
{
    QVariantList out;
    for (const auto& m : project_.media) {
        const QString path = QString::fromStdString(m.path);
        if (QFileInfo::exists(path)) continue;
        out.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(m.id)},
                               {QStringLiteral("path"), path},
                               {QStringLiteral("name"), QFileInfo(path).fileName()}});
    }
    return out;
}

QVariantList ProjectController::mediaFiles() const
{
    QVariantList out;
    const QHash<QString, MediaLink> links = mediaLinks();
    for (const auto& m : project_.media) {
        int uses = 0;
        for (const auto& t : rendered().tracks) // clips in groups count
            for (const auto& c : t.clips) {
                if (c.media == m.id) ++uses;
                // A font or a model is used by the clips that name its file.
                if (!m.kind.empty() && c.params.is_object() &&
                    (c.params.value("font", std::string()) == m.path || c.params.value("model", std::string()) == m.path))
                    ++uses;
            }
        const QString path = QString::fromStdString(m.path);
        out.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(m.id)},
                               {QStringLiteral("path"), path},
                               {QStringLiteral("name"), QFileInfo(path).fileName()},
                               {QStringLiteral("duration"), seconds(m.duration)},
                               {QStringLiteral("video"), m.video},
                               {QStringLiteral("audio"), m.audio},
                               {QStringLiteral("kind"), QString::fromStdString(m.kind)},
                               {QStringLiteral("uses"), uses},
                               // Recorded together with other files of the media: they share this link.
                               {QStringLiteral("link"), links.value(QString::fromStdString(m.id)).link},
                               {QStringLiteral("linkOffset"), links.value(QString::fromStdString(m.id)).offset},
                               {QStringLiteral("missing"), !QFileInfo::exists(path)}});
    }
    return out;
}

QString ProjectController::placeMedia(const QString& mediaId, double at)
{
    const core::Media* m = project_.findMedia(mediaId.toStdString());
    if (m == nullptr) {
        setError(tr("No media %1").arg(mediaId));
        return {};
    }
    const QString path = QString::fromStdString(m->path);
    const std::string kind = m->video ? "video" : "audio";
    bus_.beginGroup("Add " + QFileInfo(path).fileName().toStdString());
    QString track;
    for (const auto& t : project_.tracks) {
        if (t.kind == kind) {
            track = QString::fromStdString(t.id);
            break;
        }
    }
    if (track.isEmpty()) {
        track = run(QStringLiteral("track.add"), {{QStringLiteral("kind"), QString::fromStdString(kind)},
                                                  {QStringLiteral("name"), QFileInfo(path).completeBaseName()}})
                    .toMap()
                    .value(QStringLiteral("id"))
                    .toString();
    }
    QString clipId;
    if (!track.isEmpty()) {
        clipId = run(QStringLiteral("clip.add"), clipParams(path, {{QStringLiteral("track"), track},
                                                              {QStringLiteral("media"), mediaId},
                                                              {QStringLiteral("start"), std::max(0.0, at)}}))
                     .toMap()
                     .value(QStringLiteral("id"))
                     .toString();
    }
    bus_.endGroup();
    return clipId;
}

QStringList ProjectController::stageUrls(const QList<QUrl>& urls, bool withTake)
{
    QStringList paths;
    for (const QUrl& u : urls) paths << (u.isLocalFile() ? u.toLocalFile() : u.toString());
    return stageFiles(paths, withTake);
}

QStringList ProjectController::takeFilesFor(const QList<QUrl>& urls) const
{
    QStringList given, out, seen;
    for (const QUrl& u : urls) given << QFileInfo(u.isLocalFile() ? u.toLocalFile() : u.toString()).absoluteFilePath();
    for (const QString& path : given) {
        const QString recording = takeRecordingFor(path);
        if (recording.isEmpty() || seen.contains(recording)) continue;
        seen << recording;
        QStringList files{recording};
        for (const TakePart& part : takePartsOf(recording)) files << part.path;
        for (const QString& f : files)
            if (!given.contains(f) && !hasMedia(f) && !out.contains(QFileInfo(f).fileName())) out << QFileInfo(f).fileName();
    }
    return out;
}

QString ProjectController::takeRecordingFor(const QString& given) const
{
    const QFileInfo file(given);
    if (!file.isFile() || !core::mediaKindForPath(file.absoluteFilePath().toStdString()).empty()) return {};
    // Copied out of a recording: the recording names itself in the file, or by the name it was given.
    std::string marked;
    try {
        marked = media::takeOf(file.absoluteFilePath().toStdString());
    } catch (const std::exception&) {
    }
    if (!marked.empty()) {
        const QString recording = file.absoluteDir().filePath(QString::fromStdString(marked));
        if (QFileInfo(recording).isFile() && QFileInfo(recording).absoluteFilePath() != file.absoluteFilePath()) return QFileInfo(recording).absoluteFilePath();
    }
    static const QRegularExpression part(QStringLiteral("^(.*) (speakers|webcam( \\d+)?)$"));
    if (const auto m = part.match(file.completeBaseName()); m.hasMatch()) {
        for (const char* ext : {".mkv", ".mp4", ".mov"}) {
            const QString recording = file.absoluteDir().filePath(m.captured(1) + QLatin1String(ext));
            if (QFileInfo(recording).isFile()) return QFileInfo(recording).absoluteFilePath();
        }
    }
    // A recording itself, when it has parts.
    return takePartsOf(file.absoluteFilePath()).empty() ? QString() : file.absoluteFilePath();
}

std::vector<ProjectController::TakePart> ProjectController::takePartsOf(const QString& recording) const
{
    std::vector<TakePart> out;
    const QFileInfo file(recording);
    const QString base = file.absolutePath() + QLatin1Char('/') + file.completeBaseName();
    try {
        if (const media::SpeakersTrack s = media::speakersTrack(recording.toStdString()); s.stream >= 0)
            out.push_back({base + QStringLiteral(" speakers.mka"), s.offset, true, s.stream});
        int n = 0;
        for (const media::ExtraVideo& v : media::extraVideoTracks(recording.toStdString())) {
            ++n;
            out.push_back({base + (n == 1 ? QStringLiteral(" webcam") : QStringLiteral(" webcam %1").arg(n)) + QStringLiteral(".mkv"), v.offset, false, v.stream});
        }
    } catch (const std::exception&) {
        return {}; // not a file FFmpeg reads: no take
    }
    return out;
}

QHash<QString, ProjectController::MediaLink> ProjectController::mediaLinks() const
{
    QHash<QString, MediaLink> out;
    for (const auto& m : project_.media)
        if (!m.link.empty()) out.insert(QString::fromStdString(m.id), {QString::fromStdString(m.link), seconds(m.linkOffset)});
    // Media linked before the media kept links: the clips of a take are linked, so their files are too.
    std::map<std::string, std::vector<std::pair<std::string, core::Micros>>> groups;
    for (const auto& t : project_.tracks)
        for (const auto& c : t.clips)
            if (c.linked() && !c.media.empty() && !out.contains(QString::fromStdString(c.media))) groups[c.link].push_back({c.media, c.start - c.in});
    for (const auto& [link, members] : groups) {
        std::vector<std::string> ids;
        core::Micros first = members.front().second;
        for (const auto& [id, at] : members) {
            if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
            first = std::min(first, at);
        }
        if (ids.size() < 2) continue;
        for (const auto& [id, at] : members)
            if (!out.contains(QString::fromStdString(id))) out.insert(QString::fromStdString(id), {QStringLiteral("clips:") + QString::fromStdString(link), seconds(at - first)});
    }
    return out;
}

QStringList ProjectController::stageFiles(const QStringList& given, bool withTake)
{
    QStringList ids, failures;
    QStringList paths = given;
    bus_.beginGroup(paths.size() == 1 ? "Add " + QFileInfo(paths.front()).fileName().toStdString() + " to the media"
                                      : "Add " + std::to_string(paths.size()) + " files to the media");
    // One file into the media (or the id it has there already); "" and a failure when it cannot be read.
    const auto stageOne = [&](const QString& file, bool speakersApart) -> QString {
        const QString path = QFileInfo(file).absoluteFilePath();
        for (const auto& m : project_.media)
            if (QString::fromStdString(m.path) == path) return QString::fromStdString(m.id);
        const std::string kind = core::mediaKindForPath(path.toStdString());
        QVariantMap params{{QStringLiteral("path"), path}};
        if (!kind.empty()) {
            if (!QFileInfo(path).isFile()) {
                failures << tr("%1: not a file").arg(QFileInfo(path).fileName());
                return {};
            }
            if (kind == "model") {
                std::string why;
                if (render::cachedMesh(path.toStdString(), &why) == nullptr) {
                    failures << QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), QString::fromStdString(why));
                    return {};
                }
            }
            params.insert(QStringLiteral("kind"), QString::fromStdString(kind));
        } else {
            Probe probe;
            try {
                probe = prober_(path);
            } catch (const std::exception& e) {
                failures << QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), QString::fromUtf8(e.what()));
                return {};
            }
            params.insert(QStringLiteral("duration"), probe.seconds);
            params.insert(QStringLiteral("video"), probe.video);
            params.insert(QStringLiteral("audio"), probe.audio);
            if (speakersApart) params.insert(QStringLiteral("speakersApart"), true);
        }
        const QVariant r = run(QStringLiteral("media.add"), params);
        if (r.isValid()) return r.toMap().value(QStringLiteral("id")).toString();
        failures << QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), error_);
        return {};
    };
    QStringList takes;
    for (const QString& file : paths) {
        const QString recording = withTake ? takeRecordingFor(file) : QString();
        if (recording.isEmpty()) {
            const QString id = stageOne(file, false);
            if (!id.isEmpty()) ids << id;
            continue;
        }
        if (takes.contains(recording)) continue;
        takes << recording;
        // The whole take, linked: the parts not copied out of the recording yet are copied now.
        std::vector<TakePart> parts = takePartsOf(recording);
        bool speakers = false;
        for (TakePart& part : parts) {
            if (!QFileInfo::exists(part.path)) {
                try {
                    media::extractTrack(recording.toStdString(), part.stream, part.path.toStdString());
                } catch (const std::exception& e) {
                    QFile::remove(part.path);
                    failures << QStringLiteral("%1: %2").arg(QFileInfo(part.path).fileName(), QString::fromUtf8(e.what()));
                    part.path.clear();
                    continue;
                }
            }
            speakers = speakers || part.speakers;
        }
        QStringList take{stageOne(recording, speakers)};
        QVariantList offsets{0.0};
        for (const TakePart& part : parts) {
            if (part.path.isEmpty()) continue;
            take << stageOne(part.path, false);
            offsets << part.offset;
        }
        for (const QString& id : take)
            if (!id.isEmpty()) ids << id;
        if (!take.contains(QString()) && take.size() >= 2)
            run(QStringLiteral("media.link"), {{QStringLiteral("media"), take}, {QStringLiteral("offsets"), offsets}});
    }
    bus_.endGroup();
    setError(failures.join(QLatin1Char('\n')));
    return ids;
}

QString ProjectController::dropMedia(const QString& mediaId, const QVariantMap& where)
{
    const core::Media* m = project_.findMedia(mediaId.toStdString());
    if (m == nullptr) {
        setError(tr("No media %1").arg(mediaId));
        return {};
    }
    const QString path = QString::fromStdString(m->path);
    const std::string kind = m->kind;
    const double at = std::max(0.0, where.value(QStringLiteral("at")).toDouble());
    const int trackIndex = where.contains(QStringLiteral("track")) ? where.value(QStringLiteral("track")).toInt() : -1;
    const int newTrackAt = where.contains(QStringLiteral("newTrackAt")) ? where.value(QStringLiteral("newTrackAt")).toInt() : -1;
    const bool placed = where.contains(QStringLiteral("x")) && where.contains(QStringLiteral("y"));
    const QString name = QFileInfo(path).completeBaseName();

    // The track it goes on: a new one where asked, else the one under the drop.
    const auto trackFor = [&](const QString& trackKind) -> QString {
        if (newTrackAt >= 0) {
            return run(QStringLiteral("track.add"), {{QStringLiteral("kind"), trackKind}, {QStringLiteral("name"), name}, {QStringLiteral("at"), newTrackAt}})
                .toMap()
                .value(QStringLiteral("id"))
                .toString();
        }
        if (trackIndex >= 0 && trackIndex < static_cast<int>(project_.tracks.size())) {
            const auto& t = project_.tracks[static_cast<std::size_t>(trackIndex)];
            if (QString::fromStdString(t.kind) != trackKind) {
                setError(tr("%1 goes on a %2 track, not on %3").arg(QFileInfo(path).fileName(), trackKind, QString::fromStdString(t.name)));
                return {};
            }
            return QString::fromStdString(t.id);
        }
        setError(tr("Drop %1 on a track, or between two for a new one").arg(QFileInfo(path).fileName()));
        return {};
    };

    if (kind == "font") {
        const QString clip = where.value(QStringLiteral("clip")).toString();
        if (clip.isEmpty()) {
            setError(tr("Drop a font on a title, lower third, callout or step number to use it there"));
            return {};
        }
        const QVariant r = run(QStringLiteral("annotation.set"), {{QStringLiteral("clip"), clip},
                                                                   {QStringLiteral("params"), QVariantMap{{QStringLiteral("font"), path}}}});
        return r.isValid() ? clip : QString();
    }
    bus_.beginGroup("Add " + QFileInfo(path).fileName().toStdString());
    QString out;
    if (kind == "captions") {
        const QVariant r = run(QStringLiteral("captions.open"), {{QStringLiteral("path"), path}, {QStringLiteral("offset"), at}});
        if (r.isValid()) out = mediaId;
    } else if (kind == "model") {
        const QString track = (newTrackAt >= 0 || trackIndex >= 0) ? trackFor(QStringLiteral("overlay")) : QString();
        if (track.isEmpty() && (newTrackAt >= 0 || trackIndex >= 0)) {
            bus_.endGroup();
            return {};
        }
        QVariantMap params{{QStringLiteral("model"), path}};
        if (placed) {
            params.insert(QStringLiteral("x"), where.value(QStringLiteral("x")));
            params.insert(QStringLiteral("y"), where.value(QStringLiteral("y")));
        }
        QVariantMap args{{QStringLiteral("kind"), QStringLiteral("model")}, {QStringLiteral("start"), at}, {QStringLiteral("duration"), 5.0},
                         {QStringLiteral("params"), params}};
        if (!track.isEmpty()) args.insert(QStringLiteral("track"), track);
        out = run(QStringLiteral("annotation.add"), args).toMap().value(QStringLiteral("id")).toString();
    } else {
        const QString track = trackFor(m->video ? QStringLiteral("video") : QStringLiteral("audio"));
        if (!track.isEmpty()) {
            out = run(QStringLiteral("clip.add"), clipParams(path, {{QStringLiteral("track"), track},
                                                                    {QStringLiteral("media"), mediaId},
                                                                    {QStringLiteral("start"), at}}))
                      .toMap()
                      .value(QStringLiteral("id"))
                      .toString();
            if (!out.isEmpty() && placed && m->video) {
                // `where` is in canvas pixels and its scale a share of the frame's width; motion moves and sizes
                // the picture from where its track puts it (the first track fills the frame, others are tiles).
                std::size_t index = 0;
                for (std::size_t i = 0; i < project_.tracks.size(); ++i)
                    if (QString::fromStdString(project_.tracks[i].id) == track) index = i;
                const QRectF base = render::placeTrack(index, QSizeF(core::kCanvasWidth, core::kCanvasHeight)).rect;
                const double share = where.value(QStringLiteral("scale"), 1.0).toDouble();
                run(QStringLiteral("clip.set-keyframe"), {{QStringLiteral("clip"), out},
                                                          {QStringLiteral("at"), at},
                                                          {QStringLiteral("mode"), QStringLiteral("clip")},
                                                          {QStringLiteral("x"), where.value(QStringLiteral("x")).toDouble() - base.center().x()},
                                                          {QStringLiteral("y"), where.value(QStringLiteral("y")).toDouble() - base.center().y()},
                                                          {QStringLiteral("scale"), std::clamp(share * core::kCanvasWidth / base.width(), 0.05, 10.0)}});
            }
            // The rest of its take comes along, each on a track of its own, linked as recorded.
            if (!out.isEmpty()) addLinkedMedia(mediaId, out, at);
        }
    }
    bus_.endGroup();
    if (!out.isEmpty()) setError({});
    return out;
}

void ProjectController::addLinkedMedia(const QString& mediaId, const QString& clipId, double at)
{
    const QHash<QString, MediaLink> links = mediaLinks();
    const auto self = links.constFind(mediaId);
    if (self == links.constEnd() || self->link.isEmpty()) return;
    int below = -1; // the dropped clip's track
    for (std::size_t i = 0; i < project_.tracks.size(); ++i)
        for (const auto& c : project_.tracks[i].clips)
            if (QString::fromStdString(c.id) == clipId) below = static_cast<int>(i);
    QStringList take{clipId};
    int videoAbove = 0;
    for (const auto& m : std::vector<core::Media>(project_.media)) {
        const QString id = QString::fromStdString(m.id);
        if (id == mediaId || links.value(id).link != self->link || !m.kind.empty()) continue;
        double start = at + links.value(id).offset - self->offset;
        double in = 0;
        if (start < 0) {
            in = -start;
            start = 0;
        }
        const double length = seconds(m.duration) - in;
        if (length < 0.1) continue;
        const QString path = QString::fromStdString(m.path);
        const bool speakers = QFileInfo(path).completeBaseName().endsWith(QStringLiteral(" speakers"));
        QVariantMap trackArgs{{QStringLiteral("kind"), m.video ? QStringLiteral("video") : QStringLiteral("audio")},
                              {QStringLiteral("name"), speakers ? tr("Speakers") : QFileInfo(path).completeBaseName()}};
        if (m.video && below >= 0) trackArgs.insert(QStringLiteral("at"), below + 1 + videoAbove++);
        const QString track = run(QStringLiteral("track.add"), trackArgs).toMap().value(QStringLiteral("id")).toString();
        if (track.isEmpty()) continue;
        const QString clip = run(QStringLiteral("clip.add"), {{QStringLiteral("track"), track},
                                                              {QStringLiteral("media"), id},
                                                              {QStringLiteral("start"), start},
                                                              {QStringLiteral("in"), in},
                                                              {QStringLiteral("duration"), length}})
                                 .toMap()
                                 .value(QStringLiteral("id"))
                                 .toString();
        if (!clip.isEmpty()) take << clip;
    }
    if (take.size() >= 2) run(QStringLiteral("clip.link"), {{QStringLiteral("clips"), take}});
}

int ProjectController::removeUnusedMedia()
{
    QStringList unused;
    for (const QVariant& v : mediaFiles()) {
        const QVariantMap f = v.toMap();
        if (f.value(QStringLiteral("uses")).toInt() == 0) unused << f.value(QStringLiteral("id")).toString();
    }
    if (unused.isEmpty()) return 0;
    bus_.beginGroup(unused.size() == 1 ? std::string("Remove unused media") : "Remove " + std::to_string(unused.size()) + " unused media files");
    int removed = 0;
    for (const QString& id : unused)
        if (run(QStringLiteral("media.remove"), {{QStringLiteral("media"), id}}).isValid()) ++removed;
    bus_.endGroup();
    return removed;
}

bool ProjectController::relink(const QString& mediaId, const QString& given)
{
    const QString path = QFileInfo(given).absoluteFilePath();
    const auto relinkOne = [this](const QString& id, const QString& file) {
        Probe probe;
        try {
            probe = prober_(file);
        } catch (const std::exception& e) {
            setError(tr("%1: %2").arg(QFileInfo(file).fileName(), QString::fromUtf8(e.what())));
            return false;
        }
        return run(QStringLiteral("media.relink"), {{QStringLiteral("media"), id},
                                                    {QStringLiteral("path"), file},
                                                    {QStringLiteral("duration"), probe.seconds},
                                                    {QStringLiteral("video"), probe.video},
                                                    {QStringLiteral("audio"), probe.audio}})
            .isValid();
    };
    bus_.beginGroup("Relink " + QFileInfo(path).fileName().toStdString());
    const bool ok = relinkOne(mediaId, path);
    if (ok) {
        // Files that moved together: look for the other missing ones next to this one.
        const QDir folder = QFileInfo(path).absoluteDir();
        for (const QVariant& v : missingMedia()) {
            const QVariantMap m = v.toMap();
            const QString candidate = folder.filePath(m.value(QStringLiteral("name")).toString());
            if (QFileInfo::exists(candidate)) relinkOne(m.value(QStringLiteral("id")).toString(), candidate);
        }
    }
    bus_.endGroup();
    if (ok) setError({});
    return ok;
}

bool ProjectController::addFiles(const QStringList& given)
{
    // Captions, fonts and 3D models have no place of their own on the timeline: they go to the media to be
    // dragged where they are used.
    QStringList paths, staged;
    for (const QString& p : given) (core::mediaKindForPath(p.toStdString()).empty() ? paths : staged) << p;
    if (!staged.isEmpty()) {
        stageFiles(staged);
        if (paths.isEmpty()) return error_.isEmpty();
    }
    QStringList failures;
    bus_.beginGroup(paths.size() == 1 ? "Add " + QFileInfo(paths.front()).fileName().toStdString()
                                      : "Add " + std::to_string(paths.size()) + " files");
    for (const QString& file : paths) {
        const QString path = QFileInfo(file).absoluteFilePath(); // projects keep absolute paths
        Probe probe;
        try {
            probe = prober_(path);
        } catch (const std::exception& e) {
            failures << QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), QString::fromUtf8(e.what()));
            continue;
        }
        double speakersOffset = 0;
        const QString speakers = probe.audio ? speakersFileFor(path, &speakersOffset) : QString();
        const QVariant media = run(QStringLiteral("media.add"), {{QStringLiteral("path"), path},
                                                                 {QStringLiteral("duration"), probe.seconds},
                                                                 {QStringLiteral("video"), probe.video},
                                                                 {QStringLiteral("audio"), probe.audio},
                                                                 {QStringLiteral("speakersApart"), !speakers.isEmpty()}});
        // Sound-only files go on an audio track.
        const QVariant track = media.isValid() ? run(QStringLiteral("track.add"), {{QStringLiteral("name"), QFileInfo(path).completeBaseName()},
                                                                                   {QStringLiteral("kind"), probe.video ? QStringLiteral("video") : QStringLiteral("audio")}})
                                               : QVariant();
        const QVariant clip = track.isValid() ? run(QStringLiteral("clip.add"), clipParams(path, {{QStringLiteral("track"), track.toMap().value(QStringLiteral("id"))},
                                                                                             {QStringLiteral("media"), media.toMap().value(QStringLiteral("id"))},
                                                                                             {QStringLiteral("start"), 0}}))
                                              : QVariant();
        if (!clip.isValid()) failures << QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), error_);
        else {
            addRecordingMarkers(path, 0, probe.seconds);
            addTakeParts(path, clip.toMap().value(QStringLiteral("id")).toString(), track.toMap().value(QStringLiteral("id")).toString(), 0,
                         probe.seconds, speakers, speakersOffset, probe.video);
        }
    }
    bus_.endGroup();
    setError(failures.join(QLatin1Char('\n')));
    return failures.isEmpty();
}

QString ProjectController::appendFile(const QString& given)
{
    return addRecording(given, -1, false);
}

QString ProjectController::placeRecording(const QString& given, const QString& where, double at)
{
    if (where == QStringLiteral("media")) {
        const QStringList ids = stageFiles({given});
        return ids.isEmpty() ? QString() : ids.constFirst();
    }
    if (where == QStringLiteral("start")) return addRecording(given, 0, true);
    if (where == QStringLiteral("cursor")) return addRecording(given, (std::max)(0.0, at), true);
    return addRecording(given, -1, false);
}

QString ProjectController::addRecording(const QString& given, double at, bool insert)
{
    const QString path = QFileInfo(given).absoluteFilePath();
    Probe probe;
    try {
        probe = prober_(path);
    } catch (const std::exception& e) {
        setError(QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), QString::fromUtf8(e.what())));
        return {};
    }
    bus_.beginGroup("Add " + QFileInfo(path).fileName().toStdString());
    QString clipId;
    // Room for it first, where something already plays there or later.
    if (insert && at >= 0 && at < duration() && probe.seconds > 0)
        run(QStringLiteral("timeline.insert"), {{QStringLiteral("at"), at}, {QStringLiteral("duration"), probe.seconds}});
    double speakersOffset = 0;
    const QString speakers = probe.audio ? speakersFileFor(path, &speakersOffset) : QString();
    const QVariant media = run(QStringLiteral("media.add"), {{QStringLiteral("path"), path},
                                                             {QStringLiteral("duration"), probe.seconds},
                                                             {QStringLiteral("video"), probe.video},
                                                             {QStringLiteral("audio"), probe.audio},
                                                             {QStringLiteral("speakersApart"), !speakers.isEmpty()}});
    if (media.isValid()) {
        QString track;
        double end = 0;
        for (const auto& t : project_.tracks) {
            if (t.kind != "video") continue;
            track = QString::fromStdString(t.id);
            if (!t.clips.empty()) end = seconds(t.clips.back().end());
            break;
        }
        if (track.isEmpty()) {
            track = run(QStringLiteral("track.add"), {{QStringLiteral("name"), tr("Screen")}}).toMap().value(QStringLiteral("id")).toString();
        }
        const double start = at >= 0 ? at : end;
        if (!track.isEmpty()) {
            clipId = run(QStringLiteral("clip.add"), clipParams(path, {{QStringLiteral("track"), track},
                                                                  {QStringLiteral("media"), media.toMap().value(QStringLiteral("id"))},
                                                                  {QStringLiteral("start"), start}}))
                         .toMap()
                         .value(QStringLiteral("id"))
                         .toString();
            if (!clipId.isEmpty()) addRecordingMarkers(path, start, probe.seconds);
            if (!clipId.isEmpty()) addTakeParts(path, clipId, track, start, probe.seconds, speakers, speakersOffset, probe.video);
        }
    }
    bus_.endGroup();
    return clipId;
}

QString ProjectController::markersPathFor(const QString& mediaPath)
{
    return mediaPath + QStringLiteral(".markers.json");
}

void ProjectController::addRecordingMarkers(const QString& path, double start, double seconds)
{
    QFile f(markersPathFor(path));
    if (!f.open(QIODevice::ReadOnly)) return;
    const core::Json doc = core::Json::parse(f.readAll().toStdString(), nullptr, false);
    if (!doc.is_object() || !doc.contains("markers") || !doc["markers"].is_array()) return;
    for (const core::Json& m : doc["markers"]) {
        if (!m.is_object() || !m.contains("at") || !m["at"].is_number()) continue;
        const double at = m["at"].get<double>();
        if (at < 0 || at > seconds) continue;
        run(QStringLiteral("marker.add"), {{QStringLiteral("at"), start + at},
                                           {QStringLiteral("label"), QString::fromStdString(m.value("label", std::string()))}});
    }
}

QString ProjectController::speakersFileFor(const QString& path, double* offset)
{
    media::SpeakersTrack found;
    try {
        found = media::speakersTrack(path.toStdString());
    } catch (const std::exception&) {
        return {}; // not a file FFmpeg reads
    }
    if (found.stream < 0) return {};
    const QFileInfo file(path);
    const QString out = file.absolutePath() + QLatin1Char('/') + file.completeBaseName() + QStringLiteral(" speakers.mka");
    if (!QFileInfo::exists(out)) {
        try {
            media::extractTrack(path.toStdString(), found.stream, out.toStdString());
        } catch (const std::exception& e) {
            QFile::remove(out);
            setError(tr("The speakers' sound in %1 could not be put on a track of its own: %2").arg(file.fileName(), QString::fromUtf8(e.what())));
            return {};
        }
    }
    if (offset != nullptr) *offset = found.offset;
    return out;
}

void ProjectController::addTakeParts(const QString& path, const QString& screenClip, const QString& screenTrack, double start,
                                     double seconds, const QString& speakers, double speakersOffset, bool video)
{
    QStringList take{screenClip};
    if (video) take << addWebcams(path, screenTrack, start, seconds);
    if (!speakers.isEmpty()) {
        Probe probe;
        try {
            probe = prober_(speakers);
        } catch (const std::exception&) {
            probe.seconds = 0;
        }
        // In step with the screen, as the sound was in the recording.
        const double inPoint = std::max(0.0, -speakersOffset);
        const double clipStart = start + std::max(0.0, speakersOffset);
        const double length = std::min(probe.seconds - inPoint, seconds - std::max(0.0, speakersOffset));
        if (length >= 0.1) {
            const QVariant media = run(QStringLiteral("media.add"), {{QStringLiteral("path"), speakers},
                                                                     {QStringLiteral("duration"), probe.seconds},
                                                                     {QStringLiteral("video"), false},
                                                                     {QStringLiteral("audio"), true}});
            const QVariant track = media.isValid() ? run(QStringLiteral("track.add"), {{QStringLiteral("kind"), QStringLiteral("audio")},
                                                                                       {QStringLiteral("name"), tr("Speakers")}})
                                                   : QVariant();
            const QString clip = track.isValid() ? run(QStringLiteral("clip.add"), {{QStringLiteral("track"), track.toMap().value(QStringLiteral("id"))},
                                                                                   {QStringLiteral("media"), media.toMap().value(QStringLiteral("id"))},
                                                                                   {QStringLiteral("start"), clipStart},
                                                                                   {QStringLiteral("in"), inPoint},
                                                                                   {QStringLiteral("duration"), length}})
                                                       .toMap()
                                                       .value(QStringLiteral("id"))
                                                       .toString()
                                                 : QString();
            if (!clip.isEmpty()) take << clip;
        }
    }
    // Linked: moving, trimming, splitting or deleting one does the same to the rest until it is unlinked.
    if (take.size() < 2) return;
    run(QStringLiteral("clip.link"), {{QStringLiteral("clips"), take}});
    // Their files too, so the media keeps them together and brings them back together.
    QStringList files;
    QVariantList offsets;
    core::Micros first = 0;
    for (const QString& id : take) {
        for (const auto& t : project_.tracks)
            for (const auto& c : t.clips) {
                if (QString::fromStdString(c.id) != id || files.contains(QString::fromStdString(c.media))) continue;
                if (files.isEmpty()) first = c.start - c.in;
                files << QString::fromStdString(c.media);
                offsets << static_cast<double>(c.start - c.in - first) / 1e6;
            }
    }
    if (files.size() >= 2) run(QStringLiteral("media.link"), {{QStringLiteral("media"), files}, {QStringLiteral("offsets"), offsets}});
}

QStringList ProjectController::addWebcams(const QString& path, const QString& screenTrack, double start, double seconds)
{
    QStringList added;
    std::vector<media::ExtraVideo> extras;
    try {
        extras = media::extraVideoTracks(path.toStdString());
    } catch (const std::exception&) {
        return added; // not a file FFmpeg reads: no webcam in it either
    }
    const QFileInfo file(path);
    int n = 0;
    int placedCount = 0; // webcams put on the timeline so far: each goes on a track above the last
    // Up to three webcams sit side by side along the bottom; more get smaller, four to a row, rows going up.
    const int perRow = extras.size() <= 3 ? 3 : 4;
    const double widthShare = extras.size() <= 3 ? 0.28 : 0.2;
    for (const media::ExtraVideo& v : extras) {
        ++n;
        const QString out = file.absolutePath() + QLatin1Char('/') + file.completeBaseName() +
                            (n == 1 ? QStringLiteral(" webcam") : QStringLiteral(" webcam %1").arg(n)) + QStringLiteral(".mkv");
        if (!QFileInfo::exists(out)) {
            try {
                media::extractTrack(path.toStdString(), v.stream, out.toStdString());
            } catch (const std::exception& e) {
                QFile::remove(out);
                setError(tr("The webcam in %1 could not be read: %2").arg(file.fileName(), QString::fromUtf8(e.what())));
                continue;
            }
        }
        Probe probe;
        try {
            probe = prober_(out);
        } catch (const std::exception&) {
            continue;
        }
        // In step with the screen: the webcam's first frame may come a little after the screen's, or before.
        const double inPoint = std::max(0.0, -v.offset);
        const double clipStart = start + std::max(0.0, v.offset);
        const double length = std::min(probe.seconds - inPoint, seconds - std::max(0.0, v.offset));
        if (length < 0.1) continue;
        int above = 0;
        for (std::size_t i = 0; i < project_.tracks.size(); ++i)
            if (QString::fromStdString(project_.tracks[i].id) == screenTrack) above = static_cast<int>(i) + 1;
        above += placedCount;
        const QVariant media = run(QStringLiteral("media.add"), {{QStringLiteral("path"), out},
                                                                 {QStringLiteral("duration"), probe.seconds},
                                                                 {QStringLiteral("video"), true},
                                                                 {QStringLiteral("audio"), false}});
        const QVariant track = media.isValid() ? run(QStringLiteral("track.add"), {{QStringLiteral("kind"), QStringLiteral("video")},
                                                                                   {QStringLiteral("name"), v.title.empty() ? tr("Webcam") : QString::fromStdString(v.title)},
                                                                                   {QStringLiteral("at"), above}})
                                               : QVariant();
        const QString clip = track.isValid() ? run(QStringLiteral("clip.add"), {{QStringLiteral("track"), track.toMap().value(QStringLiteral("id"))},
                                                                               {QStringLiteral("media"), media.toMap().value(QStringLiteral("id"))},
                                                                               {QStringLiteral("start"), clipStart},
                                                                               {QStringLiteral("in"), inPoint},
                                                                               {QStringLiteral("duration"), length}})
                                                   .toMap()
                                                   .value(QStringLiteral("id"))
                                                   .toString()
                                             : QString();
        if (clip.isEmpty()) continue;
        added << clip;
        const int slot = placedCount++;
        // Picture in picture: 28% of the width, 40 px in from the bottom right corner, rounded and upright; a
        // second webcam to its left, and so on. A track above the first starts in a corner of its own
        // (render::placeTrack); one keyframe moves it from there.
        std::size_t index = 0;
        const QString trackId = track.toMap().value(QStringLiteral("id")).toString();
        for (std::size_t i = 0; i < project_.tracks.size(); ++i)
            if (QString::fromStdString(project_.tracks[i].id) == trackId) index = i;
        const render::Layer placed = render::placeTrack(index, QSizeF(core::kCanvasWidth, core::kCanvasHeight));
        const double scale = widthShare * core::kCanvasWidth / placed.rect.width();
        const double margin = 40;
        const double w = placed.rect.width() * scale;
        const double h = placed.rect.height() * scale;
        const int column = slot % perRow;
        const int row = slot / perRow;
        const QPointF centre(core::kCanvasWidth - margin - w / 2 - column * (w + margin / 2),
                             core::kCanvasHeight - margin - h / 2 - row * (h + margin / 2));
        run(QStringLiteral("clip.set-shape"), {{QStringLiteral("clip"), clip}, {QStringLiteral("shape"), QStringLiteral("rounded")}});
        run(QStringLiteral("clip.set-keyframe"), {{QStringLiteral("clip"), clip},
                                                  {QStringLiteral("at"), clipStart},
                                                  {QStringLiteral("x"), std::round(centre.x() - placed.rect.center().x())},
                                                  {QStringLiteral("y"), std::round(centre.y() - placed.rect.center().y())},
                                                  {QStringLiteral("scale"), scale},
                                                  {QStringLiteral("rotation"), -placed.rotationDeg}});
    }
    return added;
}

bool ProjectController::hasMedia(const QString& path) const
{
    const QString abs = QFileInfo(path).absoluteFilePath();
    for (const auto& m : project_.media)
        if (QString::fromStdString(m.path) == abs) return true;
    return false;
}

bool ProjectController::addUrls(const QList<QUrl>& urls)
{
    QStringList paths;
    for (const QUrl& u : urls) paths << (u.isLocalFile() ? u.toLocalFile() : u.toString());
    return addFiles(paths);
}

bool ProjectController::splitAt(double at)
{
    const auto t = static_cast<core::Micros>(std::llround(at * 1e6));
    std::vector<std::string> under;
    for (const auto& track : project_.tracks)
        for (const auto& c : track.clips)
            if (t - c.start >= core::kMinClip && c.end() - t >= core::kMinClip) under.push_back(c.id);
    if (under.empty()) {
        setError(tr("No clip runs under the playhead."));
        return false;
    }
    bool ok = true;
    bus_.beginGroup("Split at playhead");
    for (const auto& id : under) {
        ok = run(QStringLiteral("clip.split"), {{QStringLiteral("clip"), QString::fromStdString(id)}, {QStringLiteral("at"), at}}).isValid() && ok;
    }
    bus_.endGroup();
    return ok;
}

void ProjectController::newProject()
{
    project_ = core::Project{};
    bus_.clearHistory();
    modified_ = false;
    filePath_.clear();
    restartJournal();
    setError({});
    forgetLists();
    emit changed();
}

// Runs the next queued clip's transcription; after the last (or a cancel), adds every caption found as one
// undo step.
void ProjectController::startNextTranscription()
{
    if (transcribeCancelled_ || transcribeNext_ >= transcribeJobs_.size()) {
        const bool cancelled = transcribeCancelled_;
        transcribeJobs_.clear();
        transcribeNext_ = 0;
        lastTranscription_["running"] = false;
        lastTranscription_["cancelled"] = cancelled;
        if (transcribed_.empty()) {
            lastTranscription_["added"] = 0;
            if (!lastTranscription_.contains("error")) setError(cancelled ? QString() : tr("No speech found"));
        } else {
            const QVariant added = run(QStringLiteral("captions.import"), {{QStringLiteral("captions"), toVariant(transcribed_)}});
            const QVariantMap m2 = added.toMap();
            lastTranscription_["added"] = m2.value(QStringLiteral("added")).toInt();
            lastTranscription_["skipped"] = m2.value(QStringLiteral("skipped")).toInt();
        }
        transcribed_ = core::Json::array();
        emit transcribeChanged();
        return;
    }
    const TranscribeJob job = transcribeJobs_[transcribeNext_];
    const bool started = transcription_.start(job.path, job.in, job.duration, job.start, transcribeOptions_, [this](const Transcription::Result& r) {
        if (!r.error.isEmpty()) {
            lastTranscription_["error"] = r.error.toStdString();
            setError(tr("Transcription failed: %1").arg(r.error));
            transcribeCancelled_ = true;
        }
        // Each word keeps its time, for cutting single words out.
        for (const core::Caption& c : r.captions) {
            core::Json words = core::Json::array();
            for (const core::CaptionWord& w : c.words) words.push_back({{"start", seconds(w.start)}, {"end", seconds(w.end)}, {"text", w.text}});
            transcribed_.push_back({{"start", seconds(c.start)}, {"end", seconds(c.end)}, {"text", c.text}, {"words", words}});
        }
        if (r.cancelled) transcribeCancelled_ = true;
        ++transcribeNext_;
        QMetaObject::invokeMethod(this, &ProjectController::startNextTranscription, Qt::QueuedConnection);
    });
    if (!started) {
        transcribeCancelled_ = true;
        QMetaObject::invokeMethod(this, &ProjectController::startNextTranscription, Qt::QueuedConnection);
    }
    emit transcribeChanged();
}

QVariantList ProjectController::history() const
{
    QVariantList out;
    for (auto it = project_.history.rbegin(); it != project_.history.rend(); ++it) {
        out.push_back(QVariantMap{{QStringLiteral("at"), QString::fromStdString(it->value("at", std::string()))},
                                  {QStringLiteral("kind"), QString::fromStdString(it->value("kind", std::string("do")))},
                                  {QStringLiteral("label"), QString::fromStdString(it->value("label", std::string()))},
                                  {QStringLiteral("agent"), it->value("agent", false)},
                                  {QStringLiteral("agentName"), QString::fromStdString(it->value("agentName", std::string()))}});
    }
    return out;
}

QVariantList ProjectController::steps() const
{
    QVariantList out;
    for (const core::Json& st : bus_.steps()) {
        out.push_back(QVariantMap{{QStringLiteral("label"), QString::fromStdString(shortStepLabel(st.value("label", std::string())))},
                                  {QStringLiteral("at"), static_cast<double>(st.value("at", std::int64_t{0}))},
                                  {QStringLiteral("agent"), st.value("agent", false)},
                                  {QStringLiteral("done"), st.value("done", false)}});
    }
    return out;
}

void ProjectController::jumpTo(int kept)
{
    if (kept < 0) return;
    try {
        bus_.jumpTo(static_cast<std::size_t>(kept));
        setError({});
    } catch (const std::exception& e) {
        setError(QString::fromUtf8(e.what()));
    }
    emit historyChanged();
}

int ProjectController::commitUndos()
{
    int n = 0;
    try {
        n = static_cast<int>(bus_.commitUndos());
        setError({});
    } catch (const std::exception& e) {
        setError(QString::fromUtf8(e.what()));
    }
    emit historyChanged();
    return n;
}

bool ProjectController::save(const QString& path)
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        setError(tr("Could not write %1: %2").arg(path, f.errorString()));
        return false;
    }
    core::Json json = project_.toJson();
    addRelativePaths(json, path);
    const std::string text = json.dump(2) + "\n";
    f.write(text.data(), static_cast<qint64>(text.size()));
    if (!f.commit()) {
        setError(tr("Could not write %1: %2").arg(path, f.errorString()));
        return false;
    }
    modified_ = false;
    filePath_ = path;
    rememberRecent(path);
    restartJournal();
    setError({});
    forgetLists();
    emit changed();
    return true;
}

bool ProjectController::load(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        setError(tr("Could not open %1: %2").arg(path, f.errorString()));
        return false;
    }
    int relinked = 0;
    try {
        core::Json json = core::Json::parse(f.readAll().toStdString());
        relinked = resolveRelativePaths(json, path);
        core::Project loaded = core::Project::fromJson(json);
        // Projects from before mouse tracks: each recording's mouse actions move to a track of their own.
        core::addMissingMouseClips(loaded);
        project_ = std::move(loaded);
    } catch (const std::exception& e) {
        setError(tr("%1 is not a project CanAwesome can open: %2").arg(QFileInfo(path).fileName(), QString::fromUtf8(e.what())));
        return false;
    }
    bus_.clearHistory();
    // Media found next to the project instead of at its saved path: the project changed, so it asks to be saved.
    modified_ = relinked > 0;
    filePath_ = path;
    rememberRecent(path);
    restartJournal();
    setError({});
    forgetLists();
    emit changed();
    return true;
}

namespace {
constexpr int kRecentProjects = 8;
}

QStringList ProjectController::recentProjects() const
{
    QStringList out;
    for (const QString& p : QSettings().value(QStringLiteral("recent/projects")).toStringList())
        if (QFileInfo::exists(p)) out << p;
    return out;
}

void ProjectController::rememberRecent(const QString& path)
{
    const QString p = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    QSettings settings;
    QStringList list = settings.value(QStringLiteral("recent/projects")).toStringList();
    list.removeIf([&p](const QString& q) { return q.compare(p, Qt::CaseInsensitive) == 0; });
    list.prepend(p);
    while (list.size() > kRecentProjects) list.removeLast();
    settings.setValue(QStringLiteral("recent/projects"), list);
}

} // namespace canawesome::app
