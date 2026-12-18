// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/core/CommandBus.hpp"
#include "canawesome/core/Journal.hpp"
#include "canawesome/core/Timeline.hpp"

#include "SpeechModels.hpp"
#include "Transcription.hpp"
#include "Waveforms.hpp"

#include <QDateTime>
#include <QObject>
#include <QHash>
#include <QStringList>
#include <QUrl>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

class QNetworkAccessManager;
class QNetworkReply;
class QSaveFile;

#include <array>
#include <atomic>
#include <map>
#include <optional>
#include <functional>
#include <thread>
#include <vector>
#include <memory>

class QLockFile;

namespace canawesome::app {

// The open project, for QML: owns the timeline model and the command bus that changes it. Every edit the
// UI makes goes through run() (or a helper built on it), so it is undoable and an agent could make it too.
class ProjectController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    // For PreviewItem.clips: [{id, path, track, start, in, duration}], seconds.
    Q_PROPERTY(QVariantList clips READ clips NOTIFY changed)
    // For PreviewItem.sounds: every media clip, heard or not yet known to have sound,
    // [{path, start, in, duration, volume, fadeIn, fadeOut}], seconds.
    Q_PROPERTY(QVariantList sounds READ sounds NOTIFY changed)
    // For the timeline strip: [{id, name, kind, clips: [{id, name, start, duration}]}].
    Q_PROPERTY(QVariantList tracks READ tracks NOTIFY changed)
    // The groups open for editing, outermost first: [{clip, name, start, duration (seconds, as it was), tracks (ids)}].
    // The timeline shows just the last one's tracks.
    Q_PROPERTY(QVariantList openGroups READ openGroups NOTIFY changed)
    // For PreviewItem.overlays: plugin clips (callouts) on overlay tracks, [{id, plugin, params, start, in, duration}].
    Q_PROPERTY(QVariantList overlays READ overlays NOTIFY changed)
    // For PreviewItem.filters: filter clips, [{id, track (its index), start, duration, params, hidden}].
    Q_PROPERTY(QVariantList filters READ filters NOTIFY changed)
    // The filters a filter clip can run (core/Filters.hpp): [{type, label, group, tip, params: [...]}].
    Q_PROPERTY(QVariantList filterTypes READ filterTypes CONSTANT)
    // The audio editor's effects that a clip's sound can take (clip.set-sound-fx), for Modifiers.
    Q_PROPERTY(QVariantList soundEffects READ soundEffects CONSTANT)
    // Ready-made filter stacks: [{name, tip, scope, filters}].
    Q_PROPERTY(QVariantList filterPresets READ filterPresets CONSTANT)
    // The Modifiers palette: transitions (core/TransitionCatalog.hpp, and the user's own from their
    // transitions folder) and templates (layouts for several pictures).
    Q_PROPERTY(QVariantList transitionCatalog READ transitionCatalog CONSTANT)
    Q_PROPERTY(QVariantList templateLayouts READ templateLayouts CONSTANT)
    // For PreviewItem.zooms: the zoom track, [{id, start, duration, scale, x, y, ease}].
    Q_PROPERTY(QVariantList zooms READ zooms NOTIFY changed)
    // For PreviewItem.cursors: video clips whose recording saved its cursor,
    // [{id, log, track, start, in, duration, show, scale, smooth, clickRings}].
    Q_PROPERTY(QVariantList cursors READ cursors NOTIFY changed)
    // For PreviewItem.captions: the caption track, [{id, start, duration, text}].
    Q_PROPERTY(QVariantList captions READ captions NOTIFY changed)
    // The project's look (project.set-look): {padding, radius, shadow, background}, empty when unset.
    Q_PROPERTY(QVariantMap look READ look NOTIFY changed)
    // The project's frame (project.set-canvas): {width, height, focusX, focusY, frame: {x, y, width, height}},
    // frame being its part of the 1920x1080 canvas.
    Q_PROPERTY(QVariantMap canvas READ canvas NOTIFY changed)
    // Timeline markers in time order: [{id, at, label}] (seconds).
    Q_PROPERTY(QVariantList markers READ markers NOTIFY changed)
    // Media whose file is not where the project says: [{id, path, name}]. Relink them with relink().
    Q_PROPERTY(QVariantList missingMedia READ missingMedia NOTIFY changed)
    // Every media file: [{id, path, name, duration, video, audio, uses, missing}], uses counting the clips that show it.
    Q_PROPERTY(QVariantList mediaFiles READ mediaFiles NOTIFY changed)
    // Goes up each time a media file's waveform is ready: bind to it to ask peaks() again.
    Q_PROPERTY(int waveformVersion READ waveformVersion NOTIFY waveformsChanged)
    Q_PROPERTY(double duration READ duration NOTIFY changed)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY changed)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY changed)
    Q_PROPERTY(QString undoText READ undoText NOTIFY changed)
    // The project's saved history log, newest first: [{at (ISO time), kind ("do", "undo", "redo", "commit"),
    // label, agent (true: an agent made it), agentName (which one)}].
    Q_PROPERTY(QVariantList history READ history NOTIFY historyChanged)
    // This session's undo steps for the history sidebar, oldest first: [{label, at (ms since 1970), agent, done}].
    // The done ones come first; the rest are undone and can come back (jumpTo) until committed (commitUndos).
    Q_PROPERTY(QVariantList steps READ steps NOTIFY historyChanged)
    Q_PROPERTY(QString redoText READ redoText NOTIFY changed)
    Q_PROPERTY(bool modified READ modified NOTIFY changed)
    Q_PROPERTY(QString filePath READ filePath NOTIFY changed)
    // Projects saved or opened lately, newest first, as absolute paths; ones that no longer exist are left out.
    Q_PROPERTY(QStringList recentProjects READ recentProjects NOTIFY changed)
    // The last refusal or failure, for a status line; cleared by the next success.
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    // Journals that another run left behind (it crashed or was killed) with changes in them:
    // [{path, file, entries, modified}], newest first. See recover() and discardRecovery().
    Q_PROPERTY(QVariantList recoverable READ recoverable NOTIFY recoverableChanged)
    // Speech to text into captions (captions.transcribe): built in, running, and how far (0 to 100).
    Q_PROPERTY(bool transcribeAvailable READ transcribeAvailable CONSTANT)
    Q_PROPERTY(bool transcribing READ transcribing NOTIFY transcribeChanged)
    Q_PROPERTY(bool facesAvailable READ facesAvailable CONSTANT)
    Q_PROPERTY(bool findingFaces READ findingFaces NOTIFY facesChanged)
    Q_PROPERTY(int facesProgress READ facesProgress NOTIFY facesChanged)
    Q_PROPERTY(QString facesMessage READ facesMessage NOTIFY facesChanged)
    Q_PROPERTY(bool depthBusy READ depthBusy NOTIFY depthChanged)
    Q_PROPERTY(int depthProgress READ depthProgress NOTIFY depthChanged)
    Q_PROPERTY(QString depthMessage READ depthMessage NOTIFY depthChanged)
    Q_PROPERTY(QString depthPath READ depthPath NOTIFY depthChanged)
    Q_PROPERTY(bool depthModelInstalled READ depthModelInstalled NOTIFY depthChanged)
    Q_PROPERTY(int transcribeProgress READ transcribeProgress NOTIFY transcribeChanged)
    // The speech model Transcribe would use ("" when none), and a model download (speech.download).
    Q_PROPERTY(QString speechModel READ speechModel NOTIFY speechChanged)
    Q_PROPERTY(bool modelDownloading READ modelDownloading NOTIFY speechChanged)
    Q_PROPERTY(int modelProgress READ modelProgress NOTIFY speechChanged)

public:
    // How a file's duration and streams are found; the app probes with FFmpeg, tests pass their own.
    struct Probe {
        double seconds = 0;
        bool video = true;
        bool audio = false;
    };
    using Prober = std::function<Probe(const QString& path)>;

    explicit ProjectController(QObject* parent = nullptr);
    ~ProjectController() override;
    void setProber(Prober prober) { prober_ = std::move(prober); }

    QVariantList clips() const;
    QVariantList sounds() const;
    QVariantList tracks() const;
    QVariantList openGroups() const;
    QVariantList overlays() const;
    QVariantList filters() const;
    static QVariantList filterTypes();
    static QVariantList soundEffects();
    static QVariantList filterPresets();
    QVariantList transitionCatalog() const;
    static QVariantList templateLayouts();
    // Where the user's own transitions are kept: one .json file each, {name, group, tip, type, duration, code}.
    Q_INVOKABLE QString userTransitionsFolder() const;
    // A transition from the catalog (`entry`) on a video clip's start ("start") or end ("end"), `seconds` long
    // (0: the entry's own length): the clip transition, and the effect over the cut as a filter clip on the
    // finished frame. One undo step. Returns false (and sets error) when it is refused.
    Q_INVOKABLE bool applyTransition(const QString& clipId, const QString& at, const QVariantMap& entry, double seconds = 0);
    // A template (templateLayouts' `layout`) from `at` for `seconds`, on a track of its own at the back: its
    // slots take the video tracks with a clip at `at`, in order, and their clips are fitted into them.
    // One undo step. Returns the template clip's id, or "".
    Q_INVOKABLE QString addTemplate(const QString& layout, double at, double seconds);
    // Changes a template clip's params (slots, background, image, gap, style ...) and fits its clips again.
    Q_INVOKABLE bool setTemplate(const QString& clipId, const QVariantMap& params);
    QVariantList zooms() const;
    QVariantList cursors() const;
    QVariantList captions() const;
    QVariantMap look() const;
    // The window's size on the Editor tab, kept in the project file (Core: Project::editorWindow): {width,
    // height}, or empty. Setting it neither marks the project modified nor makes an undo step; the next save
    // keeps it.
    Q_INVOKABLE QVariantMap editorWindow() const;
    Q_INVOKABLE void setEditorWindow(int width, int height);
    // The teleprompter's settings kept in the project file (Core: Project::teleprompter). Setting them marks the
    // project modified but makes no undo step: moving a window is not an edit.
    Q_INVOKABLE QVariantMap teleprompter() const;
    Q_INVOKABLE void setTeleprompter(const QVariantMap& settings);
    QVariantMap canvas() const;
    QVariantList markers() const;
    double duration() const;
    bool canUndo() const { return bus_.canUndo(); }
    bool canRedo() const { return bus_.canRedo(); }
    QString undoText() const;
    QVariantList history() const;
    QVariantList steps() const;
    QString redoText() const;
    bool modified() const { return modified_; }
    QString filePath() const { return filePath_; }
    QStringList recentProjects() const;
    QString error() const { return error_; }
    QVariantList recoverable() const { return recoverable_; }
    bool transcribeAvailable() const { return transcribe::available(); }
    static bool facesAvailable();
    bool findingFaces() const { return facesRunning_.load(); }
    int facesProgress() const { return facesProgress_.load(); }
    QString facesMessage() const { return facesMessage_; }
    bool depthBusy() const { return depthRunning_.load() || depthReply_ != nullptr; }
    int depthProgress() const { return depthProgress_; }
    QString depthMessage() const { return depthMessage_; }
    QString depthPath() const { return depthPath_; }
    static QString depthModelPath(); // "" when not installed
    static bool depthModelInstalled() { return !depthModelPath().isEmpty(); }
    bool transcribing() const { return transcription_.running() || !transcribeJobs_.empty(); }
    // Over every queued clip: each counts the same.
    int transcribeProgress() const
    {
        if (transcribeJobs_.empty()) return transcription_.progress();
        return static_cast<int>((transcribeNext_ * 100 + static_cast<std::size_t>(std::max(transcription_.progress(), 0))) / transcribeJobs_.size());
    }
    QString speechModel() const { return Transcription::findModel({}); }
    bool modelDownloading() const { return speechModels_.running(); }
    int modelProgress() const { return speechModels_.progress(); }

    // Runs a command by name; returns its result, or an invalid QVariant (and sets error) when refused.
    Q_INVOKABLE QVariant run(const QString& name, const QVariantMap& params = {});
    // Several run()s as one undo step (a drop from the sidebar). undoCount says whether one was recorded,
    // so a trial drop (the live preview while dragging over the picture) can be taken back exactly.
    Q_INVOKABLE void beginUndoGroup(const QString& label) { bus_.beginGroup(label.toStdString()); }
    Q_INVOKABLE void endUndoGroup() { bus_.endGroup(); }
    Q_INVOKABLE int undoCount() const { return static_cast<int>(bus_.undoCount()); }
    // A change tried before the person decides (the live preview of a drag over the picture): endTrial(false)
    // takes it back as if never made, keeping the redo steps it would have cleared; endTrial(true) keeps it.
    Q_INVOKABLE void beginTrial() { bus_.beginTrial(); }
    Q_INVOKABLE void endTrial(bool keep) { bus_.endTrial(keep); }
    // The history sidebar: undo or redo until `kept` steps are done (the clicked step is the last kept one),
    // and forget the undone ones. commitUndos returns how many it forgot.
    Q_INVOKABLE void jumpTo(int kept);
    Q_INVOKABLE int commitUndos();
    Q_INVOKABLE void undo();
    // User shaders (the "shader" filter): "" when `code` compiles, else the compiler's messages.
    Q_INVOKABLE QString checkShader(const QString& code) const;
    Q_INVOKABLE QVariantList shaderPresets() const;
    Q_INVOKABLE QString saveShaderPreset(const QString& name, const QString& code) const;
    Q_INVOKABLE bool removeShaderPreset(const QString& path) const;
    Q_INVOKABLE QString userShadersFolder() const;
    // The markers as YouTube chapters, one "m:ss Name" line each, starting at 0:00 (with "Intro" when no
    // marker is there). copyChapters puts that text on the clipboard.
    Q_INVOKABLE QString chaptersText() const;
    Q_INVOKABLE void copyChapters() const;
    Q_INVOKABLE void redo();
    // Adds each file as media on a new track of its own, from 0 s: one undo step. Returns false and
    // sets error if any file could not be read (the ones that could are still added).
    Q_INVOKABLE bool addFiles(const QStringList& paths);
    Q_INVOKABLE bool addUrls(const QList<QUrl>& urls);
    // Puts a file at the end of the first video track (a new "Screen" track if there is none): where
    // a finished recording goes. One undo step. Returns the new clip's id, or "" (and sets error).
    // Both add the markers dropped while recording (<file>.markers.json, markersPathFor) to the timeline.
    Q_INVOKABLE QString appendFile(const QString& path);
    // Where a finished recording goes, as the Record tab's "When I stop" says: "end" (as appendFile), "start"
    // (at 0 s, everything already there moved later by its length), "cursor" (at `at` seconds, the playhead:
    // what plays there is split and the rest moved later; at or past the end it simply goes there) or "media"
    // (into the project's media only, off the timeline). One undo step. Returns the clip's id, the media id for
    // "media", or "" (and sets error).
    Q_INVOKABLE QString placeRecording(const QString& path, const QString& where, double at = 0);
    Q_INVOKABLE bool hasMedia(const QString& path) const;
    // Where the recorder keeps the markers dropped during a recording: {"markers":[{"at":seconds,"label":...}]}.
    static QString markersPathFor(const QString& mediaPath);
    QVariantList missingMedia() const;
    QVariantList mediaFiles() const;
    // Puts a whole media file on the timeline at `at` seconds: on the first video track (audio, for a
    // sound-only file), made if there is none. One undo step. Returns the new clip's id, or "".
    Q_INVOKABLE QString placeMedia(const QString& mediaId, double at);
    // The Media palette: brings files into the project's media without putting them on the timeline (pictures,
    // video and sound are probed; .srt captions, .ttf/.otf fonts and .obj/.stl models are kept as they are).
    // One undo step. Returns the media ids, in order (a file already there gives its id); sets error for the
    // files that could not be read.
    // With `withTake`, a file that is part of a recording's take (the recording, its speakers file, a webcam)
    // brings the rest of the take, linked (media.link), as a recording put on the timeline does.
    Q_INVOKABLE QStringList stageFiles(const QStringList& paths, bool withTake = false);
    Q_INVOKABLE QStringList stageUrls(const QList<QUrl>& urls, bool withTake = false);
    // The other files of the takes these files are part of, not among them or in the media yet (file names):
    // what stageUrls with `withTake` would bring too. Empty when they are no part of a take.
    Q_INVOKABLE QStringList takeFilesFor(const QList<QUrl>& urls) const;
    // A media file dragged from the palette and dropped, as one undo step: `where` has at (seconds); track (an
    // existing track's index) or newTrackAt (where a new track goes in); x, y and scale (canvas units: where
    // the picture's middle goes, and its size) when dropped on the picture; clip (a text clip a font was dropped
    // on). Pictures, video and sound become a clip; captions are added from `at`; a model becomes a model clip;
    // a font goes to the clip. Returns the new clip's id (or the clip changed), or "" and sets error.
    Q_INVOKABLE QString dropMedia(const QString& mediaId, const QVariantMap& where);
    // Takes every media file no clip uses out of the project, as one undo step. Returns how many.
    Q_INVOKABLE int removeUnusedMedia();
    // Where a recording's cursor and clicks are saved (recorder::Session): next to the video.
    static QString inputLogFor(const QString& mediaPath);
    // Points missing media at `path` (probed first), then finds any other missing files by name in the same
    // folder. One undo step. False, with error set, when the file is not usable.
    Q_INVOKABLE bool relink(const QString& mediaId, const QString& path);
    Q_INVOKABLE bool relinkUrl(const QString& mediaId, const QUrl& url) { return relink(mediaId, url.toLocalFile()); }
    // A media file's loudness over [from, to) seconds of the file, as `count` values from 0 to 1 (Waveforms).
    // Empty while the file is still being read, and for media without sound.
    Q_INVOKABLE QVariantList peaks(const QString& mediaId, double from, double to, int count);
    int waveformVersion() const { return waveformVersion_; }
    // Splits whichever clips run under `seconds`: one undo step.
    Q_INVOKABLE bool splitAt(double seconds);
    Q_INVOKABLE void newProject();
    // canawesome-project/0 JSON. Paths stay as they were added (absolute).
    Q_INVOKABLE bool save(const QString& path);
    Q_INVOKABLE bool saveUrl(const QUrl& url) { return save(url.toLocalFile()); }
    Q_INVOKABLE bool load(const QString& path);
    Q_INVOKABLE bool loadUrl(const QUrl& url) { return load(url.toLocalFile()); }
    // Replays a journal from `recoverable` into this project (replacing it) and keeps journaling into it;
    // the undo history comes back too. The project counts as modified until it is saved.
    Q_INVOKABLE bool recover(const QString& journal);
    Q_INVOKABLE void discardRecovery(const QString& journal);
    QString journalPath() const { return journalPath_; }

    core::CommandBus& bus() { return bus_; }
    // The agent whose request is running (AgentServer), or empty for the person: the undo steps it records
    // carry its name in the history log ("agent": name), so the history can mark them.
    void setActingAgent(const QString& name) { actingAgent_ = name.toStdString(); }
    const core::Project& project() const { return project_; }
    // The project as it plays and exports: its groups laid out (core::flattenGroups). The project itself when
    // it has none. Made once after each change.
    const core::Project& rendered() const
    {
        if (!rendered_) rendered_ = core::hasGroups(project_) ? std::optional<core::Project>(core::flattenGroups(project_)) : std::nullopt;
        return rendered_ ? *rendered_ : project_;
    }

signals:
    void changed();
    void historyChanged();
    void errorChanged();
    void recoverableChanged();
    void waveformsChanged();
    void transcribeChanged();
    void facesChanged();
    void depthChanged();
    void speechChanged();
    // editor.select: the editor should select this clip ("" clears the selection).
    void selectRequested(const QString& clip);

private:
    // Face finding (faces.find): one worker at a time, its results kept as one undo step when it is done.
    struct FaceJob {
        std::string clip, path;
        double from = 0, to = 0; // seconds of the source
    };
    void startFaces(std::vector<FaceJob> jobs);
    std::thread facesThread_;
    std::atomic<bool> facesRunning_{false};
    std::atomic<bool> facesCancel_{false};
    std::atomic<int> facesProgress_{0};
    QString facesMessage_;
    // Depth maps (depth.make), and the depth model's download (depth.download).
    void startDepthDownload();
    std::thread depthThread_;
    std::atomic<bool> depthRunning_{false};
    std::atomic<bool> depthStop_{false}; // ends a depth video early (closing the app)
    // The lists QML reads (clips, sounds, tracks, overlays, filters, zooms, cursors, captions, markers), made
    // once after each change: dozens of bindings read them, and tracks() looks at files on disk for each clip.
    mutable std::array<std::optional<QVariantList>, 9> lists_;
    mutable std::optional<core::Project> rendered_;
    // The clicks and right clicks (recording seconds) of each input log read so far, for the mouse clips' marks
    // on the timeline; read again when the file changes.
    struct LogClicks {
        QDateTime modified;
        QVariantList clicks;
        QVariantList rightClicks;
    };
    mutable std::map<QString, LogClicks> logClicks_;
    const LogClicks& clicksOf(const QString& log) const;
    void forgetLists() const
    {
        lists_.fill(std::nullopt);
        rendered_.reset();
    }
    QVariantList clipsNow() const;
    QVariantList soundsNow() const;
    QVariantList tracksNow() const;
    QVariantList overlaysNow() const;
    QVariantList filtersNow() const;
    QVariantList zoomsNow() const;
    QVariantList cursorsNow() const;
    QVariantList captionsNow() const;
    QVariantList markersNow() const;
    QNetworkAccessManager* depthNet_ = nullptr;
    QNetworkReply* depthReply_ = nullptr;
    std::unique_ptr<QSaveFile> depthFile_;
    int depthProgress_ = 0;
    QString depthMessage_;
    QString depthPath_;

    // marker.add for each marker of the recording at `path` that falls within its `seconds`, shifted to `start`.
    void addRecordingMarkers(const QString& path, double start, double seconds);
    // appendFile and placeRecording: the recording on the first video track at `at` (< 0: its end), after
    // putting `insert` seconds of time into the timeline there when insert > 0.
    QString addRecording(const QString& path, double at, bool insert);
    // A recording's webcam is a second video track in the same file. Copies it once (no re-encoding) into
    // "<name> webcam.mkv" beside the recording and puts it on a video track just above `screenTrack`, as a
    // picture in the bottom right corner, in step with the screen clip at `start` that is `seconds` long.
    // Part of the caller's undo group. Does nothing for a file without one. Returns the webcam clips.
    QStringList addWebcams(const QString& path, const QString& screenTrack, double start, double seconds);
    // A recording's speakers (what the speakers played) are a marked audio track in the same file. Copies it
    // once (no re-encoding) into "<name> speakers.mka" beside the recording; empty when the file has none or
    // the copy fails. Its media is then added with speakersApart, so the screen clip leaves that sound out.
    QString speakersFileFor(const QString& path, double* offset);
    // The rest of a take after its screen clip (`screenClip` on `screenTrack` at `start`, `seconds` long): its
    // webcams, its speakers file (from speakersFileFor, `speakersOffset` seconds after the file's start) on an
    // audio track of its own, all pinned to the screen clip so they stay in step. Part of the caller's undo group.
    void addTakeParts(const QString& path, const QString& screenClip, const QString& screenTrack, double start, double seconds,
                      const QString& speakers, double speakersOffset, bool video);
    // The recording whose take `path` is part of (itself for a recording with a speakers track or webcams; the
    // file it was copied out of for a speakers or webcam file), or "" for a file that is no part of one.
    QString takeRecordingFor(const QString& path) const;
    // The files a recording's take is made of besides the recording: [{path, offset (seconds after the
    // recording's start), speakers (true for its speakers file), stream (to copy out when not there yet)}].
    struct TakePart {
        QString path;
        double offset = 0;
        bool speakers = false;
        int stream = -1;
    };
    std::vector<TakePart> takePartsOf(const QString& recording) const;
    // Every media file's take link: its own (media.link), or for media linked before media kept links, the link
    // of its clips. id -> {link, offset seconds}.
    struct MediaLink {
        QString link;
        double offset = 0;
    };
    QHash<QString, MediaLink> mediaLinks() const;
    // After `clipId` (of `mediaId`) is dropped at `at` seconds: the other files of its take on tracks of their
    // own, in step with it as they were recorded, all linked. Part of the caller's undo group.
    void addLinkedMedia(const QString& mediaId, const QString& clipId, double at);
    void setError(const QString& e);
    // A new journal whose base is the project as it is now (after new, open, save or a recovery).
    void restartJournal();
    void scanRecoverable();
    void addProjectCommands();

    core::Project project_;
    core::CommandBus bus_;
    Prober prober_;
    void rememberRecent(const QString& path);
    bool modified_ = false;
    QString filePath_;
    QString error_;
    core::Journal journal_;
    QString autosaveDir_;
    QString journalPath_;
    std::unique_ptr<QLockFile> lock_; // held while this run owns journalPath_
    bool replaying_ = false;
    std::string actingAgent_; // setActingAgent
    QVariantList recoverable_;
    Waveforms waveforms_;
    Transcription transcription_;
    SpeechModels speechModels_;
    core::Json lastTranscription_ = core::Json::object(); // captions.transcribe-status
    // captions.transcribe's queue: one clip's sound (the part in range) at a time.
    struct TranscribeJob {
        QString path;
        core::Micros in = 0, duration = 0, start = 0;
        std::string clip;
    };
    std::vector<TranscribeJob> transcribeJobs_;
    std::size_t transcribeNext_ = 0;
    bool transcribeCancelled_ = false;
    transcribe::Options transcribeOptions_;
    core::Json transcribed_ = core::Json::array();
    void startNextTranscription();
    int waveformVersion_ = 0;
};

} // namespace canawesome::app
