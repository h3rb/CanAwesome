// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "SidebarTest.hpp"

#include "PreviewItem.hpp"
#include "ProjectController.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTimer>

#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

namespace canawesome::app {

namespace {

void send(QQuickWindow* w, QEvent::Type type, QPointF pos, Qt::MouseButtons buttons)
{
    QMouseEvent e(type, pos, w->mapToGlobal(pos), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &e);
    QCoreApplication::processEvents();
}

// Moves a held button from `from` to `to` in steps.
void glide(QQuickWindow* w, QPointF from, QPointF to)
{
    const int steps = 10;
    for (int i = 1; i <= steps; ++i) send(w, QEvent::MouseMove, from + (to - from) * i / steps, Qt::LeftButton);
}

// By objectName, through the items on screen too: a list's delegates are not QObject children of the list.
QQuickItem* inItems(QQuickItem* item, const QString& name)
{
    if (item == nullptr) return nullptr;
    if (item->objectName() == name) return item;
    for (QQuickItem* child : item->childItems())
        if (QQuickItem* found = inItems(child, name)) return found;
    return nullptr;
}

QQuickItem* named(QObject* root, const QString& name)
{
    if (auto* found = root->findChild<QQuickItem*>(name)) return found;
    if (auto* w = qobject_cast<QQuickWindow*>(root)) return inItems(w->contentItem(), name);
    return nullptr;
}

QPointF centreOf(QQuickItem* item)
{
    return item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
}

int countKind(const ProjectController& p, const QString& kind)
{
    int n = 0;
    for (const QVariant& t : p.tracks()) n += t.toMap().value(QStringLiteral("kind")).toString() == kind ? 1 : 0;
    return n;
}

// The first filter clip, or overlay clip of `plugin` (with its params).
QVariantMap firstClip(const ProjectController& p, const QString& plugin)
{
    const bool filter = plugin == QLatin1String("filter");
    for (const QVariant& c : filter ? p.filters() : p.overlays())
        if (filter || c.toMap().value(QStringLiteral("plugin")).toString() == plugin) return c.toMap();
    return {};
}

} // namespace

void startSidebarTest(QQuickWindow* window, const QString& grabFolder)
{
    auto* project = window->findChild<ProjectController*>(QStringLiteral("project"));
    auto* preview = window->findChild<PreviewItem*>(QStringLiteral("preview"));
    auto* strip = named(window, QStringLiteral("timeline"));
    auto* bar = named(window, QStringLiteral("sidebar"));
    QObject* drag = window->findChild<QObject*>(QStringLiteral("paletteDrag"));
    if (project == nullptr || preview == nullptr || strip == nullptr || bar == nullptr || drag == nullptr) {
        std::fprintf(stderr, "sidebar test: the window has no project, preview, timeline, sidebar or drag\n");
        QCoreApplication::exit(1);
        return;
    }
    QPointer<QQuickWindow> w(window);
    auto failures = std::make_shared<int>(0);
    const auto check = [project, failures](const char* step, bool ok) {
        if (!ok) ++*failures;
        std::printf("%-52s %s%s%s\n", step, ok ? "ok" : "FAILED", project->error().isEmpty() ? "" : "  error: ",
                    project->error().toUtf8().constData());
        std::fflush(stdout);
    };
    const auto grab = [w, grabFolder](const char* name) {
        if (!grabFolder.isEmpty()) w->grabWindow().save(QDir(grabFolder).filePath(QString::fromLatin1(name)));
    };
    // Scene position of time `t` at `rowY` rows down the strip (0.5: the middle of the first row).
    const auto stripAt = [strip](double t, double rowY) {
        const double x = strip->property("header").toDouble() + (t - strip->property("scrollSeconds").toDouble()) * strip->property("pxPerSecond").toDouble();
        const double y = strip->property("rowsTop").toDouble() + rowY * strip->property("rowHeight").toDouble();
        return strip->mapToScene(QPointF(x, y));
    };
    const auto pictureAt = [preview](double cx, double cy) {
        const QRectF c = preview->property("canvasRect").toRectF();
        return preview->mapToScene(QPointF(c.x() + cx / 1920 * c.width(), c.y() + cy / 1080 * c.height()));
    };
    const auto chip = [window, bar](const QString& name) -> QQuickItem* {
        bar->setProperty("tab", 1);
        bar->setProperty("collapsed", false);
        QQuickItem* c = named(window, QStringLiteral("modifier:") + name);
        if (c == nullptr) return nullptr;
        // Scrolled into view: the modifiers list is a ScrollView.
        if (auto* view = named(window, QStringLiteral("sidebarModifiers"))) {
            auto* flick = view->findChild<QQuickItem*>();
            QQuickItem* content = nullptr;
            for (QQuickItem* k : view->findChildren<QQuickItem*>())
                if (k->inherits("QQuickFlickable")) { content = k; break; }
            if (content != nullptr) {
                const double y = c->mapToItem(content->property("contentItem").value<QQuickItem*>(), QPointF(0, 0)).y();
                content->setProperty("contentY", std::max(0.0, y - 60));
            }
            (void)flick;
        }
        return c;
    };
    // A press on a sidebar item, a glide to `to` and a release (or none when `release` is false).
    const auto dragFrom = [w](QQuickItem* item, QPointF to, bool release = true) {
        const QPointF from = centreOf(item);
        send(w, QEvent::MouseButtonPress, from, Qt::LeftButton);
        glide(w, from, to);
        if (release) send(w, QEvent::MouseButtonRelease, to, Qt::NoButton);
    };
    const auto mediaRow = [window, bar](const QString& name) {
        bar->setProperty("tab", 0);
        return named(window, QStringLiteral("media:") + name);
    };

    using Step = std::function<void()>;
    auto steps = std::make_shared<std::vector<Step>>();
    auto held = std::make_shared<QPointF>();
    auto before = std::make_shared<int>(0);

    steps->push_back([=] {
        check("the sidebar shows, open, on Media", bar->isVisible() && bar->width() > 200);
        int models = 0;
        for (const QVariant& m : project->mediaFiles()) models += m.toMap().value(QStringLiteral("kind")).toString() == QLatin1String("model") ? 1 : 0;
        check("a dropped .obj is staged as a 3D model, not on a track", models == 1 && project->tracks().size() == 2);
        grab("sidebar-media.png");
    });
    // Media to the timeline: held between the two tracks, a line shows where the new track goes.
    steps->push_back([=] {
        QVariantMap m;
        for (const QVariant& f : project->mediaFiles())
            if (m.isEmpty() && f.toMap().value(QStringLiteral("kind")).toString().isEmpty() && f.toMap().value(QStringLiteral("video")).toBool()) m = f.toMap();
        QQuickItem* row = mediaRow(m.value(QStringLiteral("name")).toString());
        if (row == nullptr) return check("the first file is in the Media list", false);
        *before = static_cast<int>(project->tracks().size());
        *held = stripAt(1.0, 1.0);
        dragFrom(row, *held, false);
        const QVariantMap hint = strip->property("dropHint").toMap();
        check("held between tracks: a new track at 1", hint.value(QStringLiteral("newTrackAt")).toInt() == 1);
        grab("drop-new-track.png");
    });
    steps->push_back([=] {
        send(w, QEvent::MouseButtonRelease, *held, Qt::NoButton);
        const auto tracks = project->tracks();
        check("let go: a new video track 2nd, with the clip at 1 s",
              tracks.size() == *before + 1 && tracks.value(1).toMap().value(QStringLiteral("clips")).toList().size() == 1);
    });
    // Back over the sidebar: a "no" sign, and letting go does nothing.
    // Shown and scrolled to a frame early, so the sidebar is laid out before the press.
    steps->push_back([=] { chip(QStringLiteral("Star wipe")); });
    steps->push_back([=] {
        QQuickItem* c = chip(QStringLiteral("Star wipe"));
        if (c == nullptr) return check("Star wipe is in Modifiers", false);
        *before = project->undoCount();
        *held = pictureAt(960, 540);
        dragFrom(c, *held, false);
        check("over the picture: tried for real", project->undoCount() == *before + 1);
        grab("drop-picture.png");
    });
    steps->push_back([=] {
        const QPointF back = centreOf(bar);
        glide(w, *held, back);
        *held = back;
        check("back over the sidebar: taken back, shows no", project->undoCount() == *before && !drag->property("valid").toBool()
                                                               && drag->property("zone").toString() == QLatin1String("sidebar"));
        grab("drop-abort.png");
    });
    steps->push_back([=] {
        send(w, QEvent::MouseButtonRelease, *held, Qt::NoButton);
        check("let go over the sidebar: nothing changes", project->undoCount() == *before && !drag->property("active").toBool());
    });
    // A transition on the start of a clip on the timeline.
    // Shown and scrolled to a frame early, so the sidebar is laid out before the press.
    steps->push_back([=] { chip(QStringLiteral("Cross dissolve")); });
    steps->push_back([=] {
        QQuickItem* c = chip(QStringLiteral("Cross dissolve"));
        if (c == nullptr) return check("Cross dissolve is in Modifiers", false);
        dragFrom(c, stripAt(1.2, 1.5));
        const QString id = project->tracks().value(1).toMap().value(QStringLiteral("clips")).toList().value(0).toMap().value(QStringLiteral("id")).toString();
        QString type;
        for (const QVariant& v : project->clips())
            if (v.toMap().value(QStringLiteral("id")).toString() == id) type = v.toMap().value(QStringLiteral("transition")).toString();
        std::printf("  %s: transition \"%s\", undo \"%s\"\n", id.toUtf8().constData(), type.toUtf8().constData(), project->undoText().toUtf8().constData());
        check("a transition dropped on a clip's start", type == QLatin1String("dissolve"));
    });
    // An effect transition adds its effect over the cut on the finished frame.
    // Shown and scrolled to a frame early, so the sidebar is laid out before the press.
    steps->push_back([=] { chip(QStringLiteral("Glitch")); });
    steps->push_back([=] {
        QQuickItem* c = chip(QStringLiteral("Glitch"));
        if (c == nullptr) return check("Glitch is in Modifiers", false);
        dragFrom(c, stripAt(1.2, 1.5));
        check("Glitch adds a transition filter clip", !firstClip(*project, QStringLiteral("filter")).isEmpty());
        project->undo();
    });
    // A look let go on a video clip attaches to it: a band on the clip, a layer filter on its track.
    // Shown and scrolled to a frame early, so the sidebar is laid out before the press.
    steps->push_back([=] { chip(QStringLiteral("Film noir")); });
    steps->push_back([=] {
        QQuickItem* c = chip(QStringLiteral("Film noir"));
        if (c == nullptr) return check("Film noir is in Modifiers", false);
        *held = stripAt(2.0, 0.5);
        dragFrom(c, *held, false);
        check("held on a clip: it would attach", strip->property("dropHint").toMap().value(QStringLiteral("attach")).toBool());
        grab("drop-attach.png");
    });
    steps->push_back([=] {
        send(w, QEvent::MouseButtonRelease, *held, Qt::NoButton);
        QVariantMap f;
        for (const QVariant& v : project->filters())
            if (!v.toMap().value(QStringLiteral("host")).toString().isEmpty()) f = v.toMap();
        check("let go: attached to the clip on the first track",
              !f.isEmpty() && f.value(QStringLiteral("track")).toInt() == 0 && f.value(QStringLiteral("params")).toMap().value(QStringLiteral("target")).toInt() == 0);
        check("no filter track for it", countKind(*project, QStringLiteral("filter")) == 0);
        grab("attached.png");
    });
    // Media let go over a clip goes on a new track beside it, not over it.
    steps->push_back([=] {
        QVariantMap m;
        for (const QVariant& f : project->mediaFiles())
            if (m.isEmpty() && f.toMap().value(QStringLiteral("kind")).toString().isEmpty() && f.toMap().value(QStringLiteral("video")).toBool()) m = f.toMap();
        QQuickItem* row = mediaRow(m.value(QStringLiteral("name")).toString());
        if (row == nullptr) return check("the first file is in the Media list", false);
        *before = static_cast<int>(project->tracks().size());
        *held = stripAt(2.0, 0.6);
        dragFrom(row, *held, false);
        const QVariantMap hint = strip->property("dropHint").toMap();
        check("held over a clip: a new track in front of it", hint.value(QStringLiteral("newTrackAt")).toInt() == 1);
        grab("drop-beside.png");
    });
    steps->push_back([=] {
        send(w, QEvent::MouseButtonRelease, *held, Qt::NoButton);
        check("let go: on a new track, the first track as it was",
              project->tracks().size() == *before + 1 && project->tracks().value(0).toMap().value(QStringLiteral("clips")).toList().size() == 1);
    });
    // A transition let go where the new clip overlaps the one behind it: as long as the overlap, drawn as a link.
    steps->push_back([=] { chip(QStringLiteral("Cross dissolve")); });
    steps->push_back([=] {
        QQuickItem* c = chip(QStringLiteral("Cross dissolve"));
        if (c == nullptr) return check("Cross dissolve is in Modifiers", false);
        *held = stripAt(2.3, 1.5);
        dragFrom(c, *held, false);
        const QVariantMap hint = strip->property("dropHint").toMap();
        check("held on the overlap: a transition between the two", hint.value(QStringLiteral("overlap")).toBool()
                                                                     && hint.value(QStringLiteral("backTrack")).toInt() == 0);
        grab("drop-overlap.png");
    });
    steps->push_back([=] {
        send(w, QEvent::MouseButtonRelease, *held, Qt::NoButton);
        const QVariantList links = strip->property("transitionLinks").toList();
        bool joined = false;
        for (const QVariant& l : links)
            joined = joined || (l.toMap().value(QStringLiteral("front")).toInt() == 1 && l.toMap().value(QStringLiteral("back")).toInt() == 0);
        check("let go: a link between the two tracks", joined);
    });
    steps->push_back([=] { grab("overlap-link.png"); });
    // The composite divider, under everything; then a whole-picture fade under it.
    // Shown and scrolled to a frame early, so the sidebar is laid out before the press.
    steps->push_back([=] { chip(QStringLiteral("Composite divider")); });
    steps->push_back([=] {
        QQuickItem* c = chip(QStringLiteral("Composite divider"));
        if (c == nullptr) return check("the divider is in Modifiers", false);
        dragFrom(c, stripAt(1.0, static_cast<double>(project->tracks().size()) - 0.1));
        check("the composite divider is added at the bottom", countKind(*project, QStringLiteral("composite")) == 1 &&
              project->tracks().constLast().toMap().value(QStringLiteral("kind")).toString() == QLatin1String("composite"));
    });
    // Shown and scrolled to a frame early, so the sidebar is laid out before the press.
    steps->push_back([=] { chip(QStringLiteral("Fade out to black")); });
    steps->push_back([=] {
        QQuickItem* c = chip(QStringLiteral("Fade out to black"));
        if (c == nullptr) return check("Fade out to black is in Modifiers", false);
        dragFrom(c, stripAt(3.0, static_cast<double>(project->tracks().size()) - 0.1));
        const auto tracks = project->tracks();
        check("a fade under the divider: a filter track after it",
              tracks.constLast().toMap().value(QStringLiteral("kind")).toString() == QLatin1String("filter"));
        grab("composite.png");
    });
    // A template dropped on the picture: the clips under the playhead fill its places.
    steps->push_back([=] {
        preview->seek(2.0);
        QQuickItem* c = chip(QStringLiteral("Split screen"));
        if (c == nullptr) return check("Split screen is in Modifiers", false);
        dragFrom(c, pictureAt(900, 500));
        const QVariantMap t = firstClip(*project, QStringLiteral("template"));
        check("a template on the picture", !t.isEmpty());
        strip->setProperty("selectedClip", t.value(QStringLiteral("id")));
    });
    steps->push_back([=] {
        QQuickItem* editor = named(w, QStringLiteral("templateEditor"));
        std::printf("  template editor: %s, places %d, clip %s\n", editor != nullptr && editor->isVisible() ? "shown" : "hidden",
                    editor != nullptr ? static_cast<int>(editor->property("slots").toList().size()) : -1,
                    editor != nullptr ? editor->property("clip").toMap().value(QStringLiteral("plugin")).toString().toUtf8().constData() : "");
        QQuickItem* edge = named(w, QStringLiteral("templateDivider0"));
        check("its places share an edge to drag", edge != nullptr && edge->isVisible());
        if (edge == nullptr) return;
        *held = centreOf(edge);
        send(w, QEvent::MouseButtonPress, *held, Qt::LeftButton);
        glide(w, *held, *held + QPointF(120, 0));
        send(w, QEvent::MouseButtonRelease, *held + QPointF(120, 0), Qt::NoButton);
    });
    steps->push_back([=] {
        const QVariantList places = firstClip(*project, QStringLiteral("template")).value(QStringLiteral("params")).toMap().value(QStringLiteral("slots")).toList();
        const double w0 = places.value(0).toMap().value(QStringLiteral("w")).toDouble();
        const double x1 = places.value(1).toMap().value(QStringLiteral("x")).toDouble();
        std::printf("  places: %.0f wide, next at %.0f\n", w0, x1);
        check("dragging the shared edge: both places follow", places.size() == 2 && w0 > 980 && x1 > 980);
        grab("template.png");
        strip->setProperty("selectedClip", QString());
    });
    // A 3D model dragged from the media onto the picture.
    steps->push_back([=] {
        QString name;
        for (const QVariant& m : project->mediaFiles())
            if (m.toMap().value(QStringLiteral("kind")).toString() == QLatin1String("model")) name = m.toMap().value(QStringLiteral("name")).toString();
        QQuickItem* row = mediaRow(name);
        if (row == nullptr) return check("the model is in the Media list", false);
        dragFrom(row, pictureAt(1400, 300));
        const QVariantMap m = firstClip(*project, QStringLiteral("model"));
        std::printf("  model %s\n", QJsonDocument(QJsonObject::fromVariantMap(m.value(QStringLiteral("params")).toMap())).toJson(QJsonDocument::Compact).constData());
        check("a model where it was let go", !m.isEmpty() && std::abs(m.value(QStringLiteral("params")).toMap().value(QStringLiteral("x")).toDouble() - 1400) < 60);
        grab("model.png");
    });
    // Collapsed to icons.
    steps->push_back([=] {
        bar->setProperty("collapsed", true);
    });
    steps->push_back([=] {
        check("collapsed to a strip of icons", bar->width() < 60);
        grab("collapsed.png");
        bar->setProperty("collapsed", false);
        bar->setProperty("tab", 0);
    });
    steps->push_back([=] {
        std::printf("%s\n", *failures == 0 ? "sidebar test passed" : "sidebar test FAILED");
        std::fflush(stdout);
        QCoreApplication::exit(*failures == 0 ? 0 : 1);
    });

    auto next = std::make_shared<std::function<void(std::size_t)>>();
    *next = [steps, next, w](std::size_t i) {
        if (w.isNull() || i >= steps->size()) return;
        (*steps)[i]();
        QTimer::singleShot(400, w, [next, i] { (*next)(i + 1); });
    };
    QTimer::singleShot(1500, window, [next] { (*next)(0); });
}

} // namespace canawesome::app
