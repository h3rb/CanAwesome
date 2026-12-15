// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AgentMedia.hpp"

#include "ExportController.hpp"

#include "canawesome/core/Filters.hpp"
#include "canawesome/core/Look.hpp"
#include "canawesome/core/Zoom.hpp"
#include "canawesome/render/Exporter.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace canawesome::app {

namespace {

using core::CommandError;
using core::Json;

// What can be asked of every method: which part of the picture, and where the result goes.
constexpr const char* kSourceProps = R"j(
    "tracks":{"type":"array","items":{"type":"string"},"description":"only these tracks (ids from project.get), as recorded"},
    "clip":{"type":"string","description":"only this clip, as recorded"},
    "inline":{"type":"boolean","description":"send the file's bytes as base64 (MCP: as image or audio content)"},
    "save":{"type":"string","description":"also keep the result at this path (a folder for look.frames)"})j";

Json schema(const std::string& props, const std::string& required)
{
    return Json::parse(R"j({"type":"object","properties":{)j" + props + "," + kSourceProps + R"j(},"required":[)j" + required +
                       R"j(],"additionalProperties":false})j");
}

struct Spec {
    const char* name;
    const char* summary;
    Json params;
};

const std::vector<Spec>& specs()
{
    static const std::vector<Spec> all = {
        {"look.frame",
         "See one moment of the timeline: the frame as an export would show it (PNG or JPEG), or only some tracks or one clip",
         schema(R"j("at":{"type":"number","minimum":0,"description":"seconds"},
                   "width":{"type":"integer","minimum":16,"maximum":3840,"default":960},
                   "height":{"type":"integer","minimum":16,"maximum":2160,"description":"default: the canvas's shape"},
                   "format":{"enum":["png","jpg"],"default":"png"})j",
                R"j("at")j")},
        {"look.frames",
         "See a stretch of the timeline frame by frame: `count` frames spread evenly from `from` to `to`, starting at `from`",
         schema(R"j("from":{"type":"number","minimum":0},"to":{"type":"number","minimum":0},
                   "count":{"type":"integer","minimum":1,"maximum":32,"default":8},
                   "width":{"type":"integer","minimum":16,"maximum":3840,"default":640},
                   "height":{"type":"integer","minimum":16,"maximum":2160},
                   "format":{"enum":["png","jpg"],"default":"jpg"})j",
                R"j("from","to")j")},
        {"listen.audio",
         "Hear a stretch of the timeline: the mix an export would make (or only some tracks or one clip) as a WAV, "
         "16 kHz mono for speech (the default) or 48 kHz stereo (full), at most 600 seconds",
         schema(R"j("from":{"type":"number","minimum":0},"to":{"type":"number","minimum":0},
                   "quality":{"enum":["speech","full"],"default":"speech"})j",
                R"j("from","to")j")},
        {"look.video",
         "Render a stretch of the timeline (or only some tracks or one clip) to an MP4 file, at most 600 seconds; "
         "it is kept and its path returned (inline: false by default)",
         schema(R"j("from":{"type":"number","minimum":0},"to":{"type":"number","minimum":0},
                   "width":{"type":"integer","minimum":16,"maximum":3840,"default":1280},
                   "height":{"type":"integer","minimum":16,"maximum":2160},
                   "fps":{"type":"integer","minimum":1,"maximum":60,"default":30},
                   "audio":{"type":"boolean","default":true})j",
                R"j("from","to")j")},
    };
    return all;
}

// The 48 kHz stereo mix as 16 kHz mono: both channels averaged, then three samples to one, averaged (a box
// filter, plenty for speech). Rewrites `path` in place.
void toSpeech(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error("cannot read the rendered sound");
    const QByteArray wav = f.readAll();
    f.close();
    const qsizetype data = wav.indexOf("data");
    if (wav.size() < 44 || !wav.startsWith("RIFF") || data < 0 || data + 8 > wav.size()) throw std::runtime_error("the rendered sound is not a WAV file");
    const auto* pcm = reinterpret_cast<const qint16*>(wav.constData() + data + 8);
    const qsizetype frames = (wav.size() - data - 8) / 4; // 2 channels of 16 bits
    std::vector<qint16> out;
    out.reserve(static_cast<std::size_t>(frames / 3 + 1));
    for (qsizetype i = 0; i + 2 < frames; i += 3) {
        int sum = 0;
        for (qsizetype k = 0; k < 3; ++k) sum += pcm[(i + k) * 2] + pcm[(i + k) * 2 + 1];
        out.push_back(static_cast<qint16>(std::clamp(sum / 6, -32768, 32767)));
    }
    const auto le = [](QByteArray& b, quint32 v, int bytes) {
        for (int i = 0; i < bytes; ++i) b.append(static_cast<char>((v >> (8 * i)) & 0xff));
    };
    const quint32 bytes = static_cast<quint32>(out.size() * 2);
    QByteArray o;
    o.reserve(static_cast<qsizetype>(44 + bytes));
    o.append("RIFF");
    le(o, 36 + bytes, 4);
    o.append("WAVEfmt ");
    le(o, 16, 4);
    le(o, 1, 2);     // PCM
    le(o, 1, 2);     // mono
    le(o, 16000, 4); // rate
    le(o, 32000, 4); // bytes a second
    le(o, 2, 2);
    le(o, 16, 2);
    o.append("data");
    le(o, bytes, 4);
    o.append(reinterpret_cast<const char*>(out.data()), static_cast<qsizetype>(bytes));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(o) != o.size()) throw std::runtime_error("cannot write the sound");
}

// One file to render.
struct Render {
    render::ExportOptions options;
    Json entry; // its media entry (kind, mimeType, at ...), filled in with data or path when done
    QString keep; // where to keep it; empty: only inline, removed afterwards
};

} // namespace

AgentMedia::AgentMedia(QObject* parent) : QObject(parent)
{
    pool_.setMaxThreadCount(1);
}

AgentMedia::~AgentMedia()
{
    pool_.clear();
    pool_.waitForDone();
}

bool AgentMedia::handles(const std::string& method)
{
    return std::any_of(specs().begin(), specs().end(), [&](const Spec& s) { return method == s.name; });
}

Json AgentMedia::describe()
{
    Json out = Json::array();
    for (const auto& s : specs()) out.push_back({{"name", s.name}, {"summary", s.summary}, {"params", s.params}, {"undoable", false}});
    return out;
}

QString AgentMedia::scratch()
{
    if (!dir_) dir_ = std::make_unique<QTemporaryDir>(QDir::temp().filePath(QStringLiteral("canawesome-agent-XXXXXX")));
    return dir_->isValid() ? dir_->path() : QDir::tempPath();
}

void AgentMedia::run(const std::string& method, Json params, const core::Project& project, Done done)
{
    const auto it = std::find_if(specs().begin(), specs().end(), [&](const Spec& s) { return method == s.name; });
    if (it == specs().end()) throw CommandError(CommandError::Code::UnknownCommand, "unknown command: " + method);
    if (const auto problem = core::validate(it->params, params)) throw CommandError(CommandError::Code::InvalidParams, *problem);
    const auto invalid = [](const std::string& why) { return CommandError(CommandError::Code::InvalidParams, why); };

    // Which part of the picture: everything, some tracks, or one clip. The rest is hidden and muted, so the
    // timeline keeps its length and every clip its place.
    core::Project solo = project;
    const bool whole = !params.contains("tracks") && !params.contains("clip");
    if (!whole) {
        std::vector<std::string> keep;
        if (params.contains("tracks")) {
            for (const auto& t : params["tracks"]) keep.push_back(t.get<std::string>());
        }
        std::string clip = params.value("clip", std::string());
        bool found = clip.empty();
        for (auto& t : solo.tracks) {
            if (!clip.empty()) {
                const auto c = std::find_if(t.clips.begin(), t.clips.end(), [&](const core::Clip& x) { return x.id == clip; });
                if (c != t.clips.end()) {
                    found = true;
                    const core::Clip only = *c;
                    t.clips = {only};
                    keep.push_back(t.id);
                }
            }
        }
        if (!found) throw invalid("no clip " + clip);
        for (const auto& id : keep) {
            if (std::none_of(solo.tracks.begin(), solo.tracks.end(), [&](const core::Track& t) { return t.id == id; }))
                throw invalid("no track " + id);
        }
        for (auto& t : solo.tracks) {
            if (std::find(keep.begin(), keep.end(), t.id) != keep.end()) continue;
            t.hidden = true;
            t.muted = true;
        }
    }
    std::vector<render::ExportClip> clips = ExportController::clipsOf(solo);
    if (clips.empty()) throw CommandError(CommandError::Code::Failed, "nothing to see or hear: the timeline is empty");
    const double end = static_cast<double>(project.duration()) / 1e6;

    render::ExportOptions base;
    base.pluginsDir = ExportController::pluginsDir().toStdString();
    base.userPluginsDir = ExportController::userPluginsDir().toStdString();
    base.trackKinds = core::trackKinds(solo);
    if (whole) {
        base.zooms = core::zoomRegions(solo);
        base.look = core::lookOf(solo.look);
    }
    base.audio = false;
    const int canvasW = std::max(1, project.canvas.width);
    const int canvasH = std::max(1, project.canvas.height);
    base.width = params.value("width", 960);
    base.height = params.contains("height") ? params["height"].get<int>()
                                            : std::max(16, static_cast<int>(std::lround(base.width * static_cast<double>(canvasH) / canvasW / 2.0)) * 2);
    base.width -= base.width % 2; // encoders want even sizes
    base.height -= base.height % 2;

    const bool kept = params.contains("save");
    const QString save = kept ? QFileInfo(QString::fromStdString(params["save"].get<std::string>())).absoluteFilePath() : QString();
    const int n = ++serial_;
    const auto name = [&](const QString& stem, const QString& ext) {
        return QDir(scratch()).filePath(QStringLiteral("%1-%2.%3").arg(stem).arg(n).arg(ext));
    };
    // The file for a single result: `save` itself when it names a file of that kind, else inside it.
    const auto target = [&](const QString& stem, const QString& ext) {
        if (!kept) return name(stem, ext);
        if (save.endsWith(QLatin1Char('.') + ext, Qt::CaseInsensitive) || (ext == QLatin1String("jpg") && save.endsWith(QStringLiteral(".jpeg"), Qt::CaseInsensitive)))
            return save;
        return QDir(save).filePath(QStringLiteral("%1-%2.%3").arg(stem).arg(n).arg(ext));
    };
    const auto ns = [](double s) { return static_cast<std::int64_t>(std::llround(s * 1e9)); };

    std::vector<Render> renders;
    Json result = Json::object();
    bool inlineData = params.value("inline", true);
    bool speech = false;
    if (method == "look.frame" || method == "look.frames") {
        const QString ext = QString::fromStdString(params.value("format", std::string(method == "look.frame" ? "png" : "jpg")));
        const char* mime = ext == QLatin1String("png") ? "image/png" : "image/jpeg";
        std::vector<double> times;
        if (method == "look.frame") {
            times.push_back(params["at"].get<double>());
            result["at"] = times.front();
        } else {
            const double from = params["from"].get<double>();
            const double to = params["to"].get<double>();
            if (to <= from) throw invalid("to must be after from");
            const int count = params.value("count", 8);
            for (int i = 0; i < count; ++i) times.push_back(from + (to - from) * i / count);
            result["from"] = from;
            result["to"] = to;
            result["count"] = count;
        }
        for (std::size_t i = 0; i < times.size(); ++i) {
            if (times[i] >= end) throw invalid("past the end of the timeline (" + std::to_string(end) + " s)");
            Render r;
            r.options = base;
            r.options.fromNs = ns(times[i]);
            const QString stem = method == "look.frame" ? QStringLiteral("frame") : QStringLiteral("frame%1").arg(i + 1, 2, 10, QLatin1Char('0'));
            r.options.path = (method == "look.frame" ? target(stem, ext)
                              : kept             ? QDir(save).filePath(QStringLiteral("%1-%2.%3").arg(stem).arg(n).arg(ext))
                                                 : name(stem, ext))
                                 .toStdString();
            if (kept) r.keep = QString::fromStdString(r.options.path);
            r.entry = {{"kind", "image"}, {"mimeType", mime}, {"at", times[i]}, {"width", base.width}, {"height", base.height}};
            renders.push_back(std::move(r));
        }
    } else {
        const double from = params["from"].get<double>();
        const double to = std::min(params["to"].get<double>(), end);
        if (from >= end) throw invalid("past the end of the timeline (" + std::to_string(end) + " s)");
        if (to <= from) throw invalid("to must be after from");
        if (to - from > kMaxSeconds) throw invalid("at most 600 seconds at a time");
        result["from"] = from;
        result["to"] = to;
        Render r;
        r.options = base;
        r.options.fromNs = ns(from);
        r.options.toNs = ns(to);
        if (method == "listen.audio") {
            speech = params.value("quality", std::string("speech")) == "speech";
            r.options.audio = true;
            r.options.path = target(QStringLiteral("sound"), QStringLiteral("wav")).toStdString();
            r.entry = {{"kind", "audio"}, {"mimeType", "audio/wav"}, {"seconds", to - from}, {"rate", speech ? 16000 : 48000},
                       {"channels", speech ? 1 : 2}};
            result["quality"] = speech ? "speech" : "full";
        } else {
            if (!params.contains("inline")) inlineData = false;
            r.options.audio = params.value("audio", true);
            r.options.fps = params.value("fps", 30);
            r.options.path = target(QStringLiteral("video"), QStringLiteral("mp4")).toStdString();
            r.entry = {{"kind", "video"}, {"mimeType", "video/mp4"}, {"seconds", to - from}, {"width", base.width}, {"height", base.height}};
            if (!inlineData) r.keep = QString::fromStdString(r.options.path); // a video is kept unless sent
        }
        if (kept) r.keep = QString::fromStdString(r.options.path);
        renders.push_back(std::move(r));
    }
    if (kept) {
        const QString folder = method == "look.frames" ? save : QFileInfo(QString::fromStdString(renders.front().options.path)).absolutePath();
        if (!QDir().mkpath(folder)) throw CommandError(CommandError::Code::Failed, "cannot create " + folder.toStdString());
    }
    // Neither sent nor saved: keep it in the scratch folder and say where.
    if (!inlineData) {
        for (auto& r : renders) {
            if (r.keep.isEmpty()) r.keep = QString::fromStdString(r.options.path);
        }
    }

    QPointer<AgentMedia> self(this);
    pool_.start([self, clips = std::move(clips), renders = std::move(renders), result = std::move(result), inlineData, speech,
                 done = std::move(done)]() mutable {
        QString error;
        Json media = Json::array();
        try {
            for (auto& r : renders) {
                render::exportTimeline(clips, r.options);
                const QString path = QString::fromStdString(r.options.path);
                if (speech) toSpeech(path);
                QFile f(path);
                if (inlineData) {
                    if (f.size() > kMaxInlineBytes) {
                        r.entry["note"] = "too large to send inline; kept as a file";
                        if (r.keep.isEmpty()) r.keep = path;
                    } else if (f.open(QIODevice::ReadOnly)) {
                        r.entry["data"] = f.readAll().toBase64().toStdString();
                        f.close();
                    }
                }
                r.entry["bytes"] = static_cast<std::int64_t>(QFileInfo(path).size());
                if (r.keep.isEmpty()) {
                    QFile::remove(path);
                } else {
                    r.entry["path"] = QDir::toNativeSeparators(r.keep).toStdString();
                }
                media.push_back(std::move(r.entry));
            }
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        result["media"] = std::move(media);
        QMetaObject::invokeMethod(
            qApp,
            [self, result = std::move(result), error, done = std::move(done)]() mutable {
                if (self == nullptr) return;
                if (!error.isEmpty()) {
                    done(Json(), error);
                } else {
                    done(std::move(result), QString());
                }
            },
            Qt::QueuedConnection);
    });
}

} // namespace canawesome::app
