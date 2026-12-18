// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "PreviewItem.hpp"

#include "ExportController.hpp"
#include "ProjectController.hpp"

#include "canawesome/media/AudioOutput.hpp"

#include "canawesome/core/Filters.hpp"
#include "canawesome/render/Layout.hpp"

#include "canawesome/plugins/CursorShapes.hpp"
#include "canawesome/render/MouseActions.hpp"
#include "canawesome/plugins/CaptionShapes.hpp"
#include "canawesome/plugins/LookShapes.hpp"
#include "canawesome/render/Blur.hpp"
#include "canawesome/plugins/Plugin.hpp"
#include "canawesome/render/Compositor.hpp"
#include "canawesome/render/ShapeRenderer.hpp"
#include "canawesome/render/Sprites.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <QQuickWindow>
#include <QScreen>
#include <rhi/qrhi.h>

#include <algorithm>
#include <tuple>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <random>
#include <stdexcept>

namespace canawesome::app {

namespace {

// [{at (s in the file), x, y, scale, opacity, rotation}] from ProjectController, as core keyframes.
std::vector<core::Keyframe> keyframesFrom(const QVariant& v)
{
    std::vector<core::Keyframe> out;
    for (const QVariant& k : v.toList()) {
        const QVariantMap m = k.toMap();
        core::Keyframe f;
        f.at = static_cast<core::Micros>(std::llround(m.value(QStringLiteral("at")).toDouble() * 1e6));
        f.motion = {m.value(QStringLiteral("x"), 0.0).toDouble(), m.value(QStringLiteral("y"), 0.0).toDouble(),
                    m.value(QStringLiteral("scale"), 1.0).toDouble(), m.value(QStringLiteral("opacity"), 1.0).toDouble(),
                    m.value(QStringLiteral("rotation"), 0.0).toDouble(), m.value(QStringLiteral("sx"), 1.0).toDouble(),
                    m.value(QStringLiteral("sy"), 1.0).toDouble()};
        const QVariantList corners = m.value(QStringLiteral("corners")).toList();
        if (corners.size() == 8)
            for (int i = 0; i < 8; ++i)
                f.motion.corners[static_cast<std::size_t>(i)] = std::clamp(corners[i].toDouble(), -core::kMaxCornerPull, core::kMaxCornerPull);
        f.ease = core::easeFrom(m.value(QStringLiteral("ease")).toString().toStdString());
        out.push_back(f);
    }
    return out;
}

std::int64_t toNs(PreviewItem::Clock::duration d)
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(d).count();
}

// The parameters of callout `i` of `count`: spread over the canvas, each pointing somewhere nearby and
// popping in at its own time in the first two seconds. Seeded, so every run draws the same scene.
std::string calloutParams(int i, std::mt19937& rng)
{
    std::uniform_real_distribution<double> x(180, 1740), y(80, 1000), off(-220, 220);
    static constexpr std::array<const char*, 6> labels = {"Click here", "Save", "New layer", "Export", "Zoom", "Undo"};
    static constexpr std::array<const char*, 5> colors = {"#ffcc33", "#5ec8ff", "#ff7a7a", "#8ef08a", "#d3a6ff"};
    const double cx = x(rng), cy = y(rng);
    QJsonObject o;
    o[QStringLiteral("text")] = QString::fromLatin1(labels[static_cast<std::size_t>(i) % labels.size()]);
    o[QStringLiteral("x")] = cx;
    o[QStringLiteral("y")] = cy;
    o[QStringLiteral("targetX")] = std::clamp(cx + off(rng), 0.0, 1920.0);
    o[QStringLiteral("targetY")] = std::clamp(cy + off(rng), 0.0, 1080.0);
    o[QStringLiteral("color")] = QString::fromLatin1(colors[static_cast<std::size_t>(i) % colors.size()]);
    o[QStringLiteral("size")] = 24 + (i % 4) * 6;
    return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

} // namespace

class PreviewRenderer : public QQuickRhiItemRenderer {
public:
    void initialize(QRhiCommandBuffer*) override
    {
        if (compositor_ == nullptr || compositorRhi_ != rhi()) {
            compositor_ = std::make_unique<render::Compositor>(rhi());
            shapes_ = std::make_unique<render::ShapeRenderer>(rhi());
            captionRenderer_ = std::make_unique<render::ShapeRenderer>(rhi());
            backgroundRenderer_ = std::make_unique<render::ShapeRenderer>(rhi());
            effects_.reset();
            compositorRhi_ = rhi();
        }
    }

    void synchronize(QQuickRhiItem* rhiItem) override
    {
        auto* item = static_cast<PreviewItem*>(rhiItem);
        // Playback time starts at the first refresh after play(), so later refreshes land on whole periods.
        if (item->playStartPending_) {
            item->baseTime_ = PreviewItem::Clock::now();
            // With sound, the picture starts when the first sample is heard.
            if (item->audioOut_) {
                item->baseTime_ = std::max(item->baseTime_, item->audioStarted_ + std::chrono::nanoseconds(item->audioLatencyNs_));
            }
            item->playStartPending_ = false;
        }
        const std::int64_t t = item->playheadNs();
        const QSize px = renderTarget() != nullptr ? renderTarget()->pixelSize() : QSize(1, 1);
        // The 16:9 canvas where the view puts it: letterboxed at scale 1, smaller or larger around it.
        const QRectF projectFrame = item->frame();
        const QRectF whole = PreviewItem::viewRect(QSizeF(px), item->viewScale_, item->viewCenter_, projectFrame);
        QSizeF canvas = whole.size();
        QPointF origin = whole.topLeft();
        // Zoomed out or moved, or a frame smaller than the canvas: what lies off the frame shows too (the
        // pasteboard; the editor dims it).
        const double k = whole.width() / core::kCanvasWidth;
        const QRectF frameOnScreen(origin + projectFrame.topLeft() * k, projectFrame.size() * k);
        const bool pasteboard = !frameOnScreen.contains(QRectF(QPointF(0, 0), QSizeF(px)).adjusted(1, 1, -1, -1));
        // The project's look: the picture set in on a background, with rounded corners.
        const core::Look frameLook = item->project_ != nullptr ? core::lookOf(item->project_->rendered().look) : core::Look();
        backgroundCanvas_ = QRectF(origin, canvas);
        backgroundShapes_.clear();
        plugins::appendBackgroundShapes(backgroundShapes_, frameLook);
        const double unit = canvas.width() / core::kCanvasWidth;
        if (frameLook.active()) {
            const auto inner = frameLook.inner();
            origin += QPointF(inner[0] * unit, inner[1] * unit);
            canvas = QSizeF(inner[2] * unit, inner[3] * unit);
        }

        layers_.clear();
        bool allCover = !item->tracks_.empty();
        std::lock_guard lock(item->logMutex);
        auto& log = item->log;
        ++log.syncs;
        if (item->playing_) ++log.playingSyncs;
        log.distinctFrames.resize(item->tracks_.size());
        lastShown_.resize(item->tracks_.size());
        // The frames on screen when a jump started, to tell when every track first shows something new.
        if (item->seekId_ != seenSeekId_) {
            seenSeekId_ = item->seekId_;
            beforeSeek_ = lastShown_;
        }
        bool allResponded = !item->tracks_.empty();
        // Where each picture is, for the editor's handles (picturesChanged): in picture pixels (1920 across the
        // canvas the pictures are placed on), with what turns those into item coordinates.
        faceLayers_.clear();
        // The faces found in a clip (clip.set-faces), for face effects.
        const auto facesOf = [&](const QString& id) -> const core::Json* {
            if (item->project_ == nullptr || item->filterClips_.empty()) return nullptr;
            const std::string want = id.toStdString();
            for (const auto& tr : item->project_->rendered().tracks)
                for (const auto& c : tr.clips)
                    if (c.id == want) return c.params.is_object() && c.params.contains("faces") ? &c.params : nullptr;
            return nullptr;
        };
        QVariantList pictures;
        const double pictureUnit = canvas.width() / core::kCanvasWidth;
        const auto toPicture = [&](QPointF o) { return QPointF((o.x() - origin.x()) / pictureUnit, (o.y() - origin.y()) / pictureUnit); };
        for (std::size_t i = 0; i < item->tracks_.size(); ++i) {
            // A clip off the playhead draws nothing; its source waits on its first (or last) frame.
            if (!item->showing(i, t)) continue;
            if (item->tracks_[i] == nullptr) { // not open yet (it opens as the playhead nears it)
                allCover = false;
                allResponded = false;
                continue;
            }
            const std::int64_t st = item->sourceTime(i, t);
            const auto& place = item->placements_[i];
            render::Layer l = render::placeTrack(static_cast<std::size_t>(place.track), canvas, origin);
            if (!place.keyframes.empty()) render::applyMotion(l, core::motionAt(place.keyframes, st / 1000), canvas.width() / core::kCanvasWidth);
            if (const auto look = core::clipLookAt(place.startNs, place.durationNs, place.transitionIn, place.transitionInNs,
                                                   place.extendNs, place.transitionOut, t, place.exitType, place.exitNs)) {
                render::applyTransition(l, *look, canvas);
            }
            l.frame = item->tracks_[i]->frameAt(st);
            render::fitToFrame(l);
            if (const core::Json* fp = l.frame != nullptr ? facesOf(place.clipId) : nullptr) {
                auto found = core::facesAt(*fp, static_cast<double>(st) / 1e9);
                if (!found.empty()) faceLayers_.push_back({l.rect, std::move(found)});
            }
            render::applyCrop(l, place.crop);
            render::applyShape(l, place.shape);
            render::applyBorder(l, place.border);
            render::applyKey(l, place.chromaKey);
            render::applyAdjust(l, place.adjust);
            l.track = place.trackIndex;
            const bool current = l.frame != nullptr && media::covers(*l.frame, st);
            allCover = allCover && current;
            allResponded = allResponded && l.frame != nullptr &&
                           (current || i >= beforeSeek_.size() || l.frame != beforeSeek_[i]);
            if (item->playing_) {
                if (!current) ++log.notCovered;
                if (l.frame != nullptr && l.frame != lastShown_[i]) ++log.distinctFrames[i];
            }
            lastShown_[i] = l.frame;
            if (l.frame != nullptr) {
                render::Layer still = render::placeTrack(static_cast<std::size_t>(place.track), canvas, origin);
                const QPointF c0 = toPicture(still.rect.center());
                still.frame = l.frame;
                render::fitToFrame(still);
                render::applyCrop(still, place.crop);
                render::applyShape(still, place.shape);
                const QPointF c1 = toPicture(still.rect.center());
                const QPointF cd = toPicture(l.rect.center());
                QVariantList warp;
                for (float v : l.warp) warp.push_back(v);
                pictures.push_back(QVariantMap{
                    {QStringLiteral("clip"), place.clipId},
                    {QStringLiteral("track"), place.trackIndex},
                    {QStringLiteral("cx"), cd.x()}, {QStringLiteral("cy"), cd.y()},
                    {QStringLiteral("w"), l.rect.width() / pictureUnit}, {QStringLiteral("h"), l.rect.height() / pictureUnit},
                    {QStringLiteral("rotation"), l.rotationDeg},
                    {QStringLiteral("warp"), warp},
                    {QStringLiteral("c0x"), c0.x()}, {QStringLiteral("c0y"), c0.y()},
                    {QStringLiteral("c1x"), c1.x()}, {QStringLiteral("c1y"), c1.y()},
                    {QStringLiteral("w1"), still.rect.width() / pictureUnit}, {QStringLiteral("h1"), still.rect.height() / pictureUnit},
                    {QStringLiteral("crop"), QVariantList{place.crop.left, place.crop.top, place.crop.right, place.crop.bottom}},
                    // The picture's own size in pixels, for Return to Original Size.
                    {QStringLiteral("nw"), l.frame->width}, {QStringLiteral("nh"), l.frame->height},
                });
            }
            layers_.push_back(std::move(l));
        }
        if (!item->playing_ && log.seekFirstId != item->seekId_ && allResponded) {
            log.seekFirstId = item->seekId_;
            log.firstSwapPending = true;
        }
        if (!item->playing_ && log.seekShownId != item->seekId_ && allCover) {
            log.seekShownId = item->seekId_;
            log.seekShownSync = PreviewItem::Clock::now();
            log.swapPending = true;
        }
        if (frameLook.radius > 0) {
            for (auto& l : layers_) l.radius = std::max(l.radius, static_cast<float>(frameLook.radius * unit));
        }
        {
            // Blur annotations: the picture under each, pixelated.
            std::vector<render::BlurRegion> blurs;
            const double seconds = static_cast<double>(t) / 1e9;
            for (const QVariant& v : item->overlays_) {
                const QVariantMap o = v.toMap();
                if (o.value(QStringLiteral("plugin")).toString() != QStringLiteral("blur")) continue;
                const double begin = o.value(QStringLiteral("start")).toDouble();
                if (seconds < begin || seconds >= begin + o.value(QStringLiteral("duration")).toDouble()) continue;
                const QVariantMap bp = o.value(QStringLiteral("params")).toMap();
                blurs.push_back({QRectF(bp.value(QStringLiteral("x"), 760).toDouble(), bp.value(QStringLiteral("y"), 390).toDouble(),
                                        bp.value(QStringLiteral("w"), 400).toDouble(), bp.value(QStringLiteral("h"), 300).toDouble()),
                                 std::max(2.0, bp.value(QStringLiteral("block"), 24).toDouble()), o.value(QStringLiteral("track")).toInt()});
            }
            render::addBlurLayers(layers_, blurs, QRectF(origin, canvas));
        }
        runPlugins(item, t, log);
        addCursors(item, t, origin, canvas.width() / core::kCanvasWidth);
        canvas_ = QRectF(origin, canvas);
        wholeCanvas_ = canvas_;
        captionShapes_.clear();
        for (const auto& c : item->captionClips_)
            if (t >= c.startNs && t < c.endNs) plugins::appendCaptionShapes(captionShapes_, c.text, frameLook.captions);
        // Zoom: the view fills the letterboxed canvas, callouts included, and nothing spills past it. With
        // the pasteboard showing, everything draws wherever it is placed, off the frame too.
        clip_ = canvas_.toAlignedRect();
        core::ZoomMap zoom;
        zoom.left = origin.x();
        zoom.top = origin.y();
        zoom.unit = canvas.width() / core::kCanvasWidth;
        zoom.view = core::zoomViewAt(item->zoomRegions_, t);
        {
            // Picture pixels to item coordinates: placed on the canvas, then any zoom, then device pixels.
            const double dpr = item->width() > 0 ? px.width() / item->width() : 1.0;
            const auto mx = [&](double x) { return zoom.view.whole() ? x : zoom.mapX(x); };
            const auto my = [&](double y) { return zoom.view.whole() ? y : zoom.mapY(y); };
            const double bx = mx(origin.x()), by = my(origin.y());
            const QVariantList map{(mx(origin.x() + pictureUnit) - bx) / dpr, bx / dpr, (my(origin.y() + pictureUnit) - by) / dpr, by / dpr};
            if (map != item->picturesMap_ || pictures != item->pictures_) {
                item->picturesMap_ = map;
                item->pictures_ = pictures;
                QMetaObject::invokeMethod(item, &PreviewItem::picturesChanged, Qt::QueuedConnection);
            }
        }
        if (!zoom.view.whole()) {
            const auto map = [&zoom](const QRectF& r) {
                return QRectF(QPointF(zoom.mapX(r.left()), zoom.mapY(r.top())), QPointF(zoom.mapX(r.right()), zoom.mapY(r.bottom())));
            };
            for (auto& l : layers_) l.rect = map(l.rect);
            canvas_ = map(canvas_);
            for (auto& f : faceLayers_) f.rect = map(f.rect);
        } else if (pasteboard) {
            clip_ = QRect(QPoint(0, 0), px);
        }
        // Filter clips on the playhead (Effects.hpp). Callouts and cursors count as being on the top overlay track.
        steps_.clear();
        useEffects_ = !item->filterClips_.empty() && item->project_ != nullptr;
        if (useEffects_) {
            steps_ = render::filterStepsAt(item->filterClips_, core::trackKinds(item->project_->rendered()), t);
            shapesTrack_ = 0;
            for (const auto& l : layers_) shapesTrack_ = std::max(shapesTrack_, l.track);
            for (const QVariant& v : item->overlays_) shapesTrack_ = std::max(shapesTrack_, v.toMap().value(QStringLiteral("track")).toInt());
            std::stable_sort(layers_.begin(), layers_.end(), [](const render::Layer& a, const render::Layer& b) { return a.track < b.track; });
            frameOnScreen_ = frameOnScreen.intersected(QRectF(QPointF(0, 0), QSizeF(px)));
            unit_ = k;
        }
        log.uploadedFrames = compositor_ != nullptr ? compositor_->uploadedFrames() : 0;
        log.uploadedBytes = compositor_ != nullptr ? compositor_->uploadedBytes() : 0;
    }

    void render(QRhiCommandBuffer* cb) override
    {
        QRhiResourceUpdateBatch* updates = rhi()->nextResourceUpdateBatch();
        compositor_->setClip(clip_);
        shapes_->setClip(clip_);
        captionRenderer_->setClip(clip_);
        if (useEffects_) {
            if (effects_ == nullptr) effects_ = std::make_unique<render::Effects>(rhi());
            QRhiRenderTarget* scene = effects_->sceneTarget(renderTarget()->pixelSize());
            compositor_->prepare(updates, scene, layers_);
            shapes_->prepare(updates, scene, shapeList_, canvas_);
            captionRenderer_->prepare(updates, scene, captionShapes_, wholeCanvas_);
            backgroundRenderer_->prepare(updates, scene, backgroundShapes_, backgroundCanvas_);
            render::SceneParts parts;
            parts.background = backgroundRenderer_.get();
            parts.compositor = compositor_.get();
            parts.shapes = shapes_.get();
            parts.captions = captionRenderer_.get();
            parts.layers = layers_;
            parts.shapesTrack = shapesTrack_;
            parts.clear = QColor(18, 18, 20);
            parts.frame = frameOnScreen_;
            parts.unit = unit_;
            parts.faces = render::faceUniforms(faceLayers_, frameOnScreen_);
            effects_->render(cb, updates, parts, steps_, renderTarget());
            return;
        }
        compositor_->prepare(updates, renderTarget(), layers_);
        shapes_->prepare(updates, renderTarget(), shapeList_, canvas_);
        captionRenderer_->prepare(updates, renderTarget(), captionShapes_, wholeCanvas_);
        backgroundRenderer_->prepare(updates, renderTarget(), backgroundShapes_, backgroundCanvas_);
        cb->beginPass(renderTarget(), QColor(18, 18, 20), {1.0f, 0}, updates);
        backgroundRenderer_->draw(cb, renderTarget()->pixelSize());
        compositor_->draw(cb, renderTarget()->pixelSize());
        shapes_->draw(cb, renderTarget()->pixelSize());
        captionRenderer_->draw(cb, renderTarget()->pixelSize());
        cb->endPass();
    }

private:
    // Plugins live on the render thread: they are created and called here only, while the GUI thread
    // waits in synchronize, so a script always runs on the thread whose stack its interpreter measures.
    void runPlugins(PreviewItem* item, std::int64_t t, PreviewItem::RenderLog& log)
    {
        // One plugin per name (callout, step, highlight, arrow ...), loaded from the plugins folder next to the
        // executable the first time a clip uses it. Any change makes fresh instances (a plugin has no way to drop
        // one), in timeline order, so later tracks draw over earlier ones as in the export.
        if (item->callouts_ != calloutCount_ || item->overlaysVersion_ != seenOverlays_) {
            calloutCount_ = item->callouts_;
            seenOverlays_ = item->overlaysVersion_;
            plugins_.clear();
            instances_.clear();
            const QDir folder(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("plugins")));
            auto pluginFor = [&](const QString& name) -> plugins::Plugin* {
                auto& slot = plugins_[name.toStdString()];
                if (!slot) {
                    // A built-in first, else one the user added (plugins.install).
                    const QString own = folder.filePath(name);
                    slot = plugins::Plugin::loadFolder(
                        (QDir(own).exists() ? own : QDir(ExportController::userPluginsDir()).filePath(name)).toStdWString());
                }
                return slot.get();
            };
            try {
                std::mt19937 rng(5);
                std::uniform_real_distribution<double> start(0, 2);
                for (int i = 0; i < calloutCount_; ++i) {
                    plugins::Plugin* callout = pluginFor(QStringLiteral("callout"));
                    instances_.push_back({callout, callout->addInstance(calloutParams(i, rng)), start(rng)});
                }
            } catch (const std::exception& e) {
                log.pluginError = e.what();
            }
            for (const QVariant& v : item->overlays_) {
                const QVariantMap o = v.toMap();
                const QString name = o.value(QStringLiteral("plugin")).toString();
                // Only plain names: a clip cannot reach outside the plugins folder.
                if (name == QStringLiteral("blur")) continue; // drawn by the compositor, not a script
                if (name.isEmpty() || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) || name.contains(QLatin1Char('.'))) continue;
                try {
                    plugins::Plugin* plugin = pluginFor(name);
                    // Plugins are told how long their clip is (clipDuration, seconds), for animations over its length.
                    QVariantMap withLength = o.value(QStringLiteral("params")).toMap();
                    withLength.insert(QStringLiteral("clipDuration"), o.value(QStringLiteral("duration")).toDouble());
                    const QByteArray params = QJsonDocument(QJsonObject::fromVariantMap(withLength)).toJson(QJsonDocument::Compact);
                    const double begin = o.value(QStringLiteral("start")).toDouble();
                    Instance inst{plugin, plugin->addInstance(params.toStdString()), begin};
                    inst.endSeconds = begin + o.value(QStringLiteral("duration")).toDouble();
                    inst.inSeconds = o.value(QStringLiteral("in")).toDouble();
                    instances_.push_back(inst);
                } catch (const std::exception& e) {
                    log.pluginError = name.toStdString() + ": " + e.what(); // that clip is left out; the rest still draw
                    plugins_.erase(name.toStdString());
                }
            }
        }
        shapeList_.clear();
        if (instances_.empty()) return;
        const double seconds = static_cast<double>(t) / 1e9;
        const auto start = std::chrono::steady_clock::now();
        for (const auto& inst : instances_) {
            if (seconds < inst.startSeconds || seconds >= inst.endSeconds) continue; // a clip off the playhead
            const std::size_t first = shapeList_.size();
            if (!inst.plugin->render(inst.id, seconds - inst.startSeconds + inst.inSeconds, shapeList_)) {
                ++log.pluginFailures;
                log.pluginError = inst.plugin->lastError();
            }
            plugins::fadeOverlayOut(shapeList_, first, inst.endSeconds - seconds, inst.endSeconds - inst.startSeconds);
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (item->playing_) {
            ++log.pluginSyncs;
            log.pluginMs += ms;
            log.pluginMaxMs = std::max(log.pluginMaxMs, ms);
        }
        log.shapes = shapeList_.size();
        if (shapes_ != nullptr) log.shapeDrawCalls = shapes_->lastDrawCalls();
    }

    // Mouse actions over their screen clips, under the callouts.
    void addCursors(PreviewItem* item, std::int64_t t, QPointF origin, double unit)
    {
        cursorShapes_.clear();
        if (item->cursorClips_.empty()) return;
        std::vector<plugins::CursorSprite> sprites;
        // The screen clips on the timeline, as the pictures are placed (hidden ones are not among them).
        std::map<QString, render::MouseHost> hosts;
        for (const auto& place : item->placements_) {
            render::MouseHost h;
            h.slot = static_cast<std::size_t>(std::max(place.track, 0));
            h.startNs = place.startNs;
            h.inNs = place.inNs;
            h.durationNs = place.durationNs;
            h.speed = place.speed;
            h.transitionIn = place.transitionIn;
            h.transitionInNs = place.transitionInNs;
            h.extendNs = place.extendNs;
            h.transitionOut = place.transitionOut;
            h.exitType = place.exitType;
            h.exitNs = place.exitNs;
            h.keyframes = &place.keyframes;
            h.crop = place.crop;
            h.shape = place.shape;
            hosts.emplace(place.clipId, std::move(h));
        }
        std::vector<const render::MouseHost*> on;
        for (const auto& c : item->cursorClips_) {
            if (!c.style.show || t < c.startNs || t >= c.startNs + c.durationNs) continue;
            on.clear();
            for (const QString& id : c.hosts)
                if (const auto it = hosts.find(id); it != hosts.end()) on.push_back(&it->second);
            if (on.empty() && !c.hosts.empty()) continue; // its screen clips are all hidden
            const std::int64_t rtNs = render::mouseSourceNs(c.startNs, c.inNs, c.speed, t);
            const plugins::CursorPlacement place = render::placeMouse(on, t, c.path->aspect);
            if (!place.map) continue;
            const core::Micros rt = rtNs / 1000;
            const core::CursorState cursor = core::cursorAt(*c.path, rt, c.style.smooth);
            const auto rings = core::clickRingsAt(*c.path, rt);
            plugins::appendCursorShapes(cursorShapes_, cursor, rings, core::clickRingsAt(*c.path, rt, true), c.style, place);
            sprites.clear();
            plugins::appendCursorSprites(sprites, cursor, rings, c.style, static_cast<double>(t - c.startNs) / 1e9, place);
            render::addSpriteLayers(layers_, sprites, sprites_, origin, unit, c.track);
        }
        if (!cursorShapes_.empty()) shapeList_.insert(shapeList_.begin(), cursorShapes_.begin(), cursorShapes_.end());
    }

    struct Instance {
        plugins::Plugin* plugin;
        int id;
        double startSeconds;
        double endSeconds = std::numeric_limits<double>::infinity(); // the bench's callouts never end
        double inSeconds = 0;
    };
    std::unique_ptr<render::ShapeRenderer> shapes_;
    std::unique_ptr<render::ShapeRenderer> captionRenderer_; // captions: on the whole canvas, never zoomed
    std::vector<plugins::Shape> captionShapes_;
    std::unique_ptr<render::ShapeRenderer> backgroundRenderer_; // the look's background, behind the picture
    std::vector<plugins::Shape> backgroundShapes_;
    QRectF backgroundCanvas_;
    QRectF wholeCanvas_;
    std::map<std::string, std::unique_ptr<plugins::Plugin>> plugins_;
    std::vector<Instance> instances_;
    int calloutCount_ = 0;
    int seenOverlays_ = 0;
    std::vector<plugins::Shape> shapeList_;
    std::vector<plugins::Shape> cursorShapes_;
    QRectF canvas_;
    QRect clip_;
    std::unique_ptr<render::Compositor> compositor_;
    std::unique_ptr<render::Effects> effects_;
    render::SpriteFrames sprites_; // cursor and click pictures
    bool useEffects_ = false;
    std::vector<render::FilterStep> steps_;
    int shapesTrack_ = 0;
    QRectF frameOnScreen_;
    double unit_ = 1;
    QRhi* compositorRhi_ = nullptr;
    std::vector<render::Layer> layers_;
    std::vector<render::FaceLayer> faceLayers_;
    std::vector<std::shared_ptr<const media::DecodedFrame>> lastShown_;
    std::vector<std::shared_ptr<const media::DecodedFrame>> beforeSeek_;
    std::uint64_t seenSeekId_ = 0;
};

PreviewItem::PreviewItem(QQuickItem* parent) : QQuickRhiItem(parent)
{
    connect(this, &QQuickItem::windowChanged, this, [this](QQuickWindow* w) {
        if (w == nullptr) return;
        // Once per presented frame, back on the GUI thread: advance the playhead and ask for the next frame.
        // (An update() from afterAnimating does not schedule another frame with the threaded render loop.)
        connect(w, &QQuickWindow::frameSwapped, this, &PreviewItem::onFrame, Qt::QueuedConnection);
        // Emitted on the render thread after each frame is presented.
        connect(
            w, &QQuickWindow::frameSwapped, this,
            [this] {
                const auto now = Clock::now();
                std::lock_guard lock(logMutex);
                log.swaps.push_back(now);
                if (log.firstSwapPending) {
                    log.seekFirstSwap = now;
                    log.firstSwapPending = false;
                }
                if (log.swapPending) {
                    log.seekShownSwap = now;
                    log.swapPending = false;
                }
            },
            Qt::DirectConnection);
    });
}

PreviewItem::~PreviewItem()
{
    stopSound();
}

QQuickRhiItemRenderer* PreviewItem::createRenderer()
{
    return new PreviewRenderer;
}

void PreviewItem::setSources(const QStringList& paths)
{
    if (paths == paths_ && clips_.isEmpty()) return;
    QVariantList clips;
    for (qsizetype i = 0; i < paths.size() && i < 4; ++i) {
        clips.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("file%1").arg(i)},
                                 {QStringLiteral("path"), paths[i]},
                                 {QStringLiteral("track"), static_cast<int>(i)}});
    }
    setClips(clips);
    clips_.clear(); // whole files: report them through sources only
    paths_ = paths;
}

void PreviewItem::setZooms(const QVariantList& zooms)
{
    if (zooms == zooms_) return;
    zooms_ = zooms;
    zoomRegions_.clear();
    for (const QVariant& v : zooms) {
        const QVariantMap m = v.toMap();
        core::ZoomRegion z;
        z.startNs = static_cast<std::int64_t>(m.value(QStringLiteral("start")).toDouble() * 1e9);
        z.endNs = z.startNs + static_cast<std::int64_t>(m.value(QStringLiteral("duration")).toDouble() * 1e9);
        z.scale = m.value(QStringLiteral("scale"), 2.0).toDouble();
        z.x = m.value(QStringLiteral("x"), core::kCanvasWidth / 2).toDouble();
        z.y = m.value(QStringLiteral("y"), core::kCanvasHeight / 2).toDouble();
        z.ease = m.value(QStringLiteral("ease"), 0.4).toDouble();
        zoomRegions_.push_back(z);
    }
    emit zoomsChanged();
    update();
}

void PreviewItem::setCursors(const QVariantList& cursors)
{
    if (cursors == cursors_) return;
    cursors_ = cursors;
    cursorClips_.clear();
    const auto ns = [](const QVariant& v) { return static_cast<std::int64_t>(std::llround(v.toDouble() * 1e9)); };
    for (const QVariant& v : cursors) {
        const QVariantMap m = v.toMap();
        const QString logPath = m.value(QStringLiteral("log")).toString();
        auto [it, fresh] = cursorLogs_.try_emplace(logPath);
        if (fresh) {
            QFile f(logPath);
            try {
                if (f.open(QIODevice::ReadOnly)) it->second = std::make_shared<const core::CursorPath>(core::parseCursorPath(f.readAll().toStdString()));
            } catch (const std::exception&) {
                // Not an input log: no cursor for it.
            }
        }
        if (it->second == nullptr || it->second->empty()) continue;
        CursorClip c;
        c.path = it->second;
        c.track = m.value(QStringLiteral("track")).toInt();
        for (const QVariant& h : m.value(QStringLiteral("hosts")).toList()) c.hosts.push_back(h.toString());
        c.startNs = ns(m.value(QStringLiteral("start")));
        c.inNs = ns(m.value(QStringLiteral("in")));
        c.durationNs = ns(m.value(QStringLiteral("duration")));
        c.speed = m.value(QStringLiteral("speed"), 1.0).toDouble();
        c.style.show = m.value(QStringLiteral("show"), true).toBool();
        c.style.scale = m.value(QStringLiteral("scale"), 1.0).toDouble();
        c.style.smooth = m.value(QStringLiteral("smooth"), 0.0).toDouble();
        c.style.rings = m.value(QStringLiteral("clickRings"), true).toBool();
        c.style.highlight = m.value(QStringLiteral("highlight"), false).toBool();
        c.style.spotlight = m.value(QStringLiteral("spotlight"), false).toBool();
        core::CursorStyle::parseHex(m.value(QStringLiteral("cursorColor")).toString().toStdString(), c.style.cursorRgb);
        core::CursorStyle::parseHex(m.value(QStringLiteral("clickColor")).toString().toStdString(), c.style.clickRgb);
        core::CursorStyle::parseHex(m.value(QStringLiteral("rightClickColor")).toString().toStdString(), c.style.rightRgb);
        c.style.rightClicks = m.value(QStringLiteral("rightClicks"), true).toBool();
        if (const std::string shape = m.value(QStringLiteral("cursorShape")).toString().toStdString(); core::knownShape(shape, false)) c.style.cursorShape = shape;
        if (const std::string shape = m.value(QStringLiteral("clickShape")).toString().toStdString(); core::knownShape(shape, true)) c.style.clickShape = shape;
        if (const std::string shape = m.value(QStringLiteral("rightClickShape")).toString().toStdString(); core::knownShape(shape, true)) c.style.rightShape = shape;
        c.style.cursorImage = m.value(QStringLiteral("cursorImage")).toString().toStdString();
        c.style.clickImage = m.value(QStringLiteral("clickImage")).toString().toStdString();
        // A muted track's clicks are silent too.
        c.style.clickSound = m.value(QStringLiteral("clickSound"), false).toBool() && !m.value(QStringLiteral("muted"), false).toBool();
        cursorClips_.push_back(std::move(c));
    }
    // Click sounds go into the mix.
    std::vector<std::int64_t> clicks;
    for (const CursorClip& c : cursorClips_) {
        if (!c.style.clickSound) continue;
        for (const core::Micros t : core::clickTimes(*c.path, c.startNs / 1000, c.inNs / 1000, c.durationNs / 1000, c.speed)) clicks.push_back(t * 1000);
    }
    if (clicks != clickNs_) {
        clickNs_ = std::move(clicks);
        if (playing_) startSound(playheadNs());
    }
    emit cursorsChanged();
    update();
}

void PreviewItem::setCaptions(const QVariantList& captions)
{
    if (captions == captions_) return;
    captions_ = captions;
    captionClips_.clear();
    for (const QVariant& v : captions) {
        const QVariantMap m = v.toMap();
        CaptionClip c;
        c.startNs = static_cast<std::int64_t>(std::llround(m.value(QStringLiteral("start")).toDouble() * 1e9));
        c.endNs = c.startNs + static_cast<std::int64_t>(std::llround(m.value(QStringLiteral("duration")).toDouble() * 1e9));
        c.text = m.value(QStringLiteral("text")).toString().toStdString();
        captionClips_.push_back(std::move(c));
    }
    emit captionsChanged();
    update();
}

void PreviewItem::setOverlays(const QVariantList& overlays)
{
    if (overlays == overlays_) return;
    overlays_ = overlays;
    ++overlaysVersion_;
    emit overlaysChanged();
    update();
}

void PreviewItem::setFilters(const QVariantList& filters)
{
    if (filters == filters_) return;
    filters_ = filters;
    filterClips_.clear();
    for (const QVariant& v : filters) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("hidden")).toBool()) continue;
        render::FilterClip c;
        c.track = m.value(QStringLiteral("track")).toInt();
        c.startNs = static_cast<std::int64_t>(std::llround(m.value(QStringLiteral("start")).toDouble() * 1e9));
        c.durationNs = static_cast<std::int64_t>(std::llround(m.value(QStringLiteral("duration")).toDouble() * 1e9));
        c.params = core::Json::parse(QJsonDocument(QJsonObject::fromVariantMap(m.value(QStringLiteral("params")).toMap())).toJson(QJsonDocument::Compact).toStdString(),
                                     nullptr, false);
        filterClips_.push_back(std::move(c));
    }
    // Compile the user shaders now, off the render thread, rather than when playback reaches them.
    std::vector<std::string> codes;
    for (const render::FilterClip& c : filterClips_) {
        if (!c.params.is_object()) continue;
        for (const auto& f : c.params.value("filters", core::Json::array())) {
            try {
                for (const render::FilterPass& pass : render::filterPasses(f, 0, 1, 16.0 / 9.0))
                    if (!pass.code.empty()) codes.push_back(pass.code);
            } catch (const std::exception&) {
                // A filter the renderer cannot read is reported when it draws.
            }
        }
    }
    render::prepareUserShaders(codes);
    emit filtersChanged();
    update();
}

void PreviewItem::setClips(const QVariantList& clips)
{
    if (clips == clips_ && !clips.isEmpty()) return;
    clips_ = clips;
    paths_.clear();
    for (const QVariant& c : clips) paths_ << c.toMap().value(QStringLiteral("path")).toString();
    openSources(true);
    emit sourcesChanged();
}

std::int64_t PreviewItem::sourceTime(std::size_t i, std::int64_t t) const
{
    const Placement& p = placements_[i];
    // Past its end only while the next clip's transition shows it.
    const std::int64_t into = std::clamp(t - p.startNs, std::int64_t{0}, std::max<std::int64_t>(p.durationNs + p.extendNs - 1, 0));
    return static_cast<std::int64_t>(static_cast<double>(into) * p.speed) + p.inNs;
}

bool PreviewItem::showing(std::size_t i, std::int64_t t) const
{
    const Placement& p = placements_[i];
    return t >= p.startNs && t < p.endNs() + p.extendNs;
}

void PreviewItem::setHardware(const QString& hw)
{
    if (hw == hardware_) return;
    hardware_ = hw;
    emit hardwareChanged();
    if (!paths_.isEmpty()) openSources(false);
}

void PreviewItem::openSources(bool reuse)
{
    pause();
    const auto toNsSeconds = [](const QVariant& v) { return static_cast<std::int64_t>(std::llround(v.toDouble() * 1e9)); };
    // The clips to show, back to front.
    struct Wanted {
        Placement place;
        QString path;
    };
    std::vector<Wanted> wanted;
    for (const QVariant& v : clips_) {
        const QVariantMap c = v.toMap();
        Wanted w;
        w.path = c.value(QStringLiteral("path")).toString();
        w.place.key = c.value(QStringLiteral("id")).toString() + QLatin1Char('|') + w.path;
        w.place.clipId = c.value(QStringLiteral("id")).toString();
        w.place.track = std::clamp(c.value(QStringLiteral("slot"), c.value(QStringLiteral("track"))).toInt(), 0, 3);
        w.place.trackIndex = c.value(QStringLiteral("track")).toInt();
        w.place.startNs = toNsSeconds(c.value(QStringLiteral("start")));
        w.place.inNs = toNsSeconds(c.value(QStringLiteral("in")));
        w.place.durationNs = toNsSeconds(c.value(QStringLiteral("duration")));
        w.place.speed = c.value(QStringLiteral("speed"), 1.0).toDouble();
        w.place.transitionIn = c.value(QStringLiteral("transitionDrawn")).toString().toStdString();
        w.place.transitionInNs = toNsSeconds(c.value(QStringLiteral("transitionDuration")));
        w.place.extendNs = toNsSeconds(c.value(QStringLiteral("extend")));
        w.place.transitionOut = c.value(QStringLiteral("transitionOut")).toString().toStdString();
        w.place.exitType = c.value(QStringLiteral("exit")).toString().toStdString();
        w.place.exitNs = toNsSeconds(c.value(QStringLiteral("exitDuration")));
        w.place.keyframes = keyframesFrom(c.value(QStringLiteral("keyframes")));
        const QString flip = c.value(QStringLiteral("flip")).toString();
        w.place.crop.flipH = flip.contains(QLatin1Char('h'));
        w.place.crop.flipV = flip.contains(QLatin1Char('v'));
        if (const QVariantList crop = c.value(QStringLiteral("crop")).toList(); crop.size() == 4) {
            w.place.crop = {crop[0].toDouble(), crop[1].toDouble(), crop[2].toDouble(), crop[3].toDouble(),
                            w.place.crop.flipH, w.place.crop.flipV};
        }
        w.place.shape = c.value(QStringLiteral("shape"), QStringLiteral("rect")).toString().toStdString();
        if (const QVariantList k = c.value(QStringLiteral("key")).toList(); k.size() == 5) {
            w.place.chromaKey.rgb = {k[0].toFloat(), k[1].toFloat(), k[2].toFloat()};
            w.place.chromaKey.tolerance = k[3].toDouble();
            w.place.chromaKey.softness = k[4].toDouble();
        }
        if (const QVariantList adj = c.value(QStringLiteral("adjust")).toList(); adj.size() == 3)
            w.place.adjust = {adj[0].toDouble(), adj[1].toDouble(), adj[2].toDouble()};
        if (const QVariantList b = c.value(QStringLiteral("border")).toList(); b.size() == 4) {
            w.place.border.width = b[3].toDouble();
            w.place.border.rgb = {b[0].toFloat(), b[1].toFloat(), b[2].toFloat()};
        }
        wanted.push_back(std::move(w));
    }
    std::stable_sort(wanted.begin(), wanted.end(), [](const Wanted& a, const Wanted& b) { return a.place.trackIndex < b.place.trackIndex; });

    std::vector<std::unique_ptr<media::FrameSource>> old = std::move(tracks_);
    std::vector<Placement> oldPlaces = std::move(placements_);
    tracks_.clear();
    placements_.clear();
    sourcePaths_.clear();
    durationNs_ = soundEndNs_;
    QStringList notes;
    for (Wanted& w : wanted) {
        std::unique_ptr<media::FrameSource> source;
        for (std::size_t i = 0; reuse && i < old.size(); ++i) {
            if (old[i] != nullptr && oldPlaces[i].key == w.place.key) {
                source = std::move(old[i]);
                break;
            }
        }
        // A clip of unknown length opens now, to learn it from the file.
        if (source == nullptr && w.place.durationNs <= 0) {
            QString note;
            source = openSource(w.path, &note);
            if (!note.isEmpty()) notes << note;
            if (source == nullptr) continue;
        }
        if (source != nullptr && w.place.durationNs <= 0) w.place.durationNs = std::max<std::int64_t>(source->info().durationNs - w.place.inNs, 1);
        durationNs_ = std::max(durationNs_, w.place.endNs());
        tracks_.push_back(std::move(source));
        placements_.push_back(w.place);
        sourcePaths_.push_back(w.path);
    }
    notes.removeDuplicates();
    status_ = notes.join(QLatin1Char('\n'));
    // Old sources stop their decoders here, after the new ones have started.
    old.clear();
    // Opens up to kMaxSources, nearest the playhead first, so a short edit never opens one while it plays.
    ensureSources(std::min(basePosNs_, durationNs_), true, false);
    frameRate_ = 60;
    for (const auto& s : tracks_)
        if (s != nullptr && s->info().frameRate > 0) {
            frameRate_ = s->info().frameRate;
            break;
        }
    seek(static_cast<double>(std::min(basePosNs_, durationNs_)) / 1e9);
    emit statusChanged();
}

std::unique_ptr<media::FrameSource> PreviewItem::openSource(const QString& path, QString* note)
{
    std::unique_ptr<media::FrameSource> source;
    try {
        media::DecoderOptions opts;
        opts.hardware = hardware_.toStdString();
        // Software decoding threads per track (0: FFmpeg picks); a tuning knob for the bench.
        opts.threads = qEnvironmentVariableIntValue("CANAWESOME_DECODE_THREADS");
        source = std::make_unique<media::FrameSource>(media::VideoDecoder::open(path.toStdString(), opts));
    } catch (const std::exception& e) {
        if (note != nullptr) *note = QString::fromUtf8(e.what());
        return nullptr;
    }
    if (note != nullptr) {
        *note = QStringLiteral("%1: %2x%3 %4 fps, %5")
                    .arg(path.section(QLatin1Char('/'), -1).section(QLatin1Char('\\'), -1))
                    .arg(source->info().width)
                    .arg(source->info().height)
                    .arg(source->info().frameRate, 0, 'f', 2)
                    .arg(QString::fromStdString(source->describe()));
    }
    if (frameRate_ == 60 && source->info().frameRate > 0) frameRate_ = source->info().frameRate;
    return source;
}

void PreviewItem::ensureSources(std::int64_t t, bool fill, bool start)
{
    constexpr std::int64_t kAheadNs = 2'000'000'000; // opened this long before a clip shows
    const auto distance = [&](std::size_t i) {
        const Placement& p = placements_[i];
        const std::int64_t end = p.endNs() + p.extendNs;
        return t < p.startNs ? p.startNs - t : t >= end ? t - end + 1 : 0;
    };
    // What shows now or soon, nearest first; with `fill`, the rest after them while there is room.
    std::vector<std::tuple<bool, std::int64_t, std::size_t>> wanted; // (not wanted now, distance, index)
    std::vector<bool> isWanted(placements_.size(), false);
    for (std::size_t i = 0; i < placements_.size(); ++i) {
        const std::int64_t gap = distance(i);
        isWanted[i] = gap == 0 || (t < placements_[i].startNs && gap <= kAheadNs);
        if (isWanted[i] || fill) wanted.emplace_back(!isWanted[i], gap, i);
    }
    std::stable_sort(wanted.begin(), wanted.end());
    std::size_t open = 0;
    for (const auto& s : tracks_) open += s != nullptr ? 1 : 0;
    QStringList notes;
    bool opened = false;
    for (const auto& w : wanted) {
        const std::size_t i = std::get<2>(w);
        if (tracks_[i] != nullptr || sourcePaths_[i].isEmpty()) continue; // open, or failed to open
        // Another clip of the same file that is not wanted now hands over its decoder: a long recording cut
        // into pieces then needs only a seek, not a new decoder.
        std::size_t same = tracks_.size();
        for (std::size_t j = 0; j < tracks_.size(); ++j)
            if (tracks_[j] != nullptr && !isWanted[j] && sourcePaths_[j] == sourcePaths_[i]
                && (same == tracks_.size() || distance(j) > distance(same)))
                same = j;
        if (same != tracks_.size()) {
            tracks_[i] = std::move(tracks_[same]);
            opened = true;
            if (!start) continue;
            if (playing_) tracks_[i]->play(sourceTime(i, playheadNs()));
            else tracks_[i]->seek(sourceTime(i, t));
            continue;
        }
        if (open >= kMaxSources && !isWanted[i]) break; // filling: no room left
        if (open >= kMaxSources) {
            // Make room: close the open one farthest from the playhead that is not wanted.
            std::size_t far = tracks_.size();
            for (std::size_t j = 0; j < tracks_.size(); ++j)
                if (tracks_[j] != nullptr && !isWanted[j] && (far == tracks_.size() || distance(j) > distance(far))) far = j;
            if (far == tracks_.size()) {
                notes << QStringLiteral("The preview decodes at most %1 clips at once; more overlap here.").arg(kMaxSources);
                break;
            }
            tracks_[far].reset();
            --open;
        }
        QString note;
        tracks_[i] = openSource(sourcePaths_[i], &note);
        if (!note.isEmpty()) notes << note;
        if (tracks_[i] == nullptr) {
            sourcePaths_[i].clear(); // not tried again until the clips change
            continue;
        }
        ++open;
        opened = true;
        if (!start) continue; // the caller starts every source next
        if (playing_) tracks_[i]->play(sourceTime(i, playheadNs()));
        else tracks_[i]->seek(sourceTime(i, t));
    }
    if (opened || !notes.isEmpty()) {
        // What the open decoders are, for the bench and the status line.
        QStringList all = status_.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        all << notes;
        all.removeDuplicates();
        while (all.size() > 16) all.removeFirst();
        status_ = all.join(QLatin1Char('\n'));
        emit statusChanged();
    }
}

void PreviewItem::setCallouts(int n)
{
    n = std::clamp(n, 0, 500);
    if (n == callouts_) return;
    callouts_ = n;
    emit calloutsChanged();
    update();
}

double PreviewItem::frameRate() const
{
    return frameRate_;
}

std::int64_t PreviewItem::playheadNs() const
{
    if (!playing_ || playStartPending_) return basePosNs_;
    std::int64_t elapsed = toNs(Clock::now() - baseTime_);
    // Advance in whole display refreshes: the time each refresh samples then steps evenly, so render-thread
    // jitter cannot flip between two frames at a frame boundary (a skip followed by a repeat).
    if (refreshNs_ > 0) elapsed = (elapsed + refreshNs_ / 2) / refreshNs_ * refreshNs_;
    return std::min(durationNs_, basePosNs_ + elapsed);
}

double PreviewItem::position() const
{
    return static_cast<double>(playheadNs()) / 1e9;
}

double PreviewItem::duration() const
{
    return static_cast<double>(durationNs_) / 1e9;
}

void PreviewItem::play()
{
    if (playing_ || durationNs_ <= 0) return;
    const auto frameNs = static_cast<std::int64_t>(1e9 / frameRate());
    if (basePosNs_ >= durationNs_ - frameNs) basePosNs_ = 0;
    // Start in the middle of the current frame, so whole-refresh steps sample frames away from their edges.
    basePosNs_ = basePosNs_ / frameNs * frameNs + frameNs / 2;
    const double hz = window() != nullptr && window()->screen() != nullptr ? window()->screen()->refreshRate() : 0;
    refreshNs_ = hz >= 23 ? static_cast<std::int64_t>(1e9 / hz) : 0;
    ensureSources(basePosNs_, false, false);
    for (std::size_t i = 0; i < tracks_.size(); ++i)
        if (tracks_[i] != nullptr) tracks_[i]->play(sourceTime(i, basePosNs_));
    startSound(basePosNs_);
    baseTime_ = Clock::now();
    playStartPending_ = true;
    playing_ = true;
    emit playingChanged();
    update();
}

void PreviewItem::pause()
{
    if (!playing_) return;
    basePosNs_ = playheadNs();
    playing_ = false;
    stopSound();
    for (auto& t : tracks_)
        if (t != nullptr) t->pause();
    emit playingChanged();
    emit positionChanged();
}

void PreviewItem::seek(double seconds)
{
    const auto t = std::clamp(static_cast<std::int64_t>(seconds * 1e9), std::int64_t{0}, std::max<std::int64_t>(durationNs_ - 1, 0));
    if (playing_) {
        basePosNs_ = t;
        baseTime_ = Clock::now();
        playStartPending_ = true;
        ensureSources(t, false, false);
        for (std::size_t i = 0; i < tracks_.size(); ++i)
            if (tracks_[i] != nullptr) tracks_[i]->play(sourceTime(i, t));
        startSound(t);
    } else {
        basePosNs_ = t;
        ++seekId_;
        ensureSources(t, false, false);
        for (std::size_t i = 0; i < tracks_.size(); ++i)
            if (tracks_[i] != nullptr) tracks_[i]->seek(sourceTime(i, t));
    }
    emit positionChanged();
    update();
}

void PreviewItem::setSounds(const QVariantList& sounds)
{
    if (sounds == sounds_) return;
    sounds_ = sounds;
    mixClips_.clear();
    ducked_.clear();
    const auto ns = [](const QVariant& v) { return static_cast<std::int64_t>(std::llround(v.toDouble() * 1e9)); };
    for (const QVariant& v : sounds) {
        const QVariantMap m = v.toMap();
        media::MixClip c;
        c.path = m.value(QStringLiteral("path")).toString().toStdString();
        c.startNs = ns(m.value(QStringLiteral("start")));
        c.inNs = ns(m.value(QStringLiteral("in")));
        c.durationNs = ns(m.value(QStringLiteral("duration")));
        c.speed = m.value(QStringLiteral("speed"), 1.0).toDouble();
        c.volume = m.value(QStringLiteral("volume"), 1.0).toDouble();
        c.fadeInNs = ns(m.value(QStringLiteral("fadeIn")));
        ducked_.push_back(m.value(QStringLiteral("duck"), false).toBool());
        c.fadeOutNs = ns(m.value(QStringLiteral("fadeOut")));
        c.denoise = m.value(QStringLiteral("denoise"), 0.0).toDouble();
        c.clarity = m.value(QStringLiteral("clarity"), 0.0).toDouble();
        c.skipSpeakers = m.value(QStringLiteral("skipSpeakers"), false).toBool();
        for (const QVariant& fx : m.value(QStringLiteral("soundFx")).toList()) {
            const QVariantMap f = fx.toMap();
            if (f.value(QStringLiteral("off"), false).toBool()) continue;
            media::MixEffect one{f.value(QStringLiteral("id")).toString().toStdString(), {}};
            const QVariantMap params = f.value(QStringLiteral("params")).toMap();
            for (auto it = params.cbegin(); it != params.cend(); ++it) one.params[it.key().toStdString()] = it.value().toDouble();
            c.effects.push_back(std::move(one));
        }
        mixClips_.push_back(std::move(c));
    }
    // Sound past the last video clip plays too (over black): the timeline is as long as either.
    soundEndNs_ = 0;
    for (const auto& c : mixClips_) soundEndNs_ = std::max(soundEndNs_, c.startNs + c.durationNs);
    std::int64_t videoEnd = 0;
    for (const auto& p : placements_) videoEnd = std::max(videoEnd, p.endNs());
    if (const std::int64_t total = std::max(videoEnd, soundEndNs_); total != durationNs_) {
        durationNs_ = total;
        if (!playing_ && basePosNs_ >= durationNs_) basePosNs_ = std::max<std::int64_t>(durationNs_ - 1, 0);
        emit sourcesChanged();
    }
    // An edit while playing is heard from where the playhead is.
    if (playing_) startSound(playheadNs());
    emit soundsChanged();
}

QRectF PreviewItem::frame() const
{
    if (project_ == nullptr) return {0, 0, core::kCanvasWidth, core::kCanvasHeight};
    const core::Canvas::Rect f = project_->rendered().canvas.frame();
    return {f.x, f.y, f.w, f.h};
}

QRectF PreviewItem::frameRect() const
{
    const QRectF c = canvasRect();
    const QRectF f = frame();
    const double k = c.width() / core::kCanvasWidth;
    return {c.topLeft() + f.topLeft() * k, f.size() * k};
}

QRectF PreviewItem::viewRect(QSizeF size, double scale, QPointF center, QRectF frame)
{
    if (frame.width() <= 0 || frame.height() <= 0) frame = QRectF(0, 0, core::kCanvasWidth, core::kCanvasHeight);
    const double unit = std::min(size.width() / frame.width(), size.height() / frame.height()) * scale;
    return QRectF(size.width() / 2 - center.x() * unit, size.height() / 2 - center.y() * unit, core::kCanvasWidth * unit,
                  core::kCanvasHeight * unit);
}

void PreviewItem::setViewScale(double scale)
{
    scale = std::clamp(scale, kMinViewScale, kMaxViewScale);
    if (scale == viewScale_) return;
    viewScale_ = scale;
    emit viewChanged();
    update();
}

void PreviewItem::setViewCenterX(double x)
{
    if (x == viewCenter_.x()) return;
    viewCenter_.setX(x);
    emit viewChanged();
    update();
}

void PreviewItem::setViewCenterY(double y)
{
    if (y == viewCenter_.y()) return;
    viewCenter_.setY(y);
    emit viewChanged();
    update();
}

void PreviewItem::zoomAt(double factor, double x, double y)
{
    const QRectF before = canvasRect();
    if (before.width() <= 0) return;
    const double scale = std::clamp(viewScale_ * factor, kMinViewScale, kMaxViewScale);
    const double unitBefore = before.width() / core::kCanvasWidth;
    const QPointF under((x - before.left()) / unitBefore, (y - before.top()) / unitBefore); // canvas point under (x, y)
    const double unit = unitBefore * scale / viewScale_;
    viewScale_ = scale;
    viewCenter_ = QPointF(under.x() - (x - width() / 2) / unit, under.y() - (y - height() / 2) / unit);
    // Back at the fitted size, snap to the middle, so "fit" is exactly fit.
    if (std::abs(viewScale_ - 1) < 1e-6) viewCenter_ = frame().center();
    emit viewChanged();
    update();
}

void PreviewItem::panBy(double dx, double dy)
{
    const QRectF r = canvasRect();
    if (r.width() <= 0) return;
    const double unit = r.width() / core::kCanvasWidth;
    viewCenter_ -= QPointF(dx / unit, dy / unit);
    emit viewChanged();
    update();
}

void PreviewItem::fitView()
{
    viewScale_ = 1;
    viewCenter_ = frame().center();
    emit viewChanged();
    update();
}

void PreviewItem::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry)
{
    QQuickRhiItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) emit viewChanged();
}

void PreviewItem::setMuted(bool muted)
{
    if (muted_->exchange(muted) == muted) return;
    emit mutedChanged();
}

void PreviewItem::startSound(std::int64_t atNs)
{
    stopSound();
    if (mixClips_.empty() && clickNs_.empty()) return;
    auto mixer = std::make_shared<media::AudioMixer>(mixClips_);
    mixer->setDucked(ducked_);
    mixer->setClicks(clickNs_);
    mixer->seek(atNs);
    // Runs on the output's thread; the mixer belongs to it alone.
    auto pull = [mixer, muted = muted_](float* out, int frames) {
        mixer->mix(out, frames);
        if (muted->load()) std::fill(out, out + static_cast<std::size_t>(frames) * static_cast<std::size_t>(mixer->channels()), 0.0f);
    };
    QString status;
    try {
        // For tests: CANAWESOME_PREVIEW_AUDIO_FILE writes what would be played to a WAV file instead.
        const QString file = qEnvironmentVariable("CANAWESOME_PREVIEW_AUDIO_FILE");
        audioOut_ = file.isEmpty() ? media::AudioOutput::open(mixer->sampleRate(), mixer->channels(), pull)
                                   : media::AudioOutput::openFile(file.toStdString(), mixer->sampleRate(), mixer->channels(), pull);
        audioStarted_ = Clock::now();
        audioLatencyNs_ = audioOut_->latencyNs();
        status = QString::fromStdString(audioOut_->name());
    } catch (const std::exception& e) {
        audioOut_.reset();
        status = tr("No sound: %1").arg(QString::fromUtf8(e.what()));
    }
    if (status != audioStatus_) {
        audioStatus_ = status;
        emit audioStatusChanged();
    }
}

void PreviewItem::stopSound()
{
    audioOut_.reset(); // joins its thread
}

void PreviewItem::setProject(ProjectController* project)
{
    if (project == project_) return;
    if (project_ != nullptr || project == nullptr) return; // commands are registered once, on the first project
    project_ = project;
    emit projectChanged();
    connect(project, &ProjectController::changed, this, [this] {
        update(); // a new look redraws at once
        // A new frame (project.set-canvas): fit it.
        if (frame() != lastFrame_) {
            lastFrame_ = frame();
            fitView();
        }
    });
    core::CommandBus& bus = project->bus();
    const auto state = [this] {
        return core::Json{{"playing", playing_},
                          {"position", position()},
                          {"duration", duration()},
                          {"muted", muted()},
                          {"audio", audioStatus_.toStdString()}};
    };
    // Playback changes no project state: not undoable.
    bus.add({"preview.play", "Play the timeline in the preview, with sound (muted: true plays it silently)",
             core::Json::parse(R"({"type":"object","properties":{"muted":{"type":"boolean"}},"additionalProperties":false})"), false},
            [this, state](const core::Json& a) {
                if (a.contains("muted")) setMuted(a["muted"].get<bool>());
                play();
                if (!playing_) throw std::runtime_error("nothing to play");
                core::CommandResult r;
                r.value = state();
                return r;
            });
    bus.add({"preview.pause", "Pause the preview", core::Json::parse(R"({"type":"object","additionalProperties":false})"), false},
            [this, state](const core::Json&) {
                pause();
                core::CommandResult r;
                r.value = state();
                return r;
            });
    bus.add({"preview.seek", "Move the preview's playhead",
             core::Json::parse(R"({"type":"object","properties":{"seconds":{"type":"number","minimum":0}},"required":["seconds"],"additionalProperties":false})"), false},
            [this, state](const core::Json& a) {
                seek(a["seconds"].get<double>());
                core::CommandResult r;
                r.value = state();
                return r;
            });
    bus.add({"preview.view", "Zoom and move the editor's view of the canvas (only what the editor shows, not the video): "
                             "scale 1 fits the frame, 0.25 shows four times as much around it; x, y: the canvas point in the middle. "
                             "Returns the view and where the frame is in the preview (canvasRect, item pixels)",
             core::Json::parse(R"({"type":"object","properties":{
                 "scale":{"type":"number","minimum":0.1,"maximum":8},
                 "x":{"type":"number"},"y":{"type":"number"},
                 "fit":{"type":"boolean","default":false}},"additionalProperties":false})"),
             false},
            [this](const core::Json& a) {
                if (a.value("fit", false)) fitView();
                if (a.contains("scale")) setViewScale(a["scale"].get<double>());
                if (a.contains("x")) setViewCenterX(a["x"].get<double>());
                if (a.contains("y")) setViewCenterY(a["y"].get<double>());
                const QRectF r = canvasRect();
                const QRectF f = frameRect();
                core::CommandResult out;
                out.value = {{"scale", viewScale_}, {"x", viewCenter_.x()}, {"y", viewCenter_.y()},
                             {"canvasRect", {{"x", r.x()}, {"y", r.y()}, {"width", r.width()}, {"height", r.height()}}},
                             {"frameRect", {{"x", f.x()}, {"y", f.y()}, {"width", f.width()}, {"height", f.height()}}}};
                return out;
            });
    bus.add({"preview.status", "The preview's playhead, and where its sound goes",
             core::Json::parse(R"({"type":"object","additionalProperties":false})"), false},
            [state](const core::Json&) {
                core::CommandResult r;
                r.value = state();
                return r;
            });
}

void PreviewItem::stepFrames(int count)
{
    pause();
    const double step = 1.0 / frameRate();
    // Aim at the middle of the frame so rounding never lands on the previous one.
    const double frame = std::floor(static_cast<double>(basePosNs_) / 1e9 / step) + count;
    seek((frame + 0.5) * step);
}

void PreviewItem::onFrame()
{
    if (playing_) {
        if (playheadNs() >= durationNs_) {
            pause();
        } else {
            ensureSources(playheadNs());
        }
        emit positionChanged();
        update();
        return;
    }
    // Paused: keep presenting until every track shows the frame it was asked for.
    bool waiting = false;
    {
        std::lock_guard lock(logMutex);
        waiting = log.seekShownId != seekId_ || log.swapPending;
    }
    if (waiting) update();
}

void PreviewItem::resetLog()
{
    std::lock_guard lock(logMutex);
    const auto seekShown = log.seekShownId;
    const auto seekFirst = log.seekFirstId;
    log = RenderLog{};
    log.seekShownId = seekShown;
    log.seekFirstId = seekFirst;
}

} // namespace canawesome::app
