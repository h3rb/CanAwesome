// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/core/Cursor.hpp"
#include "canawesome/core/Crop.hpp"
#include "canawesome/core/Keyframes.hpp"
#include "canawesome/core/Zoom.hpp"

#include "canawesome/media/AudioMixer.hpp"
#include "canawesome/media/FrameSource.hpp"
#include "canawesome/render/Effects.hpp"

#include <QQuickRhiItem>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <chrono>
#include <map>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace canawesome::media {
class AudioOutput;
}

namespace canawesome::app {

class ProjectController;

// The timeline preview: clips on up to four video tracks, each decoded on its own thread and composited
// on the GPU (render/Compositor) inside the Qt Quick scene. Track 1 fills the canvas; tracks 2 to 4 sit
// on top as picture-in-picture layers so blending and transforms are exercised.
//
// Set `clips` from the project (one entry per clip: {id, path, track, start, in, duration}, times in
// seconds), or `sources` for whole files, one per track from 0 s. A clip shows [in, in + duration) of its
// file at [start, start + duration) on the timeline; edits that keep a clip's id and path keep its decoder.
class PreviewItem : public QQuickRhiItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QStringList sources READ sources WRITE setSources NOTIFY sourcesChanged)
    Q_PROPERTY(QVariantList clips READ clips WRITE setClips NOTIFY sourcesChanged)
    Q_PROPERTY(QString hardware READ hardware WRITE setHardware NOTIFY hardwareChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(double position READ position NOTIFY positionChanged)
    Q_PROPERTY(double duration READ duration NOTIFY sourcesChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(int callouts READ callouts WRITE setCallouts NOTIFY calloutsChanged)
    // Plugin clips drawn over the video (ProjectController.overlays): [{id, plugin, params, start, in, duration}].
    Q_PROPERTY(QVariantList overlays READ overlays WRITE setOverlays NOTIFY overlaysChanged)
    // Filter clips (ProjectController.filters): [{id, track, start, duration, params, hidden}].
    Q_PROPERTY(QVariantList filters READ filters WRITE setFilters NOTIFY filtersChanged)
    // The zoom track (ProjectController.zooms): [{start, duration, scale, x, y, ease}], seconds and canvas units.
    Q_PROPERTY(QVariantList zooms READ zooms WRITE setZooms NOTIFY zoomsChanged)
    // Recorded cursors to draw (ProjectController.cursors): [{log, track, start, in, duration, show, scale, smooth, clickRings}].
    Q_PROPERTY(QVariantList cursors READ cursors WRITE setCursors NOTIFY cursorsChanged)
    // Captions (ProjectController.captions): [{start, duration, text}], drawn at the bottom, never zoomed.
    Q_PROPERTY(QVariantList captions READ captions WRITE setCaptions NOTIFY captionsChanged)
    // Sound to play with the picture (ProjectController.sounds): [{path, start, in, duration, volume, fadeIn,
    // fadeOut}], mixed as the export mixes it and played on the default output device.
    Q_PROPERTY(QVariantList sounds READ sounds WRITE setSounds NOTIFY soundsChanged)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY mutedChanged)
    // Where the sound goes while playing (the device's name), or why there is none.
    Q_PROPERTY(QString audioStatus READ audioStatus NOTIFY audioStatusChanged)
    // The editor's view of the canvas: 1 fits the frame in the item; below 1 zooms out to show the pasteboard
    // around it (objects placed off the frame), above 1 zooms in. viewCenterX/Y: the canvas point (canvas
    // pixels) at the middle of the item. canvasRect: where the frame is, in item coordinates.
    Q_PROPERTY(double viewScale READ viewScale WRITE setViewScale NOTIFY viewChanged)
    Q_PROPERTY(double viewCenterX READ viewCenterX WRITE setViewCenterX NOTIFY viewChanged)
    Q_PROPERTY(double viewCenterY READ viewCenterY WRITE setViewCenterY NOTIFY viewChanged)
    Q_PROPERTY(QRectF canvasRect READ canvasRect NOTIFY viewChanged)
    // The project's frame (core::Canvas::frame), what is exported, in item coordinates. The rest is pasteboard.
    Q_PROPERTY(QRectF frameRect READ frameRect NOTIFY viewChanged)
    // The pictures on screen at the playhead, top last: [{clip, track, cx, cy, w, h, rotation, warp[8], c0x,
    // c0y, c1x, c1y, w1, h1, crop[4]}] in picture pixels (1920 across). c0: the centre of its place before any
    // motion; c1, w1, h1: where it is shown with no motion (fitted, cropped). picturesMap: [ax, bx, ay, by],
    // item x = ax * x + bx, item y = ay * y + by.
    Q_PROPERTY(QVariantList pictures READ pictures NOTIFY picturesChanged)
    Q_PROPERTY(QVariantList picturesMap READ picturesMap NOTIFY picturesChanged)
    // Registers preview.play, preview.pause, preview.seek and preview.status on the project's command bus.
    Q_PROPERTY(canawesome::app::ProjectController* project READ project WRITE setProject NOTIFY projectChanged)

public:
    using Clock = std::chrono::steady_clock;

    explicit PreviewItem(QQuickItem* parent = nullptr);
    ~PreviewItem() override;

    QStringList sources() const { return paths_; }
    void setSources(const QStringList& paths);
    QVariantList clips() const { return clips_; }
    void setClips(const QVariantList& clips);
    QString hardware() const { return hardware_; }
    void setHardware(const QString& hw);
    bool playing() const { return playing_; }
    double position() const; // seconds
    double duration() const; // seconds
    QString status() const { return status_; }
    // How many instances of the built-in Callout plugin to draw over the tracks (spike 5's load test).
    int callouts() const { return callouts_; }
    QVariantList overlays() const { return overlays_; }
    void setOverlays(const QVariantList& overlays);
    QVariantList filters() const { return filters_; }
    void setFilters(const QVariantList& filters);
    QVariantList zooms() const { return zooms_; }
    void setZooms(const QVariantList& zooms);
    QVariantList cursors() const { return cursors_; }
    void setCursors(const QVariantList& cursors);
    QVariantList captions() const { return captions_; }
    void setCaptions(const QVariantList& captions);
    QVariantList sounds() const { return sounds_; }
    void setSounds(const QVariantList& sounds);
    bool muted() const { return muted_->load(); }
    void setMuted(bool muted);
    QString audioStatus() const { return audioStatus_; }
    ProjectController* project() const { return project_; }
    void setProject(ProjectController* project);
    void setCallouts(int n);

    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void seek(double seconds);
    Q_INVOKABLE void stepFrames(int count);

    static constexpr double kMinViewScale = 0.1; // ten times out
    static constexpr double kMaxViewScale = 8;
    double viewScale() const { return viewScale_; }
    void setViewScale(double scale);
    double viewCenterX() const { return viewCenter_.x(); }
    void setViewCenterX(double x);
    double viewCenterY() const { return viewCenter_.y(); }
    void setViewCenterY(double y);
    QRectF canvasRect() const { return viewRect(QSizeF(width(), height()), viewScale_, viewCenter_, frame()); }
    QRectF frameRect() const;
    // The project's frame on the canvas, in canvas units (the whole canvas without a project).
    QRectF frame() const;
    // Zoom the view by `factor`, keeping the canvas point under (x, y) (item coordinates) where it is.
    Q_INVOKABLE void zoomAt(double factor, double x, double y);
    // Move the view by (dx, dy) item pixels, as a drag of the pasteboard does.
    Q_INVOKABLE void panBy(double dx, double dy);
    // Back to the whole frame, as large as fits.
    Q_INVOKABLE void fitView();
    // The canvas's place in an item of `size` for this view (any unit: the renderer passes pixels); at scale 1
    // `frame` (canvas units) fits the item.
    static QRectF viewRect(QSizeF size, double scale, QPointF center, QRectF frame);

    // For the bench (GUI thread).
    std::int64_t playheadNs() const;
    std::size_t trackCount() const { return tracks_.size(); }
    // A clip's decoder is only open near the playhead (see ensureSources): check before track(i).
    [[nodiscard]] bool hasTrack(std::size_t i) const { return tracks_[i] != nullptr; }
    // Where clip i's file is at the playhead.
    [[nodiscard]] std::int64_t trackTimeNow(std::size_t i) const { return sourceTime(i, playheadNs()); }
    media::FrameSource& track(std::size_t i) { return *tracks_[i]; }
    double frameRate() const;
    std::uint64_t seekId() const { return seekId_; }

    // Filled on the render thread while the GUI thread is blocked in synchronize, read by the bench on
    // the GUI thread under the mutex.
    struct RenderLog {
        std::vector<Clock::time_point> swaps;          // frameSwapped times
        std::vector<std::uint64_t> distinctFrames;     // per track: frames shown while playing
        std::uint64_t syncs = 0;
        std::uint64_t playingSyncs = 0;
        std::uint64_t notCovered = 0;                  // track-syncs while playing whose frame was not current
        // Seek tracking: when every track first showed the frame for the seek target.
        std::uint64_t seekId = 0;
        std::uint64_t seekShownId = 0;
        Clock::time_point seekShownSync{};
        Clock::time_point seekShownSwap{};
        bool swapPending = false;
        // When every track first showed a new picture after the jump (the keyframe, or the exact frame).
        std::uint64_t seekFirstId = 0;
        Clock::time_point seekFirstSwap{};
        bool firstSwapPending = false;
        std::uint64_t uploadedFrames = 0;
        std::uint64_t uploadedBytes = 0;
        // Plugins, while playing: time in their render() calls per refresh, shapes and draw calls.
        std::uint64_t pluginSyncs = 0;
        double pluginMs = 0;
        double pluginMaxMs = 0;
        std::uint64_t pluginFailures = 0;
        std::size_t shapes = 0;
        std::size_t shapeDrawCalls = 0;
        std::string pluginError;
    };
    std::mutex logMutex;
    RenderLog log;
    void resetLog();

signals:
    void sourcesChanged();
    void hardwareChanged();
    void playingChanged();
    void soundsChanged();
    void mutedChanged();
    void audioStatusChanged();
    void projectChanged();
    void positionChanged();
    void statusChanged();
    void calloutsChanged();
    void overlaysChanged();
    void filtersChanged();
    void zoomsChanged();
    void cursorsChanged();
    void captionsChanged();
    void viewChanged();
    void picturesChanged();

protected:
    QQuickRhiItemRenderer* createRenderer() override;
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;

private:
    friend class PreviewRenderer;
    // Where a source sits on the timeline.
    struct Placement {
        QString key;            // clip id and path: a source is reused while both stay the same
        QString clipId;
        int track = 0;          // drawing order and layout slot
        int trackIndex = 0;     // its track's index in the project (filters pick layers by it)
        std::int64_t startNs = 0;
        std::int64_t inNs = 0;
        std::int64_t durationNs = 0; // 0: to the end of the file
        double speed = 1.0;          // how fast the file plays
        // Transitions (core/Transitions.hpp): the one at its start, and how long it shows past its end.
        std::string transitionIn;
        std::int64_t transitionInNs = 0;
        std::int64_t extendNs = 0;
        std::string transitionOut;
        std::string exitType;
        std::int64_t exitNs = 0;
        std::vector<core::Keyframe> keyframes{}; // timed in the file
        core::Crop crop{};
        std::string shape = "rect";
        core::Border border{};
        core::ChromaKey chromaKey{};
        core::ColorAdjust adjust{};
        [[nodiscard]] std::int64_t endNs() const { return startNs + durationNs; }
    };
    void openSources(bool reuse);
    // Opens decoders for the clips on screen at t or starting within two seconds, closing the one farthest
    // from it when kMaxSources are open: a long edit has many clips, and only those near the playhead need
    // decoding. With `fill`, also opens the others, nearest first, while there is room. With `start`, a source
    // it opens is sought or played to t; without, the caller does that.
    void ensureSources(std::int64_t t, bool fill = false, bool start = true);
    std::unique_ptr<media::FrameSource> openSource(const QString& path, QString* note);
    void onFrame();
    // The time in source i's file for timeline time t, held to the clip's first or last frame outside it.
    [[nodiscard]] std::int64_t sourceTime(std::size_t i, std::int64_t t) const;
    [[nodiscard]] bool showing(std::size_t i, std::int64_t t) const;

    static constexpr std::size_t kMaxSources = 8; // decoders open at once
    std::vector<QString> sourcePaths_; // parallel to placements_
    double frameRate_ = 60;
    QStringList paths_;
    QVariantList clips_;
    std::vector<Placement> placements_; // parallel to tracks_, sorted by track
    // Software by default: frame-threaded decoding reaches a seek target about four times faster than
    // D3D11VA with read-back (spike 4, decision 0012).
    QString hardware_ = QStringLiteral("software");
    QString status_;
    // One per clip, null while it is far from the playhead (the bench calls them tracks).
    std::vector<std::unique_ptr<media::FrameSource>> tracks_;
    bool playing_ = false;
    std::int64_t basePosNs_ = 0;    // playhead at baseTime_ (or the paused position)
    Clock::time_point baseTime_{};
    std::int64_t durationNs_ = 0;
    bool playStartPending_ = false;
    std::int64_t refreshNs_ = 0;   // display refresh period while playing (0: unknown, use the raw clock)
    std::uint64_t seekId_ = 0;
    int callouts_ = 0;
    QVariantList overlays_;
    int overlaysVersion_ = 0;
    QVariantList filters_;
    QVariantList pictures_;
    QVariantList picturesMap_{1.0, 0.0, 1.0, 0.0};
public:
    QVariantList pictures() const { return pictures_; }
    QVariantList picturesMap() const { return picturesMap_; }
private:
    std::vector<render::FilterClip> filterClips_; // read by the renderer while the GUI thread is blocked
    QVariantList zooms_;
    std::vector<core::ZoomRegion> zoomRegions_; // read by the renderer while the GUI thread is blocked
    QVariantList cursors_;
    struct CursorClip {
        std::shared_ptr<const core::CursorPath> path;
        int track = 0;
        int slot = 0; // where its picture is placed (core::placementSlot)
        std::int64_t startNs = 0;
        std::int64_t inNs = 0;
        std::int64_t durationNs = 0;
        double speed = 1.0;
        core::CursorStyle style;
        std::vector<core::Keyframe> keyframes{}; // the clip's, so the cursor moves with its picture
    };
    std::vector<CursorClip> cursorClips_; // read by the renderer while the GUI thread is blocked
    std::map<QString, std::shared_ptr<const core::CursorPath>> cursorLogs_; // parsed once per file
    QVariantList captions_;
    struct CaptionClip {
        std::int64_t startNs = 0;
        std::int64_t endNs = 0;
        std::string text;
    };
    std::vector<CaptionClip> captionClips_; // read by the renderer while the GUI thread is blocked

    // Sound: a mixer and an output made on play() and every jump while playing, dropped on pause.
    void startSound(std::int64_t atNs);
    void stopSound();
    QVariantList sounds_;
    std::vector<media::MixClip> mixClips_;
    std::vector<std::int64_t> clickNs_; // click sounds (cursor style clickSound), on the timeline
    std::vector<bool> ducked_; // parallel to mixClips_
    std::int64_t soundEndNs_ = 0;       // where the last sound ends: playback runs at least that long
    std::shared_ptr<std::atomic<bool>> muted_ = std::make_shared<std::atomic<bool>>(false);
    std::unique_ptr<media::AudioOutput> audioOut_;
    std::int64_t audioLatencyNs_ = 0;   // the picture waits this long after play so the two line up
    Clock::time_point audioStarted_{};
    QString audioStatus_;
    ProjectController* project_ = nullptr;
    double viewScale_ = 1;
    QPointF viewCenter_{core::kCanvasWidth / 2, core::kCanvasHeight / 2};
    QRectF lastFrame_{0, 0, core::kCanvasWidth, core::kCanvasHeight}; // to refit the view when it changes
};

} // namespace canawesome::app
