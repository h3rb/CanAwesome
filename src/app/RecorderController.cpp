// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "RecorderController.hpp"

#include "ProjectController.hpp"

#include "canawesome/capture/Audio.hpp"
#include "canawesome/capture/Camera.hpp"
#include "canawesome/capture/Capture.hpp"
#include "canawesome/recorder/Session.hpp"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <exception>

namespace canawesome::app {

namespace cap = canawesome::capture;

RecorderController::RecorderController(QObject* parent) : QObject(parent)
{
    QSettings settings;
    const QString videos = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    outputFolder_ = settings.value(QStringLiteral("recorder/folder"), QDir(videos).filePath(QStringLiteral("CanAwesome"))).toString();
    timer_.setInterval(100); // the source buttons' level meters move with it
    connect(&timer_, &QTimer::timeout, this, &RecorderController::poll);
    refresh();
}

RecorderController::~RecorderController()
{
    if (stopper_.joinable()) stopper_.join();
    if (replaySaver_.joinable()) replaySaver_.join();
    if (session_) session_->stop();
}

void RecorderController::setOutputFolder(const QString& folder)
{
    QString f = folder;
    if (f.startsWith(QStringLiteral("file:"))) f = QUrl(f).toLocalFile();
    f = QDir::fromNativeSeparators(f); // the page shows C:\... on Windows; keep one spelling
    if (f == outputFolder_ || f.isEmpty()) return;
    outputFolder_ = f;
    QSettings().setValue(QStringLiteral("recorder/folder"), f);
    emit outputFolderChanged();
    scanUnfinished();
}

void RecorderController::refresh()
{
    displays_.clear();
    windows_.clear();
    microphones_.clear();
    cameras_.clear();
    try {
        // Only displays that show something: one still connected but switched off is no place to record.
        for (const auto& d : cap::listDisplays(true)) {
            if (!d.active) continue;
            displays_.append(QVariantMap{
                {QStringLiteral("index"), d.index},
                {QStringLiteral("name"), QString::fromStdString(d.name)},
                {QStringLiteral("x"), d.bounds.x},
                {QStringLiteral("y"), d.bounds.y},
                {QStringLiteral("width"), d.bounds.width},
                {QStringLiteral("height"), d.bounds.height},
                {QStringLiteral("refreshHz"), d.refreshHz},
                {QStringLiteral("label"), QStringLiteral("Display %1: %2×%3, %4 Hz%5")
                                              .arg(d.index + 1)
                                              .arg(d.bounds.width)
                                              .arg(d.bounds.height)
                                              .arg(qRound(d.refreshHz))
                                              .arg(d.primary ? tr(", main") : QString())},
            });
        }
        for (const auto& w : cap::listWindows()) {
            windows_.append(QVariantMap{{QStringLiteral("handle"), QString::number(w.nativeHandle)},
                                        {QStringLiteral("label"), QString::fromStdString(w.title)}});
        }
        for (const auto& a : cap::listAudioDevices()) {
            if (a.system || a.id.rfind("default-", 0) == 0) continue;
            microphones_.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(a.id)},
                                            {QStringLiteral("label"), QString::fromStdString(a.name)},
                                            {QStringLiteral("isDefault"), a.isDefault}});
        }
        // Two webcams of one model share a name: number the second so the page can tell them apart.
        QStringList labels;
        for (const auto& c : cap::listCameras()) {
            const QString name = QString::fromStdString(c.name);
            QString label = name;
            for (int n = 2; labels.contains(label); ++n) label = QStringLiteral("%1 (%2)").arg(name).arg(n);
            labels.append(label);
            cameras_.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(c.id)}, {QStringLiteral("label"), label}});
        }
    } catch (const std::exception& e) {
        setMessage(tr("Could not list devices: %1").arg(QString::fromUtf8(e.what())));
    }
    emit devicesChanged();
    scanUnfinished();
}

bool RecorderController::start(const QVariantMap& config)
{
    if (recording_ || saving_) return false;
    if (stopper_.joinable()) stopper_.join();
    if (replaySaver_.joinable()) replaySaver_.join();
    QDir().mkpath(outputFolder_);
    const QString format = config.value(QStringLiteral("format"), QStringLiteral("mkv")).toString();
    const double replaySeconds = config.value(QStringLiteral("replay"), 0.0).toDouble();
    // Instant replay writes nothing to this path; it only names the container.
    const QString name = replaySeconds > 0 ? QStringLiteral("Replay buffer.%1").arg(format)
                                           : QStringLiteral("Recording %1.%2")
                                                 .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH-mm-ss")), format);
    const QString path = QDir(outputFolder_).filePath(name);

    recorder::SessionOptions o;
    o.path = QDir::toNativeSeparators(path).toStdString();
    const QString target = config.value(QStringLiteral("target"), QStringLiteral("display")).toString();
    o.screen = target != QStringLiteral("none");
    o.target = target == QStringLiteral("window")   ? cap::TargetKind::Window
               : target == QStringLiteral("region") ? cap::TargetKind::Desktop
                                                    : cap::TargetKind::Display;
    o.display = config.value(QStringLiteral("display"), 0).toInt();
    o.window = static_cast<std::uintptr_t>(config.value(QStringLiteral("window")).toString().toULongLong());
    o.fps = config.value(QStringLiteral("fps"), 60).toInt();
    const QVariantList region = config.value(QStringLiteral("region")).toList();
    if (region.size() == 4) {
        o.region = {region[0].toInt(), region[1].toInt(), region[2].toInt(), region[3].toInt()};
    }
    for (const QVariant& m : config.value(QStringLiteral("microphones")).toList()) o.mics.push_back(m.toString().toStdString());
    o.systemAudio = config.value(QStringLiteral("systemAudio")).toBool();
    QStringList cameras = config.value(QStringLiteral("cameras")).toStringList();
    const QString camera = config.value(QStringLiteral("camera")).toString();
    if (!camera.isEmpty() && !cameras.contains(camera)) cameras.prepend(camera);
    for (const QString& id : cameras) {
        recorder::WebcamOptions w;
        w.id = id.toStdString();
        o.webcams.push_back(w);
    }
    o.replaySeconds = replaySeconds;

    auto session = std::make_unique<recorder::Session>();
    try {
        session->start(o);
    } catch (const std::exception& e) {
        setMessage(tr("Could not start recording: %1").arg(QString::fromUtf8(e.what())));
        return false;
    }
    session_ = std::move(session);
    warnings_.clear();
    for (const std::string& w : session_->status().warnings) warnings_.append(tr("Left out %1").arg(QString::fromStdString(w)));
    replay_ = replaySeconds > 0;
    replayFormat_ = format;
    replayLength_ = replaySeconds;
    replaysSaved_ = 0;
    lastReplayAt_ = 0;
    replayReadyAt_ = 0;
    lastReplayTrigger_.clear();
    emit replaySavingChanged();
    paused_ = false;
    if (!replay_) {
        lastFile_ = path;
        emit lastFileChanged();
    }
    markers_.clear();
    emit markersChanged();
    recording_ = true;
    emit recordingChanged();
    recordingMessage_ = replay_ ? tr("Instant replay: the last %1 s are kept in memory until you save them").arg(replaySeconds)
                                : tr("Recording to %1").arg(QDir::toNativeSeparators(path));
    setMessage(withWarnings(recordingMessage_));
    timer_.start();
    poll();
    return true;
}

// "Replay <date time>.<format>" in the output folder, with " 2", " 3"... when saves come within a second.
static QString newReplayPath(const QString& folder, const QString& format)
{
    QDir().mkpath(folder);
    const QString stem = QStringLiteral("Replay %1").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH-mm-ss")));
    QString path = QDir(folder).filePath(QStringLiteral("%1.%2").arg(stem, format));
    for (int n = 2; QFileInfo::exists(path); ++n) path = QDir(folder).filePath(QStringLiteral("%1 %2.%3").arg(stem).arg(n).arg(format));
    return path;
}

void RecorderController::stop()
{
    if (!recording_ || saving_) return;
    timer_.stop();
    poll();
    saving_ = true;
    emit recordingChanged();
    // An instant replay that saved nothing would otherwise throw its whole run away on Stop, which is easy to
    // do by accident when Instant Replay Mode was left ticked from an earlier run: keep its last stretch.
    stopReplayPath_.clear();
    stopReplaySeconds_ = 0;
    stopReplayError_.clear();
    if (replay_ && replaysSaved_ == 0 && !savingReplay_) stopReplayPath_ = newReplayPath(outputFolder_, replayFormat_);
    setMessage(!stopReplayPath_.isEmpty() ? tr("Saving the last %1 s to %2…").arg(qRound(replayLength_)).arg(QDir::toNativeSeparators(stopReplayPath_))
               : replay_                  ? tr("Stopping instant replay…")
                                          : tr("Saving %1…").arg(QDir::toNativeSeparators(lastFile_)));
    // Draining the encoders takes up to a second or so; the window keeps drawing meanwhile.
    recorder::Session* session = session_.get();
    // A replay still being saved is joined first, so the session is not stopped under it.
    if (replaySaver_.joinable()) replaySaver_.join();
    const QString replayPath = stopReplayPath_;
    stopper_ = std::thread([this, session, replayPath] {
        if (!replayPath.isEmpty()) {
            try {
                stopReplaySeconds_ = session->saveReplay(QDir::toNativeSeparators(replayPath).toStdString());
            } catch (const std::exception& e) {
                stopReplayError_ = QString::fromUtf8(e.what());
            }
        }
        session->stop();
        QMetaObject::invokeMethod(this, &RecorderController::finishStop, Qt::QueuedConnection);
    });
}

void RecorderController::finishStop()
{
    if (stopper_.joinable()) stopper_.join();
    poll(); // final counts, after the encoders drained
    saving_ = false;
    recording_ = false;
    const bool failed = session_ && !session_->status().error.empty();
    const bool wasReplay = replay_;
    replay_ = false;
    if (wasReplay) {
        const QString kept = stopReplayPath_;
        stopReplayPath_.clear();
        if (!kept.isEmpty() && stopReplayError_.isEmpty() && stopReplaySeconds_ > 0) {
            lastFile_ = kept;
            emit lastFileChanged();
            ++replaysSaved_;
            lastReplayAt_ = QDateTime::currentMSecsSinceEpoch();
            lastReplayTrigger_ = QStringLiteral("stop");
            emit replaySavingChanged();
            setMessage(tr("Instant replay stopped; kept the last %1 s in %2").arg(stopReplaySeconds_, 0, 'f', 1).arg(QDir::toNativeSeparators(kept)));
            emit recordingChanged();
            emit recordingFinished(kept);
            return;
        }
        if (!kept.isEmpty() && !stopReplayError_.isEmpty())
            setMessage(tr("Instant replay stopped; could not keep its last stretch: %1").arg(stopReplayError_));
        else if (!failed && !savingReplay_)
            setMessage(tr("Instant replay stopped"));
        emit recordingChanged();
        return;
    }
    if (!failed) setMessage(withWarnings(tr("Saved %1 (%2 s)").arg(QDir::toNativeSeparators(lastFile_)).arg(seconds_, 0, 'f', 1)));
    emit recordingChanged();
    if (!failed && !lastFile_.isEmpty()) emit recordingFinished(lastFile_);
}

void RecorderController::setReplayDelay(double seconds)
{
    seconds = std::clamp(seconds, 0.0, 3600.0);
    if (seconds == replayDelay_) return;
    replayDelay_ = seconds;
    emit replayDelayChanged();
}

bool RecorderController::saveReplay(const QString& trigger)
{
    if (!recording_ || saving_ || !replay_ || savingReplay_ || !session_) return false;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now < replayReadyAt_) {
        setMessage(tr("The next replay can be saved in %1 s").arg((replayReadyAt_ - now + 999) / 1000));
        return false;
    }
    replayReadyAt_ = now + qRound64(replayDelay_ * 1000);
    pendingTrigger_ = trigger.isEmpty() ? QStringLiteral("button") : trigger;
    if (replaySaver_.joinable()) replaySaver_.join();
    const QString path = newReplayPath(outputFolder_, replayFormat_);
    savingReplay_ = true;
    emit replaySavingChanged();
    setMessage(tr("Saving the replay to %1…").arg(QDir::toNativeSeparators(path)));
    recorder::Session* session = session_.get();
    replaySaver_ = std::thread([this, session, path] {
        double seconds = 0;
        QString error;
        try {
            seconds = session->saveReplay(QDir::toNativeSeparators(path).toStdString());
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        QMetaObject::invokeMethod(this, [this, path, seconds, error] { finishReplay(path, seconds, error); }, Qt::QueuedConnection);
    });
    return true;
}

void RecorderController::finishReplay(const QString& path, double seconds, const QString& error)
{
    if (replaySaver_.joinable()) replaySaver_.join();
    savingReplay_ = false;
    emit replaySavingChanged();
    if (!error.isEmpty()) {
        setMessage(tr("Could not save the replay: %1").arg(error));
        return;
    }
    lastFile_ = path;
    emit lastFileChanged();
    ++replaysSaved_;
    lastReplayAt_ = QDateTime::currentMSecsSinceEpoch();
    lastReplayTrigger_ = pendingTrigger_;
    emit replaySavingChanged();
    setMessage(tr("Saved the replay %1 (%2 s)").arg(QDir::toNativeSeparators(path)).arg(seconds, 0, 'f', 1));
    emit recordingFinished(path);
}

bool RecorderController::pause()
{
    if (!recording_ || saving_ || replay_ || paused_ || !session_) return false;
    session_->pause();
    poll();
    setMessage(withWarnings(tr("Paused: nothing is recorded until you go on")));
    return true;
}

bool RecorderController::resume()
{
    if (!recording_ || saving_ || !paused_ || !session_) return false;
    session_->resume();
    poll();
    setMessage(withWarnings(recordingMessage_));
    return true;
}

bool RecorderController::setTrackOn(int index, bool on)
{
    if (!recording_ || saving_ || !session_ || index < 0) return false;
    if (!session_->setTrackOn(static_cast<std::size_t>(index), on)) return false;
    poll();
    return true;
}

bool RecorderController::setTrackVolume(int index, double volume)
{
    if (!recording_ || saving_ || !session_ || index < 0) return false;
    if (!session_->setTrackVolume(static_cast<std::size_t>(index), volume)) return false;
    poll();
    return true;
}

double RecorderController::addMarker()
{
    if (!recording_ || saving_ || replay_ || !session_) return -1;
    const double at = session_->status().seconds;
    markers_.push_back(at);
    emit markersChanged();
    // Written whole after every marker, so a crash mid-recording keeps them with the repaired file.
    core::Json list = core::Json::array();
    for (std::size_t i = 0; i < markers_.size(); ++i) {
        list.push_back({{"at", markers_[i]}, {"label", tr("Marker %1").arg(i + 1).toStdString()}});
    }
    QSaveFile f(ProjectController::markersPathFor(lastFile_));
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QByteArray::fromStdString(core::Json{{"markers", list}}.dump(1)));
        f.commit();
    }
    setMessage(tr("Marker %1 at %2 s").arg(markers_.size()).arg(at, 0, 'f', 1));
    return at;
}

void RecorderController::setProject(ProjectController* project)
{
    if (project == project_) return;
    if (project_ != nullptr || project == nullptr) return; // commands are registered once, on the first project
    project_ = project;
    core::CommandBus& bus = project->bus();
    // record.* change no project state, so they are not undoable and leave the history alone.
    bus.add({"record.start", "Start recording",
             core::Json::parse(R"({"type":"object","properties":{
                 "target":{"enum":["display","window","region","none"],"default":"display",
                     "description":"region: record the region [x, y, w, h] in virtual-desktop pixels, on any display or across several"},
                 "display":{"type":"integer","minimum":0,"default":0},
                 "region":{"type":"array","items":{"type":"integer"},
                     "description":"target display or window: a crop inside it; target region: virtual-desktop pixels"},
                 "window":{"type":"string"},
                 "fps":{"type":"integer","minimum":1,"maximum":240,"default":60},
                 "microphones":{"type":"array","items":{"type":"string"}},
                 "systemAudio":{"type":"boolean","default":false},
                 "cameras":{"type":"array","items":{"type":"string"},
                     "description":"webcam ids, each on its own track; one that cannot start is left out and named in the message"},
                 "camera":{"type":"string","default":"","description":"one webcam id, the older form of cameras"},
                 "format":{"enum":["mkv","mp4"],"default":"mkv"},
                 "replay":{"type":"number","minimum":0,"maximum":600,"default":0}},
                 "additionalProperties":false})"),
             false},
            [this](const core::Json& params) {
                if (recording_ || saving_) throw std::runtime_error("already recording");
                const QVariantMap config =
                    QJsonDocument::fromJson(QByteArray::fromStdString(params.dump())).object().toVariantMap();
                if (!start(config)) throw std::runtime_error(message_.toStdString());
                core::CommandResult r;
                r.value = {{"recording", true}};
                return r;
            });
    bus.add({"record.stop", "Stop recording", core::Json::parse(R"({"type":"object","additionalProperties":false})"), false},
            [this](const core::Json&) {
                if (!recording_ || saving_) throw std::runtime_error("not recording");
                stop();
                core::CommandResult r;
                r.value = {{"saving", true}}; // record.status reports the file once it is closed
                return r;
            });
    bus.add({"record.marker", "Mark this moment of the recording; it goes on the timeline with the recording",
             core::Json::parse(R"({"type":"object","additionalProperties":false})"), false},
            [this](const core::Json&) {
                const double at = addMarker();
                if (at < 0) throw std::runtime_error("not recording");
                core::CommandResult r;
                r.value = {{"at", at}, {"markers", markers_.size()}};
                return r;
            });
    bus.add({"record.save-replay",
             "Instant replay (record.start with replay > 0): write the last seconds to a file of their own while "
             "recording goes on; record.status reports the file once it is written",
             core::Json::parse(R"({"type":"object","additionalProperties":false})"), false},
            [this](const core::Json&) {
                if (!replay_) throw std::runtime_error("not recording an instant replay");
                if (!saveReplay(QStringLiteral("command")))
                    throw std::runtime_error(savingReplay_ ? "a replay is still being saved"
                                                           : "too soon after the last replay (replayDelay seconds apart)");
                core::CommandResult r;
                r.value = {{"saving", true}};
                return r;
            });
    bus.add({"record.pause", "Hold the recording still; the file plays straight through the pause (not in instant replay)",
             core::Json::parse(R"({"type":"object","additionalProperties":false})"), false},
            [this](const core::Json&) {
                if (!pause()) throw std::runtime_error(paused_ ? "already paused" : "not recording, or recording an instant replay");
                core::CommandResult r;
                r.value = {{"paused", true}};
                return r;
            });
    bus.add({"record.resume", "Go on recording after record.pause", core::Json::parse(R"({"type":"object","additionalProperties":false})"), false},
            [this](const core::Json&) {
                if (!resume()) throw std::runtime_error("not paused");
                core::CommandResult r;
                r.value = {{"paused", false}};
                return r;
            });
    bus.add({"record.volume",
             "Turn one audio source up or down from now on (0 silent, 1 as captured, 2 twice as loud), by its "
             "place in record.status tracks",
             core::Json::parse(R"({"type":"object","properties":{
                 "index":{"type":"integer","minimum":0},
                 "volume":{"type":"number","minimum":0,"maximum":2}},
                 "required":["index","volume"],"additionalProperties":false})"),
             false},
            [this](const core::Json& params) {
                if (!setTrackVolume(params.at("index").get<int>(), params.at("volume").get<double>()))
                    throw std::runtime_error("not recording, or not an audio track");
                core::CommandResult r;
                r.value = {{"index", params.at("index")}, {"volume", params.at("volume")}};
                return r;
            });
    bus.add({"record.track",
             "Switch one source off (it records silence or black) or on again mid-recording, by its place in "
             "record.status tracks",
             core::Json::parse(R"({"type":"object","properties":{
                 "index":{"type":"integer","minimum":0},
                 "on":{"type":"boolean"}},
                 "required":["index","on"],"additionalProperties":false})"),
             false},
            [this](const core::Json& params) {
                if (!setTrackOn(params.at("index").get<int>(), params.at("on").get<bool>()))
                    throw std::runtime_error("not recording, or no such track");
                core::CommandResult r;
                r.value = {{"index", params.at("index")}, {"on", params.at("on")}};
                return r;
            });
    bus.add({"record.status", "Recording status", core::Json::parse(R"({"type":"object","additionalProperties":false})"), false},
            [this](const core::Json&) {
                core::Json warnings = core::Json::array();
                for (const QString& w : warnings_) warnings.push_back(w.toStdString());
                core::Json tracks = core::Json::array();
                for (const QVariant& t : tracks_) {
                    const QVariantMap m = t.toMap();
                    tracks.push_back({{"title", m.value(QStringLiteral("title")).toString().toStdString()},
                                      {"kind", m.value(QStringLiteral("kind")).toString().toStdString()},
                                      {"on", m.value(QStringLiteral("on")).toBool()},
                                      {"volume", m.value(QStringLiteral("volume")).toDouble()}});
                }
                core::CommandResult r;
                r.value = {{"recording", recording_},
                           {"saving", saving_},
                           {"paused", paused_},
                           {"tracks", tracks},
                           {"replay", replay_},
                           {"replaysSaved", replaysSaved_},
                           {"lastReplayTrigger", lastReplayTrigger_.toStdString()},
                           {"savingReplay", savingReplay_},
                           {"seconds", seconds_},
                           {"lastFile", lastFile_.toStdString()},
                           {"warnings", warnings},
                           {"message", message_.toStdString()}};
                return r;
            });
    emit projectChanged();
}

void RecorderController::poll()
{
    if (!session_) return;
    const auto s = session_->status();
    seconds_ = s.seconds;
    paused_ = s.paused;
    tracks_.clear();
    for (const auto& t : s.tracks) {
        tracks_.append(QVariantMap{{QStringLiteral("title"), QString::fromStdString(t.title)},
                                   {QStringLiteral("kind"), QString::fromStdString(t.kind)},
                                   {QStringLiteral("frames"), static_cast<qulonglong>(t.frames)},
                                   {QStringLiteral("dropped"), static_cast<qulonglong>(t.dropped)},
                                   {QStringLiteral("peakDb"), t.peakDb},
                                   {QStringLiteral("problem"), QString::fromStdString(t.problem)},
                                   {QStringLiteral("on"), t.on},
                                   {QStringLiteral("volume"), t.volume},
                                   {QStringLiteral("levelDb"), t.levelDb}});
    }
    // A webcam that stopped mid-recording (unplugged, taken by another app): the rest records on.
    bool more = false;
    for (const std::string& w : s.warnings) {
        const QString line = QString::fromStdString(w);
        if (warnings_.contains(line) || warnings_.contains(tr("Left out %1").arg(line))) continue;
        warnings_.append(line);
        more = true;
    }
    if (more && recording_ && !saving_) setMessage(withWarnings(recordingMessage_));
    if (!s.error.empty()) setMessage(QString::fromStdString(s.error));
    emit statusChanged();
}

void RecorderController::scanUnfinished()
{
    QStringList found;
    for (const auto& p : recorder::findUnfinished(outputFolder_.toStdWString())) {
        if (recording_ && QString::fromStdWString(p.wstring()) == QDir::toNativeSeparators(lastFile_)) continue;
        found << QString::fromStdWString(p.wstring());
    }
    if (found != unfinished_) {
        unfinished_ = found;
        emit unfinishedChanged();
    }
}

void RecorderController::recoverUnfinished()
{
    int ok = 0;
    QStringList failed;
    for (const QString& f : unfinished_) {
        try {
            recorder::recoverUnfinished(f.toStdWString());
            ++ok;
        } catch (const std::exception& e) {
            failed << QStringLiteral("%1: %2").arg(f, QString::fromUtf8(e.what()));
        }
    }
    scanUnfinished();
    setMessage(failed.isEmpty() ? tr("Repaired %n recording(s).", nullptr, ok)
                                : tr("Repaired %1; could not repair %2").arg(ok).arg(failed.join(QStringLiteral("; "))));
}

QString RecorderController::withWarnings(const QString& base) const
{
    return warnings_.isEmpty() ? base : base + QLatin1Char('\n') + warnings_.join(QLatin1Char('\n'));
}

void RecorderController::setMessage(const QString& m)
{
    if (m == message_) return;
    message_ = m;
    emit messageChanged();
}

} // namespace canawesome::app
