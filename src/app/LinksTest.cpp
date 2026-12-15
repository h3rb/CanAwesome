// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "LinksTest.hpp"

#include "PreviewItem.hpp"
#include "ProjectController.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QMouseEvent>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTimer>
#include <QWheelEvent>

#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

namespace canawesome::app {

namespace {

void send(QQuickWindow* w, QEvent::Type type, QPointF pos, Qt::MouseButtons buttons, Qt::MouseButton button = Qt::LeftButton)
{
    QMouseEvent e(type, pos, w->mapToGlobal(pos), type == QEvent::MouseMove ? Qt::NoButton : button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &e);
    QCoreApplication::processEvents();
}

void glide(QQuickWindow* w, QPointF from, QPointF to)
{
    const int steps = 10;
    for (int i = 1; i <= steps; ++i) send(w, QEvent::MouseMove, from + (to - from) * i / steps, Qt::LeftButton);
}

void wheel(QQuickWindow* w, QPointF pos, int dy, Qt::KeyboardModifiers mods)
{
    QWheelEvent e(pos, w->mapToGlobal(pos), QPoint(), QPoint(0, dy), Qt::NoButton, mods, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(w, &e);
    QCoreApplication::processEvents();
}

QQuickItem* inItems(QQuickItem* item, const QString& name)
{
    if (item == nullptr) return nullptr;
    if (item->objectName() == name) return item;
    for (QQuickItem* child : item->childItems())
        if (QQuickItem* found = inItems(child, name)) return found;
    return nullptr;
}

QQuickItem* named(QQuickWindow* w, const QString& name)
{
    if (auto* found = w->findChild<QQuickItem*>(name)) return found;
    return inItems(w->contentItem(), name);
}

void allNamed(QQuickItem* item, const QString& prefix, std::vector<QQuickItem*>& out)
{
    if (item == nullptr) return;
    if (item->objectName().startsWith(prefix)) out.push_back(item);
    for (QQuickItem* child : item->childItems()) allNamed(child, prefix, out);
}

QPointF centreOf(QQuickItem* item)
{
    return item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
}

struct ClipInfo {
    QString id;
    QString link;
    bool linked = false;
    int track = -1;
    double start = 0;
    double duration = 0;
};

std::vector<ClipInfo> clipsOf(const ProjectController& p)
{
    std::vector<ClipInfo> out;
    const QVariantList tracks = p.tracks();
    for (int t = 0; t < tracks.size(); ++t) {
        for (const QVariant& cv : tracks[t].toMap().value(QStringLiteral("clips")).toList()) {
            const QVariantMap c = cv.toMap();
            out.push_back({c.value(QStringLiteral("id")).toString(), c.value(QStringLiteral("link")).toString(),
                           c.value(QStringLiteral("linked")).toBool(), t, c.value(QStringLiteral("start")).toDouble(),
                           c.value(QStringLiteral("duration")).toDouble()});
        }
    }
    return out;
}

} // namespace

void startLinksTest(QQuickWindow* window, const QString& grabFolder)
{
    auto* project = window->findChild<ProjectController*>(QStringLiteral("project"));
    auto* preview = window->findChild<PreviewItem*>(QStringLiteral("preview"));
    QQuickItem* strip = named(window, QStringLiteral("timeline"));
    QQuickItem* bar = named(window, QStringLiteral("sidebar"));
    if (project == nullptr || preview == nullptr || strip == nullptr || bar == nullptr) {
        std::fprintf(stderr, "links test: the window has no project, preview, timeline or sidebar\n");
        QCoreApplication::exit(1);
        return;
    }
    QPointer<QQuickWindow> w(window);
    auto failures = std::make_shared<int>(0);
    const auto check = [project, failures](const QString& step, bool ok) {
        if (!ok) ++*failures;
        std::printf("%-60s %s%s%s\n", step.toUtf8().constData(), ok ? "ok" : "FAILED", project->error().isEmpty() ? "" : "  error: ",
                    project->error().toUtf8().constData());
        std::fflush(stdout);
    };
    const auto grab = [w, grabFolder](const char* name) {
        if (!grabFolder.isEmpty()) w->grabWindow().save(QDir(grabFolder).filePath(QString::fromLatin1(name)));
    };
    const auto num = [strip](const char* name) { return strip->property(name).toDouble(); };
    const auto timeX = [num](double t) { return num("header") + (t - num("scrollSeconds")) * num("pxPerSecond"); };
    const auto stripAt = [strip, timeX, num](double t, double row) {
        return strip->mapToScene(QPointF(timeX(t), num("rowsTop") + row * num("rowHeight")));
    };
    const auto pictureAt = [preview](double cx, double cy) {
        const QRectF c = preview->property("canvasRect").toRectF();
        return preview->mapToScene(QPointF(c.x() + cx / 1920 * c.width(), c.y() + cy / 1080 * c.height()));
    };
    // Every clip drawn where the project has it: its delegate's left edge at its start, in its track's row.
    const auto drawnRight = [=](const QString& step) {
        QCoreApplication::processEvents();
        std::vector<QQuickItem*> items;
        allNamed(strip, QStringLiteral("clip-"), items);
        bool ok = !items.empty();
        for (const ClipInfo& c : clipsOf(*project)) {
            QQuickItem* item = nullptr;
            for (QQuickItem* i : items)
                if (i->objectName() == QStringLiteral("clip-") + c.id) item = i;
            if (item == nullptr) {
                std::printf("    %s is not drawn\n", c.id.toUtf8().constData());
                ok = false;
                continue;
            }
            const QPointF at = item->mapToItem(strip, QPointF(0, 0));
            const double wantX = timeX(c.start);
            const double wantY = num("rowsTop") + c.track * num("rowHeight");
            if (std::abs(at.x() - wantX) > 1.5 || at.y() < wantY - 0.5 || at.y() > wantY + num("rowHeight")) {
                std::printf("    %s (track %d, %.3f s) drawn at %.1f,%.1f, not %.1f,%.1f\n", c.id.toUtf8().constData(), c.track, c.start, at.x(),
                            at.y(), wantX, wantY);
                ok = false;
            }
        }
        check(step + QStringLiteral(": clips drawn where they are"), ok);
    };
    const auto describe = [project] {
        QStringList parts;
        for (const ClipInfo& c : clipsOf(*project))
            parts << QStringLiteral("%1@t%2 %3s%4").arg(c.id).arg(c.track).arg(c.start, 0, 'f', 2).arg(c.linked ? QStringLiteral(" linked") : QString());
        std::printf("    %s\n", parts.join(QStringLiteral(", ")).toUtf8().constData());
        std::fflush(stdout);
    };
    // The starts of the linked clips, to see that nothing moved them.
    auto linkedStarts = std::make_shared<std::vector<double>>();
    const auto rememberLinked = [project, linkedStarts] {
        linkedStarts->clear();
        for (const ClipInfo& c : clipsOf(*project))
            if (c.linked) linkedStarts->push_back(c.start);
    };
    const auto linkedStayed = [project, linkedStarts] {
        std::vector<double> now;
        for (const ClipInfo& c : clipsOf(*project))
            if (c.linked) now.push_back(c.start);
        if (now.size() != linkedStarts->size()) return false;
        for (std::size_t i = 0; i < now.size(); ++i)
            if (std::abs(now[i] - (*linkedStarts)[i]) > 1e-6) return false;
        return true;
    };
    const auto mediaRow = [window, bar](const QString& name) {
        bar->setProperty("tab", 0);
        return named(window, QStringLiteral("media:") + name);
    };
    const auto chip = [window, bar](const QString& name) -> QQuickItem* {
        bar->setProperty("tab", 1);
        bar->setProperty("collapsed", false);
        return named(window, QStringLiteral("modifier:") + name);
    };
    const auto dragFrom = [w](QQuickItem* item, QPointF to) {
        const QPointF from = centreOf(item);
        send(w, QEvent::MouseButtonPress, from, Qt::LeftButton);
        glide(w, from, to);
        send(w, QEvent::MouseButtonRelease, to, Qt::NoButton);
    };
    const auto screenClip = [project] { // the linked clip on the highest row
        ClipInfo s;
        for (const ClipInfo& c : clipsOf(*project))
            if (c.linked && (s.id.isEmpty() || c.track < s.track)) s = c;
        return s;
    };

    using Step = std::function<void()>;
    auto steps = std::make_shared<std::vector<Step>>();

    steps->push_back([=] {
        describe();
        int linked = 0;
        for (const ClipInfo& c : clipsOf(*project)) linked += c.linked ? 1 : 0;
        check(QStringLiteral("the recording and its speakers come in linked"), linked == 2);
        rememberLinked();
        drawnRight(QStringLiteral("at the start"));
        grab("links-start.png");
    });
    steps->push_back([=] {
        wheel(w, stripAt(4, 0.5), 240, Qt::ControlModifier); // zoom in round 4 s
        drawnRight(QStringLiteral("zoomed in"));
    });
    steps->push_back([=] {
        wheel(w, stripAt(4, 0.5), -120, Qt::NoModifier); // scroll along
        drawnRight(QStringLiteral("scrolled"));
    });
    steps->push_back([=] {
        const ClipInfo s = screenClip();
        const QPointF p = stripAt(s.start + 0.5, 0.5);
        send(w, QEvent::MouseButtonPress, p, Qt::LeftButton);
        send(w, QEvent::MouseButtonRelease, p, Qt::NoButton);
    });
    steps->push_back([=] {
        check(QStringLiteral("a click on the screen clip moves nothing"), linkedStayed());
        drawnRight(QStringLiteral("clicked"));
    });
    steps->push_back([=] {
        QMetaObject::invokeMethod(strip, "zoomToFit");
        const ClipInfo s = screenClip();
        const QPointF from = stripAt(s.start + 0.5, 0.5);
        send(w, QEvent::MouseButtonPress, from, Qt::LeftButton);
        glide(w, from, stripAt(s.start + 2.5, 0.5));
        send(w, QEvent::MouseButtonRelease, stripAt(s.start + 2.5, 0.5), Qt::NoButton);
    });
    steps->push_back([=] {
        describe();
        bool both = true;
        int n = 0;
        for (const ClipInfo& c : clipsOf(*project))
            if (c.linked) both = both && std::abs(c.start - ((*linkedStarts)[static_cast<std::size_t>(n++)] + 2.0)) < 0.25;
        check(QStringLiteral("drag the screen 2 s right: its speakers go along"), both);
        rememberLinked();
        drawnRight(QStringLiteral("after the drag"));
    });
    steps->push_back([=] {
        // A second click after the drag (the drag's handler is pressed again): nothing moves.
        const ClipInfo s = screenClip();
        const QPointF p = stripAt(s.start + 0.5, 0.5);
        send(w, QEvent::MouseButtonPress, p, Qt::LeftButton);
        send(w, QEvent::MouseButtonRelease, p, Qt::NoButton);
    });
    steps->push_back([=] {
        check(QStringLiteral("click it again: nothing moves"), linkedStayed());
        drawnRight(QStringLiteral("clicked again"));
    });
    steps->push_back([=] {
        QQuickItem* row = mediaRow(QStringLiteral("other.mp4"));
        if (row == nullptr) return check(QStringLiteral("other.mp4 is in the Media list"), false);
        const int rows = static_cast<int>(project->tracks().size());
        dragFrom(row, stripAt(12.0, rows)); // under the last track: a new one
    });
    steps->push_back([=] {
        describe();
        check(QStringLiteral("media dropped on the timeline: the linked clips stay"), linkedStayed());
        drawnRight(QStringLiteral("after the media drop"));
        grab("links-media-drop.png");
    });
    steps->push_back([=] {
        QQuickItem* c = chip(QStringLiteral("Star wipe"));
        if (c == nullptr) return check(QStringLiteral("Star wipe is in Modifiers"), false);
        const ClipInfo s = screenClip();
        dragFrom(c, stripAt(s.start + 0.3, 0.5));
    });
    steps->push_back([=] {
        check(QStringLiteral("a transition dropped on the screen clip: the linked clips stay"), linkedStayed());
        drawnRight(QStringLiteral("after the transition drop"));
    });
    steps->push_back([=] {
        QQuickItem* c = chip(QStringLiteral("Star wipe"));
        if (c == nullptr) return;
        const QPointF from = centreOf(c);
        send(w, QEvent::MouseButtonPress, from, Qt::LeftButton);
        glide(w, from, pictureAt(960, 540));
        glide(w, pictureAt(960, 540), centreOf(bar));
        send(w, QEvent::MouseButtonRelease, centreOf(bar), Qt::NoButton);
    });
    steps->push_back([=] {
        check(QStringLiteral("a modifier over the picture and back: the linked clips stay"), linkedStayed());
        drawnRight(QStringLiteral("after the trial on the picture"));
    });
    steps->push_back([=] {
        QQuickItem* row = mediaRow(QStringLiteral("other.mp4"));
        if (row == nullptr) return;
        preview->seek(screenClip().start + 1.0);
        dragFrom(row, pictureAt(1300, 700));
    });
    steps->push_back([=] {
        describe();
        check(QStringLiteral("media dropped on the picture: the linked clips stay"), linkedStayed());
        drawnRight(QStringLiteral("after the drop on the picture"));
        grab("links-picture-drop.png");
    });

    // More ways in: the speakers clip dragged, a linked clip trimmed, a drag with the wheel turned during it,
    // media dropped on a new track at the top (every track's index changes), a motion dropped on the screen.
    const auto speakersClip = [project] {
        for (const ClipInfo& c : clipsOf(*project))
            if (c.linked && c.track != 0) return c;
        return ClipInfo{};
    };
    steps->push_back([=] {
        QMetaObject::invokeMethod(strip, "zoomToFit");
        rememberLinked();
        const ClipInfo s = speakersClip();
        const QPointF from = stripAt(s.start + 0.5, s.track + 0.5);
        send(w, QEvent::MouseButtonPress, from, Qt::LeftButton);
        glide(w, from, stripAt(s.start + 1.5, s.track + 0.5));
        send(w, QEvent::MouseButtonRelease, stripAt(s.start + 1.5, s.track + 0.5), Qt::NoButton);
    });
    steps->push_back([=] {
        describe();
        drawnRight(QStringLiteral("speakers dragged 1 s"));
        rememberLinked();
    });
    steps->push_back([=] {
        const ClipInfo s = screenClip();
        const QPointF from = stripAt(s.start + 0.5, 0.5);
        send(w, QEvent::MouseButtonPress, from, Qt::LeftButton);
        glide(w, from, stripAt(s.start + 1.0, 0.5));
        wheel(w, stripAt(s.start + 1.0, 0.5), 240, Qt::ControlModifier); // zoom while dragging
        wheel(w, stripAt(s.start + 1.0, 0.5), -240, Qt::NoModifier);   // and scroll
        glide(w, stripAt(s.start + 1.0, 0.5), stripAt(s.start + 1.2, 0.5));
        send(w, QEvent::MouseButtonRelease, stripAt(s.start + 1.2, 0.5), Qt::NoButton);
    });
    steps->push_back([=] {
        describe();
        drawnRight(QStringLiteral("after the drag with the wheel"));
        QMetaObject::invokeMethod(strip, "zoomToFit");
        rememberLinked();
    });
    auto pictureBefore = std::make_shared<QVariantMap>();
    const auto pictureOf = [preview](const QString& id) {
        for (const QVariant& v : preview->property("pictures").toList())
            if (v.toMap().value(QStringLiteral("clip")).toString() == id) return v.toMap();
        return QVariantMap{};
    };
    steps->push_back([=] {
        preview->seek(screenClip().start + 0.5);
    });
    steps->push_back([=] {
        *pictureBefore = pictureOf(screenClip().id);
        QQuickItem* row = mediaRow(QStringLiteral("other.mp4"));
        if (row == nullptr) return;
        dragFrom(row, stripAt(20.0, 0.02)); // the top edge of the first row: a new track at the top
    });
    for (int i = 0; i < 3; ++i) steps->push_back([] {}); // the preview opens its sources again
    steps->push_back([=] {
        describe();
        const QVariantMap now = pictureOf(pictureBefore->value(QStringLiteral("clip")).toString());
        std::printf("    picture before %.1f,%.1f %.1fx%.1f, now %.1f,%.1f %.1fx%.1f\n", pictureBefore->value(QStringLiteral("cx")).toDouble(),
                    pictureBefore->value(QStringLiteral("cy")).toDouble(), pictureBefore->value(QStringLiteral("w")).toDouble(),
                    pictureBefore->value(QStringLiteral("h")).toDouble(), now.value(QStringLiteral("cx")).toDouble(), now.value(QStringLiteral("cy")).toDouble(),
                    now.value(QStringLiteral("w")).toDouble(), now.value(QStringLiteral("h")).toDouble());
        const auto near = [&](const char* k) { return std::abs(now.value(QLatin1String(k)).toDouble() - pictureBefore->value(QLatin1String(k)).toDouble()) < 1; };
        check(QStringLiteral("a new track at the top: the screen's picture stays where it was"),
              !pictureBefore->isEmpty() && !now.isEmpty() && near("cx") && near("cy") && near("w") && near("h"));
        check(QStringLiteral("media dropped on a new top track: the linked clips stay"), linkedStayed());
        drawnRight(QStringLiteral("after the new top track"));
    });
    steps->push_back([=] {
        QQuickItem* c = chip(QStringLiteral("Slow zoom in"));
        if (c == nullptr) return check(QStringLiteral("Slow zoom in is in Modifiers"), false);
        ClipInfo s;
        for (const ClipInfo& x : clipsOf(*project))
            if (x.linked && (s.id.isEmpty() || x.track < s.track)) s = x;
        dragFrom(c, stripAt(s.start + 0.5, s.track + 0.5));
    });
    steps->push_back([=] {
        describe();
        check(QStringLiteral("a motion dropped on the screen clip: the linked clips stay"), linkedStayed());
        drawnRight(QStringLiteral("after the motion drop"));
        grab("links-more.png");
    });
    // Pinned to the timeline: a drag leaves it where it is.
    steps->push_back([=] {
        QMetaObject::invokeMethod(strip, "zoomToFit");
        const ClipInfo s = screenClip();
        project->run(QStringLiteral("clip.pin"), {{QStringLiteral("clip"), s.id}, {QStringLiteral("timeline"), true}});
        rememberLinked();
    });
    steps->push_back([=] {
        const ClipInfo s = screenClip();
        const QPointF from = stripAt(s.start + 0.5, s.track + 0.5);
        send(w, QEvent::MouseButtonPress, from, Qt::LeftButton);
        glide(w, from, stripAt(s.start + 3.0, s.track + 0.5));
        send(w, QEvent::MouseButtonRelease, stripAt(s.start + 3.0, s.track + 0.5), Qt::NoButton);
    });
    steps->push_back([=] {
        check(QStringLiteral("pinned to the timeline: a drag moves nothing"), linkedStayed());
        drawnRight(QStringLiteral("after dragging a pinned clip"));
        grab("links-pinned.png");
        project->run(QStringLiteral("clip.pin"), {{QStringLiteral("clip"), screenClip().id}, {QStringLiteral("timeline"), false}});
    });
    // The canvas menu: Fit, Stretch and Original size on the screen's picture.
    auto editor = std::make_shared<QQuickItem*>(nullptr);
    steps->push_back([=] {
        const ClipInfo s = screenClip();
        *editor = named(window, QStringLiteral("transformEditor"));
        strip->setProperty("selectedClip", s.id);
        preview->seek(s.start + 0.5);
        project->run(QStringLiteral("clip.set-keyframe"), {{QStringLiteral("clip"), s.id}, {QStringLiteral("at"), s.start + 0.5}, {QStringLiteral("mode"), QStringLiteral("clip")},
                                                          {QStringLiteral("x"), 300.0}, {QStringLiteral("y"), -200.0}, {QStringLiteral("scale"), 0.4}});
    });
    for (int i = 0; i < 2; ++i) steps->push_back([] {});
    const auto placeAndCheck = [=](const char* how, const QString& step, std::function<bool(const QVariantMap&)> ok) {
        steps->push_back([=] {
            if (*editor == nullptr) return check(step, false);
            QMetaObject::invokeMethod(*editor, "place", Q_ARG(QVariant, QString::fromLatin1(how)));
        });
        for (int i = 0; i < 2; ++i) steps->push_back([] {});
        steps->push_back([=] {
            const QVariantMap q = pictureOf(screenClip().id);
            std::printf("    %s: %.1f,%.1f %.1fx%.1f (own %dx%d)\n", how, q.value(QStringLiteral("cx")).toDouble(), q.value(QStringLiteral("cy")).toDouble(),
                        q.value(QStringLiteral("w")).toDouble(), q.value(QStringLiteral("h")).toDouble(), q.value(QStringLiteral("nw")).toInt(),
                        q.value(QStringLiteral("nh")).toInt());
            check(step, !q.isEmpty() && ok(q));
            grab((std::string("links-") + how + ".png").c_str());
        });
    };
    const auto near = [](const QVariantMap& q, const char* k, double v) { return std::abs(q.value(QLatin1String(k)).toDouble() - v) < 2; };
    placeAndCheck("fit", QStringLiteral("Fit to Viewport: centred, filling the frame one way"), [near](const QVariantMap& q) {
        return near(q, "cx", 960) && near(q, "cy", 540) && (near(q, "w", 1920) || near(q, "h", 1080));
    });
    placeAndCheck("stretch", QStringLiteral("Stretch to Viewport: the whole frame"), [near](const QVariantMap& q) {
        return near(q, "cx", 960) && near(q, "cy", 540) && near(q, "w", 1920) && near(q, "h", 1080);
    });
    placeAndCheck("original", QStringLiteral("Return to Original Size: its own pixels"), [near](const QVariantMap& q) {
        return near(q, "w", q.value(QStringLiteral("nw")).toDouble()) && near(q, "h", q.value(QStringLiteral("nh")).toDouble());
    });
    // Pinned on the canvas: it cannot be moved there.
    steps->push_back([=] {
        const ClipInfo s = screenClip();
        project->run(QStringLiteral("clip.pin"), {{QStringLiteral("clip"), s.id}, {QStringLiteral("canvas"), true}});
        const QVariant r = project->run(QStringLiteral("clip.set-keyframe"), {{QStringLiteral("clip"), s.id}, {QStringLiteral("at"), s.start + 0.5},
                                                                              {QStringLiteral("x"), 10.0}});
        check(QStringLiteral("pinned on the canvas: moving it is refused"), !r.isValid() && project->error().contains(QStringLiteral("pinned")));
        check(QStringLiteral("pinned on the canvas: no handles to drag"), *editor != nullptr && (*editor)->property("pinned").toBool());
    });
    // The recording and its speakers file are linked in the media, and dropping one brings the other.
    steps->push_back([=] { bar->setProperty("tab", 0); });
    steps->push_back([=] {
        QString speakers;
        QString link;
        int linkedFiles = 0;
        for (const QVariant& v : project->mediaFiles()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("link")).toString().isEmpty()) continue;
            if (link.isEmpty()) link = m.value(QStringLiteral("link")).toString();
            if (m.value(QStringLiteral("link")).toString() == link) ++linkedFiles;
            if (m.value(QStringLiteral("name")).toString().contains(QStringLiteral(" speakers"))) speakers = m.value(QStringLiteral("id")).toString();
        }
        check(QStringLiteral("media: the recording and its speakers file are linked"), linkedFiles >= 2 && !speakers.isEmpty());
        std::vector<QQuickItem*> marks;
        allNamed(bar, QStringLiteral("mediaLink"), marks);
        int shown = 0;
        for (QQuickItem* i : marks) shown += i->isVisible() ? 1 : 0;
        std::printf("    %d link marks, %d shown\n", int(marks.size()), shown);
        check(QStringLiteral("media: the link mark shows by both"), shown >= 2);
        const auto before = clipsOf(*project);
        const int tracksBefore = static_cast<int>(project->tracks().size());
        const QString clip = project->dropMedia(speakers, {{QStringLiteral("at"), 60.0}, {QStringLiteral("newTrackAt"), tracksBefore}});
        const auto after = clipsOf(*project);
        QString clipLink;
        int partners = 0;
        for (const ClipInfo& c : after)
            if (c.id == clip) clipLink = c.link;
        for (const ClipInfo& c : after)
            if (!clipLink.isEmpty() && c.link == clipLink && c.id != clip && c.linked) ++partners;
        std::printf("    dropped %s: %d clips -> %d, %d tracks -> %d, %d linked partner(s)\n", clip.toUtf8().constData(), int(before.size()),
                    int(after.size()), tracksBefore, int(project->tracks().size()), partners);
        check(QStringLiteral("media: dropping the speakers file brings its recording, linked"), !clip.isEmpty() && partners >= 1);
        drawnRight(QStringLiteral("after dropping linked media"));
        std::vector<QQuickItem*> bands;
        allNamed(strip, QStringLiteral("linkBand"), bands);
        int bandsShown = 0;
        for (QQuickItem* b : bands) {
            std::printf("    link band at %.0f,%.0f %.0fx%.0f %s opacity %.1f\n", b->x(), b->y(), b->width(), b->height(), b->isVisible() ? "shown" : "hidden",
                        b->opacity());
            bandsShown += b->isVisible() ? 1 : 0;
        }
        check(QStringLiteral("timeline: a link mark between each linked pair"), bandsShown >= 2);
        grab("links-media.png");
    });
    steps->push_back([=] {
        std::printf("%s\n", *failures == 0 ? "links test passed" : "links test FAILED");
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
