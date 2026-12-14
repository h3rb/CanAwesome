// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <memory>
#include <thread>
#include <vector>

namespace canawesome::recorder {
class Session;
}

namespace canawesome::app {

class ProjectController;

// The recorder page's model: what can be recorded (displays, windows, microphones, cameras), one
// recording at a time through recorder::Session, and recordings a crash left unfinished.
class RecorderController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QVariantList displays READ displays NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList windows READ windows NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList microphones READ microphones NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList cameras READ cameras NOTIFY devicesChanged)
    Q_PROPERTY(QString outputFolder READ outputFolder WRITE setOutputFolder NOTIFY outputFolderChanged)
    Q_PROPERTY(bool recording READ recording NOTIFY recordingChanged)
    // True between stop() and the file being closed (encoders drain off the GUI thread).
    Q_PROPERTY(bool saving READ saving NOTIFY recordingChanged)
    // Recording in instant replay mode: the last seconds are kept in memory, and saveReplay() writes them.
    Q_PROPERTY(bool replay READ replay NOTIFY recordingChanged)
    // True while saveReplay() writes its file.
    Q_PROPERTY(bool savingReplay READ savingReplay NOTIFY replaySavingChanged)
    // Instant replay: how many seconds it keeps, the replays saved since it started, when the last one was
    // saved (ms since the epoch, 0 for none yet) and what saved it: "button", "deck", "hotkey" or "command".
    Q_PROPERTY(double replayLength READ replayLength NOTIFY recordingChanged)
    Q_PROPERTY(int replaysSaved READ replaysSaved NOTIFY replaySavingChanged)
    Q_PROPERTY(qint64 lastReplayAt READ lastReplayAt NOTIFY replaySavingChanged)
    Q_PROPERTY(QString lastReplayTrigger READ lastReplayTrigger NOTIFY replaySavingChanged)
    // Instant replay: the least seconds between one save and the next ("Delay next" on the Record tab), and
    // when the next may start (ms since the epoch; 0 or past: now). saveReplay() refuses until then.
    Q_PROPERTY(double replayDelay READ replayDelay WRITE setReplayDelay NOTIFY replayDelayChanged)
    Q_PROPERTY(qint64 replayReadyAt READ replayReadyAt NOTIFY replaySavingChanged)
    // Held still by pause(): nothing goes in the file until resume().
    Q_PROPERTY(bool paused READ paused NOTIFY statusChanged)
    Q_PROPERTY(double seconds READ seconds NOTIFY statusChanged)
    Q_PROPERTY(QVariantList tracks READ tracks NOTIFY statusChanged)
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)
    Q_PROPERTY(QString lastFile READ lastFile NOTIFY lastFileChanged)
    Q_PROPERTY(QStringList unfinished READ unfinished NOTIFY unfinishedChanged)
    // Markers dropped during the current (or last) recording.
    Q_PROPERTY(int markers READ markers NOTIFY markersChanged)
    // Set once: registers record.start, record.stop and record.status on the project's command bus, so
    // the CLI, the agent socket and the MCP server can drive the recorder like the Record button does.
    Q_PROPERTY(canawesome::app::ProjectController* project READ project WRITE setProject NOTIFY projectChanged)

public:
    explicit RecorderController(QObject* parent = nullptr);
    ~RecorderController() override;

    QVariantList displays() const { return displays_; }
    QVariantList windows() const { return windows_; }
    QVariantList microphones() const { return microphones_; }
    QVariantList cameras() const { return cameras_; }
    QString outputFolder() const { return outputFolder_; }
    void setOutputFolder(const QString& folder);
    bool recording() const { return recording_; }
    bool saving() const { return saving_; }
    bool replay() const { return replay_; }
    bool savingReplay() const { return savingReplay_; }
    double replayLength() const { return replayLength_; }
    int replaysSaved() const { return replaysSaved_; }
    qint64 lastReplayAt() const { return lastReplayAt_; }
    QString lastReplayTrigger() const { return lastReplayTrigger_; }
    double replayDelay() const { return replayDelay_; }
    void setReplayDelay(double seconds);
    qint64 replayReadyAt() const { return replayReadyAt_; }
    bool paused() const { return paused_; }
    double seconds() const { return seconds_; }
    QVariantList tracks() const { return tracks_; }
    QString message() const { return message_; }
    QString lastFile() const { return lastFile_; }
    QStringList unfinished() const { return unfinished_; }
    int markers() const { return static_cast<int>(markers_.size()); }
    ProjectController* project() const { return project_; }
    void setProject(ProjectController* project);

    Q_INVOKABLE void refresh();
    // config: target ("display", "window", "region" or "none"), display (index), region ([x, y, width, height];
    // target display: a crop in the display's physical pixels, optional; target region: virtual-desktop physical
    // pixels, on one display or across several), window (handle as a string), fps,
    // microphones (list of ids), systemAudio (bool), cameras (list of ids, one track each; camera, one id, is
    // still read), format ("mkv" or "mp4"),
    // replay (seconds; > 0: instant replay, nothing is written until saveReplay()).
    Q_INVOKABLE bool start(const QVariantMap& config);
    // Returns at once; recordingChanged fires again when the file is closed.
    Q_INVOKABLE void stop();
    // Instant replay: writes the last seconds to "Replay <date time>" in the output folder, off the GUI
    // thread; recording goes on. recordingFinished fires with the file. False when not in replay mode or a
    // save is still running or replayDelay has not passed since the last one. `trigger` says what asked
    // for it, for lastReplayTrigger ("stop" when Stop kept the last stretch of a run that saved none).
    Q_INVOKABLE bool saveReplay(const QString& trigger = QString());
    // Holds the recording still and goes on again; the file plays straight through the pause. Not in
    // instant replay. False when there is nothing to pause or resume.
    Q_INVOKABLE bool pause();
    Q_INVOKABLE bool resume();
    // Switches the source of one of `tracks` off (silence or black from then on) or on again, mid-recording.
    Q_INVOKABLE bool setTrackOn(int index, bool on);
    // An audio track's volume from now on: 0 silent, 1 as captured, 2 twice as loud.
    Q_INVOKABLE bool setTrackVolume(int index, double volume);
    Q_INVOKABLE void recoverUnfinished();
    // Marks this moment of the recording, to find it again in the editor: saved next to the recording at
    // once (ProjectController::markersPathFor), and put on the timeline with the recording. Returns the
    // seconds from the start, or -1 when not recording (instant replay keeps no markers).
    Q_INVOKABLE double addMarker();

signals:
    void devicesChanged();
    void outputFolderChanged();
    void recordingChanged();
    void statusChanged();
    void messageChanged();
    void lastFileChanged();
    void unfinishedChanged();
    void markersChanged();
    void replaySavingChanged();
    void replayDelayChanged();
    void projectChanged();
    // A recording was closed without an error; `path` is the finished file.
    void recordingFinished(const QString& path);

private:
    void poll();
    void setMessage(const QString& m);
    // `base`, then a line for each webcam left out or stopped (warnings_).
    QString withWarnings(const QString& base) const;
    void scanUnfinished();
    void finishStop();
    void finishReplay(const QString& path, double seconds, const QString& error);

    QVariantList displays_, windows_, microphones_, cameras_, tracks_;
    QStringList warnings_;  // webcams left out at the start or stopped since, worded for the page
    QString recordingMessage_; // what the page said when recording started, shown again above new warnings
    QString outputFolder_;
    bool recording_ = false;
    bool saving_ = false;
    std::thread stopper_;
    bool replay_ = false;
    bool savingReplay_ = false;
    double replayLength_ = 0;
    int replaysSaved_ = 0;
    qint64 lastReplayAt_ = 0;
    double replayDelay_ = 5;
    qint64 replayReadyAt_ = 0;
    QString lastReplayTrigger_;
    QString pendingTrigger_;
    bool paused_ = false;
    QString replayFormat_;
    std::thread replaySaver_;
    // Stopping an instant replay that saved nothing keeps its last stretch: written by stopper_ before the
    // session stops, read in finishStop after the join.
    QString stopReplayPath_;
    double stopReplaySeconds_ = 0;
    QString stopReplayError_;
    double seconds_ = 0;
    QString message_;
    QString lastFile_;
    QStringList unfinished_;
    std::vector<double> markers_;
    ProjectController* project_ = nullptr;
    std::unique_ptr<recorder::Session> session_;
    QTimer timer_;
};

} // namespace canawesome::app
