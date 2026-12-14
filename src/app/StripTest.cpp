// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "StripTest.hpp"

#include "PreviewItem.hpp"
#include "ProjectController.hpp"
#include "Thumbnails.hpp"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStyleHints>
#include <QTimer>
#include <qpa/qwindowsysteminterface.h>

#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

namespace canawesome::app {

namespace {

struct Strip {
    QQuickItem* item = nullptr;
    double header = 0;
    double rowHeight = 0;

    double pxPerSecond() const { return item->property("pxPerSecond").toDouble(); }
    double scroll() const { return item->property("scrollSeconds").toDouble(); }
    double rowsTop() const { return item->property("rowsTop").toDouble(); }
    // Scene position of time `t` on track row `row`, in the middle of the row.
    QPointF at(double t, int row) const
    {
        return item->mapToScene(QPointF(header + (t - scroll()) * pxPerSecond(), rowsTop() + row * rowHeight + rowHeight / 2));
    }
};

void send(QQuickWindow* w, QEvent::Type type, QPointF pos, Qt::MouseButtons buttons)
{
    QMouseEvent e(type, pos, w->mapToGlobal(pos), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &e);
    QCoreApplication::processEvents();
}

void click(QQuickWindow* w, QPointF pos)
{
    send(w, QEvent::MouseButtonPress, pos, Qt::LeftButton);
    send(w, QEvent::MouseButtonRelease, pos, Qt::NoButton);
}

void drag(QQuickWindow* w, QPointF from, QPointF to)
{
    send(w, QEvent::MouseButtonPress, from, Qt::LeftButton);
    const int steps = 12;
    for (int i = 1; i <= steps; ++i) send(w, QEvent::MouseMove, from + (to - from) * i / steps, Qt::LeftButton);
    send(w, QEvent::MouseButtonRelease, to, Qt::NoButton);
}

QString describe(const ProjectController& p)
{
    QStringList tracks;
    for (const QVariant& tv : p.tracks()) {
        QStringList clips;
        for (const QVariant& cv : tv.toMap().value(QStringLiteral("clips")).toList()) {
            const auto c = cv.toMap();
            const double s = c.value(QStringLiteral("start")).toDouble();
            clips << QStringLiteral("%1 %2-%3").arg(c.value(QStringLiteral("id")).toString()).arg(s, 0, 'f', 2).arg(s + c.value(QStringLiteral("duration")).toDouble(), 0, 'f', 2);
        }
        tracks << QStringLiteral("[%1]").arg(clips.join(QStringLiteral(", ")));
    }
    return tracks.join(QLatin1Char(' '));
}

} // namespace

void startStripTest(QQuickWindow* window, const QString& grabFile)
{
    auto* project = window->findChild<ProjectController*>(QStringLiteral("project"));
    auto* preview = window->findChild<PreviewItem*>(QStringLiteral("preview"));
    auto* item = window->findChild<QQuickItem*>(QStringLiteral("timeline"));
    QQuickItem* root = window->contentItem();
    if (project == nullptr || preview == nullptr || item == nullptr || root == nullptr) {
        std::fprintf(stderr, "strip test: the window has no project, preview or timeline\n");
        QCoreApplication::exit(1);
        return;
    }
    auto strip = std::make_shared<Strip>(Strip{item, item->property("header").toDouble(), item->property("rowHeight").toDouble()});
    auto failures = std::make_shared<int>(0);
    QPointer<QQuickWindow> w(window);
    QObject* rootObject = window; // the ApplicationWindow: splitClips() and deleteSelected() live there

    const auto check = [project, failures](const char* step, bool ok) {
        if (!ok) ++*failures;
        std::printf("%-34s %s  %s%s%s\n", step, ok ? "ok    " : "FAILED", describe(*project).toUtf8().constData(),
                    project->error().isEmpty() ? "" : "  error: ", project->error().toUtf8().constData());
        std::fflush(stdout);
    };
    const auto clipAt = [project](int track, int index) {
        const auto clips = project->tracks().value(track).toMap().value(QStringLiteral("clips")).toList();
        return clips.value(index).toMap();
    };

    // Each step runs on its own timer tick so the scene can lay out after the previous change.
    using Step = std::function<void()>;
    auto steps = std::make_shared<std::vector<Step>>();
    steps->push_back([=] {
        check("two files, one per track", project->tracks().size() == 2);
        check("never saved: title says Untitled *", w->title().startsWith(QStringLiteral("Untitled *")));
    });
    steps->push_back([=] {
        // The timeline's pictures of a clip (image://thumbnails), 72 px high at the file's shape.
        const QVariantMap c = clipAt(0, 0);
        Thumbnails thumbnails;
        const QImage picture = thumbnails.frameAt(c.value(QStringLiteral("path")).toString(), 1000, 72);
        check("a video clip has thumbnails", c.value(QStringLiteral("video")).toBool() && picture.height() == 72 && picture.width() > 72);
    });
    steps->push_back([=] {
        preview->seek(10.0);
        click(w, strip->at(5.0, 0));
        check("click track 1's clip: selected", item->property("selectedClip").toString() == clipAt(0, 0).value(QStringLiteral("id")).toString());
    });
    steps->push_back([=] {
        auto* motion = rootObject->findChild<QQuickItem*>(QStringLiteral("motionRow"));
        check("a selected video clip shows Motion", motion != nullptr && motion->isVisible());
    });
    steps->push_back([=] {
        auto* editor = rootObject->findChild<QQuickItem*>(QStringLiteral("transformEditor"));
        if (editor == nullptr || !editor->isVisible()) return;
        const QVariantList map = editor->property("map").toList();
        const double k = map.value(0).toDouble();
        const QPointF centre(map.value(0).toDouble() * 960 + map.value(1).toDouble(), map.value(2).toDouble() * 540 + map.value(3).toDouble());
        const QPointF from = editor->mapToScene(centre);
        drag(w, from, from + QPointF(200 * k, 100 * k)); // 200 canvas px right, 100 down
    });
    steps->push_back([=] {
        const QVariantList keys = clipAt(0, 0).value(QStringLiteral("keyframes")).toList();
        const QVariantMap key = keys.value(0).toMap();
        check("drag the picture: a keyframe moves it", keys.size() == 1 && std::abs(key.value(QStringLiteral("x")).toDouble() - 200) <= 3 &&
                                                          std::abs(key.value(QStringLiteral("y")).toDouble() - 100) <= 3);
    });
    steps->push_back([=] {
        // The top-left corner 480 canvas px right: the picture is stretched to three quarters of its width.
        auto* editor = rootObject->findChild<QQuickItem*>(QStringLiteral("transformEditor"));
        QQuickItem* handle = nullptr;
        if (editor != nullptr)
            for (QQuickItem* c : editor->childItems())
                if (c->objectName() == QStringLiteral("transformHandle0")) handle = c; // made by a Repeater: not a QObject child
        if (handle == nullptr || !handle->isVisible()) return;
        const double k = editor->property("map").toList().value(0).toDouble();
        const QPointF from = handle->mapToScene(QPointF(handle->width() / 2, handle->height() / 2));
        drag(w, from, from + QPointF(480 * k, 0));
    });
    steps->push_back([=] {
        const QVariantMap key = clipAt(0, 0).value(QStringLiteral("keyframes")).toList().value(0).toMap();
        check("drag a corner: the picture is stretched", std::abs(key.value(QStringLiteral("sx")).toDouble() - 0.75) < 0.02 &&
                                                            std::abs(key.value(QStringLiteral("sy")).toDouble() - 1.0) < 0.02);
    });
    steps->push_back([=] {
        // The turn handle a quarter circle round the centre: turned 90 degrees.
        auto* handle = rootObject->findChild<QQuickItem*>(QStringLiteral("rotateHandle"));
        auto* editor = rootObject->findChild<QQuickItem*>(QStringLiteral("transformEditor"));
        if (handle == nullptr || editor == nullptr || !handle->isVisible()) return;
        const QVariantMap pic = editor->property("pic").toMap();
        const QVariantList map = editor->property("map").toList();
        const QPointF centre = editor->mapToScene(QPointF(map.value(0).toDouble() * pic.value(QStringLiteral("cx")).toDouble() + map.value(1).toDouble(),
                                                          map.value(2).toDouble() * pic.value(QStringLiteral("cy")).toDouble() + map.value(3).toDouble()));
        const QPointF from = handle->mapToScene(QPointF(handle->width() / 2, handle->height() / 2));
        const QPointF v = from - centre;
        drag(w, from, centre + QPointF(-v.y(), v.x()));
    });
    steps->push_back([=] {
        const QVariantMap key = clipAt(0, 0).value(QStringLiteral("keyframes")).toList().value(0).toMap();
        check("drag the turn handle: the picture turns", std::abs(key.value(QStringLiteral("rotation")).toDouble() - 90) < 3);
    });
    steps->push_back([=] {
        QMetaObject::invokeMethod(rootObject, "splitClips");
        check("S splits only the selected clip", clipAt(0, 1).value(QStringLiteral("start")).toDouble() == 10.0 &&
                                                       project->tracks().value(1).toMap().value(QStringLiteral("clips")).toList().size() == 1);
    });
    steps->push_back([=] {
        drag(w, strip->at(10.0, 0) - QPointF(2, 0), strip->at(8.0, 0)); // the first half's right edge, 2 s left
        check("drag the right edge: trimmed to 8 s", std::abs(clipAt(0, 0).value(QStringLiteral("duration")).toDouble() - 8.0) < 0.15); // grabbed 2 px inside the edge
    });
    steps->push_back([=] {
        drag(w, strip->at(20.0, 0), strip->at(23.0, 0)); // the second half, 3 s right
        check("drag the second half 3 s right", std::abs(clipAt(0, 1).value(QStringLiteral("start")).toDouble() - 13.0) < 0.05);
    });
    steps->push_back([=] {
        drag(w, strip->at(4.0, 0), strip->at(4.0, 1)); // down onto track 2, where it would overlap
        check("drag onto an occupied track: refused", !project->error().isEmpty() && !clipAt(0, 0).isEmpty());
    });
    steps->push_back([=] {
        click(w, strip->at(25.0, 1));
        QMetaObject::invokeMethod(rootObject, "deleteSelected");
        check("select track 2's clip and delete it", project->tracks().value(1).toMap().value(QStringLiteral("clips")).toList().isEmpty() &&
                                                         item->property("selectedClip").toString().isEmpty());
    });
    steps->push_back([=] {
        drag(w, strip->at(4.0, 0), strip->at(4.0, 1)); // the first half down onto the now empty track 2
        check("drag onto an empty track: moved", clipAt(1, 0).value(QStringLiteral("start")).toDouble() == 0.0 &&
                                                     project->tracks().value(0).toMap().value(QStringLiteral("clips")).toList().size() == 1);
    });
    auto fitPx = std::make_shared<double>(0);
    steps->push_back([=] {
        *fitPx = strip->pxPerSecond();
        item->setProperty("zoom", 4.0);
        item->setProperty("scrollSeconds", 10.0);
        click(w, strip->at(14.0, 0)); // the second half (13 s to 23 s), with 10 s scrolled out of view
        check("zoom 4x, scrolled to 10 s: a click still hits the clip under it",
              std::abs(strip->pxPerSecond() - 4 * *fitPx) < 1e-6 &&
                  item->property("selectedClip").toString() == clipAt(0, 0).value(QStringLiteral("id")).toString());
    });
    steps->push_back([=] {
        drag(w, strip->at(16.0, 0), strip->at(17.0, 0)); // 1 s right, at 4x
        check("drag 1 s right while zoomed", std::abs(clipAt(0, 0).value(QStringLiteral("start")).toDouble() - 14.0) < 0.02);
    });
    steps->push_back([=] {
        QMetaObject::invokeMethod(item, "zoomToFit");
        check("zoom to fit", item->property("zoom").toDouble() == 1.0 && strip->scroll() == 0.0);
    });
    auto calloutId = std::make_shared<QString>();
    steps->push_back([=] {
        const QVariant r = project->run(QStringLiteral("callout.add"), {{QStringLiteral("start"), 0.5}, {QStringLiteral("text"), QStringLiteral("Drag me")},
                                                                       {QStringLiteral("x"), 600.0}, {QStringLiteral("y"), 400.0}});
        *calloutId = r.toMap().value(QStringLiteral("id")).toString();
        item->setProperty("selectedClip", *calloutId);
        check("add a callout and select it", !calloutId->isEmpty() && project->overlays().size() == 1);
    });
    steps->push_back([=] {
        auto* box = rootObject->findChild<QQuickItem*>(QStringLiteral("calloutBoxHandle"));
        auto* editor = rootObject->findChild<QQuickItem*>(QStringLiteral("calloutEditor"));
        if (box == nullptr || editor == nullptr || !box->isVisible()) {
            check("drag the callout's box on the preview", false);
            return;
        }
        const double k = editor->width() / 1920.0;
        const QPointF from = box->mapToScene(QPointF(box->width() / 2, box->height() / 2));
        drag(w, from, from + QPointF(120 * k, -60 * k)); // 120 canvas px right, 60 up
    });
    steps->push_back([=] {
        const QVariantMap params = project->overlays().value(0).toMap().value(QStringLiteral("params")).toMap();
        check("drag the callout's box on the preview", std::abs(params.value(QStringLiteral("x")).toDouble() - 720) <= 2 &&
                                                           std::abs(params.value(QStringLiteral("y")).toDouble() - 340) <= 2 &&
                                                           params.value(QStringLiteral("text")).toString() == QStringLiteral("Drag me"));
    });
    auto zoomId = std::make_shared<QString>();
    steps->push_back([=] {
        const QVariant r = project->run(QStringLiteral("zoom.add"), {{QStringLiteral("start"), 1.0}, {QStringLiteral("scale"), 2.0},
                                                                    {QStringLiteral("x"), 960.0}, {QStringLiteral("y"), 540.0}});
        *zoomId = r.toMap().value(QStringLiteral("id")).toString();
        item->setProperty("selectedClip", *zoomId);
        check("add a zoom and select it", !zoomId->isEmpty() && project->zooms().size() == 1);
    });
    steps->push_back([=] {
        auto* frame = rootObject->findChild<QQuickItem*>(QStringLiteral("zoomFrame"));
        auto* editor = rootObject->findChild<QQuickItem*>(QStringLiteral("zoomEditor"));
        if (frame == nullptr || editor == nullptr || !editor->isVisible()) {
            check("drag the zoom's frame on the preview", false);
            return;
        }
        const double k = editor->width() / 1920.0;
        const QPointF from = frame->mapToScene(QPointF(frame->width() / 2, frame->height() / 2));
        drag(w, from, from + QPointF(-300 * k, -150 * k)); // aim 300 canvas px left, 150 up
    });
    steps->push_back([=] {
        const QVariantMap z = project->zooms().value(0).toMap();
        check("drag the zoom's frame on the preview", std::abs(z.value(QStringLiteral("x")).toDouble() - 660) <= 3 &&
                                                          std::abs(z.value(QStringLiteral("y")).toDouble() - 390) <= 3 &&
                                                          z.value(QStringLiteral("scale")).toDouble() == 2.0);
    });
    // Edit by transcript, word by word: a caption with timed words shows them as buttons; cut one.
    auto captionId = std::make_shared<QString>();
    steps->push_back([=] {
        const QVariantList words = {QVariantMap{{QStringLiteral("start"), 5.0}, {QStringLiteral("end"), 5.4}, {QStringLiteral("text"), QStringLiteral("So")}},
                                    QVariantMap{{QStringLiteral("start"), 5.4}, {QStringLiteral("end"), 5.8}, {QStringLiteral("text"), QStringLiteral("um,")}},
                                    QVariantMap{{QStringLiteral("start"), 5.8}, {QStringLiteral("end"), 6.6}, {QStringLiteral("text"), QStringLiteral("welcome.")}}};
        project->run(QStringLiteral("captions.import"),
                     {{QStringLiteral("captions"), QVariantList{QVariantMap{{QStringLiteral("start"), 5.0}, {QStringLiteral("end"), 6.6},
                                                                            {QStringLiteral("text"), QStringLiteral("So um, welcome.")},
                                                                            {QStringLiteral("words"), words}}}}});
        *captionId = project->captions().value(0).toMap().value(QStringLiteral("id")).toString();
        item->setProperty("selectedClip", *captionId);
        preview->seek(5.0);
        auto* row = rootObject->findChild<QQuickItem*>(QStringLiteral("captionWords"));
        check("a transcript caption shows its words", row != nullptr);
    });
    steps->push_back([=] {
        auto* row = rootObject->findChild<QQuickItem*>(QStringLiteral("captionWords"));
        auto* cut = rootObject->findChild<QObject*>(QStringLiteral("cutWordsButton"));
        if (row == nullptr || cut == nullptr || !row->isVisible()) {
            check("cut one word out", false);
            return;
        }
        rootObject->setProperty("wordFrom", 1);
        rootObject->setProperty("wordTo", 1);
        QMetaObject::invokeMethod(cut, "clicked");
        const QVariantMap c = project->captions().value(0).toMap();
        check("cut one word out", c.value(QStringLiteral("text")).toString() == QStringLiteral("So welcome.") &&
                                      std::abs(c.value(QStringLiteral("duration")).toDouble() - 1.2) < 1e-6 &&
                                      item->property("selectedClip").toString() == *captionId);
    });
    // Ctrl+D duplicates the selected clip right after itself; Ctrl+C and Ctrl+V paste a copy at the playhead.
    steps->push_back([=] {
        const int before = static_cast<int>(project->tracks().value(0).toMap().value(QStringLiteral("clips")).toList().size());
        const QVariantMap last = clipAt(0, before - 1);
        item->setProperty("selectedClip", last.value(QStringLiteral("id")));
        QMetaObject::invokeMethod(rootObject, "duplicateClip");
        const QVariantMap copy = clipAt(0, before);
        check("Ctrl+D duplicates the clip after itself",
              std::abs(copy.value(QStringLiteral("start")).toDouble() - last.value(QStringLiteral("start")).toDouble() -
                       last.value(QStringLiteral("duration")).toDouble()) < 1e-6 &&
                  item->property("selectedClip").toString() == copy.value(QStringLiteral("id")).toString());
        QMetaObject::invokeMethod(rootObject, "copyClip");
        preview->seek(project->duration() + 1.0); // past the end: clamped to the last frame
    });
    steps->push_back([=] {
        const int before = static_cast<int>(project->tracks().value(0).toMap().value(QStringLiteral("clips")).toList().size());
        preview->seek(0); // a paste over another clip is refused
        QMetaObject::invokeMethod(rootObject, "pasteClip");
        const bool refused = project->tracks().value(0).toMap().value(QStringLiteral("clips")).toList().size() == static_cast<qsizetype>(before);
        check("Ctrl+V over another clip is refused", refused && !project->error().isEmpty());
    });
    // The clip menu: right-click opens it on the clip; Cut keeps a whole copy that pastes back after the clip
    // is gone ("Paste here" on a track), and Properties opens on the selected clip.
    steps->push_back([=] {
        const auto clips = [project] {
            return static_cast<int>(project->tracks().value(0).toMap().value(QStringLiteral("clips")).toList().size());
        };
        const int before = clips();
        const QVariantMap last = clipAt(0, before - 1);
        const QVariantMap track = project->tracks().value(0).toMap();
        QObject* menu = rootObject->findChild<QObject*>(QStringLiteral("clipMenu"));
        if (menu != nullptr) {
            QMetaObject::invokeMethod(menu, "openFor", Q_ARG(QVariant, last), Q_ARG(QVariant, track));
            check("right-click opens the clip menu", menu->property("visible").toBool());
            QMetaObject::invokeMethod(menu, "close");
        } else {
            check("right-click opens the clip menu", false);
        }
        item->setProperty("selectedClip", last.value(QStringLiteral("id")));
        QMetaObject::invokeMethod(rootObject, "clipMenuAction", Q_ARG(QVariant, QStringLiteral("cut")));
        check("Cut takes the clip away", clips() == before - 1 && item->property("selectedClip").toString().isEmpty() &&
                                             item->property("canPaste").toBool());
        const double at = project->duration() + 2.0;
        QMetaObject::invokeMethod(rootObject, "pasteClipAt", Q_ARG(QVariant, track.value(QStringLiteral("id"))), Q_ARG(QVariant, at));
        const QVariantMap pasted = clipAt(0, before - 1);
        check("Paste here puts the cut clip back",
              clips() == before && std::abs(pasted.value(QStringLiteral("start")).toDouble() - at) < 1e-6 &&
                  std::abs(pasted.value(QStringLiteral("duration")).toDouble() - last.value(QStringLiteral("duration")).toDouble()) < 1e-6 &&
                  item->property("selectedClip").toString() == pasted.value(QStringLiteral("id")).toString());
        QMetaObject::invokeMethod(rootObject, "clipMenuAction", Q_ARG(QVariant, QStringLiteral("properties")));
    });
    steps->push_back([=] {
        QObject* props = rootObject->findChild<QObject*>(QStringLiteral("clipProperties"));
        check("Properties opens on the clip", props != nullptr && props->property("visible").toBool() &&
                                                  props->property("clipId").toString() == item->property("selectedClip").toString());
        if (props != nullptr) QMetaObject::invokeMethod(props, "reject");
    });
    steps->push_back([=] {
        if (!grabFile.isEmpty()) w->grabWindow().save(grabFile); // the edited timeline, before undoing it
    });
    steps->push_back([=] {
        int undone = 0;
        while (project->canUndo()) {
            project->undo();
            ++undone;
        }
        check("undo everything, back to an empty project", undone == 19 && project->tracks().isEmpty());
    });
    // The shortcuts list opens and lists every shortcut.
    steps->push_back([=] {
        QObject* list = rootObject->findChild<QObject*>(QStringLiteral("shortcutsDialog"));
        if (list != nullptr) QMetaObject::invokeMethod(list, "open");
    });
    steps->push_back([=] {
        QObject* list = rootObject->findChild<QObject*>(QStringLiteral("shortcutsDialog"));
        check("Shortcuts lists the keys", list != nullptr && list->property("visible").toBool() && list->property("count").toInt() >= 20);
        if (list != nullptr) QMetaObject::invokeMethod(list, "close");
    });
    // Keys run app actions: F1 pressed opens the list, F1 run as a control through the bus does too, and a
    // new key for the Controls page (which has none built in) opens it when pressed, then goes again.
    const auto press = [w](Qt::Key key, Qt::KeyboardModifiers mods) {
        QWindowSystemInterface::handleKeyEvent<QWindowSystemInterface::SynchronousDelivery>(w, QEvent::KeyPress, key, mods);
        QWindowSystemInterface::handleKeyEvent<QWindowSystemInterface::SynchronousDelivery>(w, QEvent::KeyRelease, key, mods);
    };
    steps->push_back([=] { press(Qt::Key_F1, Qt::NoModifier); });
    steps->push_back([=] {
        QObject* list = rootObject->findChild<QObject*>(QStringLiteral("shortcutsDialog"));
        check("pressing F1 opens the shortcuts", list != nullptr && list->property("visible").toBool());
        if (list != nullptr) QMetaObject::invokeMethod(list, "close");
    });
    steps->push_back([=] {
        const QVariantMap r = project->run(QStringLiteral("controls.simulate"), {{QStringLiteral("control"), QStringLiteral("F1")}}).toMap();
        QObject* list = rootObject->findChild<QObject*>(QStringLiteral("shortcutsDialog"));
        check("F1 run as a control opens the shortcuts", r.value(QStringLiteral("action")).toString() == QStringLiteral("ui.shortcuts") &&
                                                             list != nullptr && list->property("visible").toBool());
        if (list != nullptr) QMetaObject::invokeMethod(list, "close");
        const QVariantMap k = project->run(QStringLiteral("controls.bind"), {{QStringLiteral("action"), QStringLiteral("ui.controls")},
                                                                             {QStringLiteral("keys"), QStringList{QStringLiteral("Ctrl+Alt+K")}}}).toMap();
        check("controls.bind gives the Controls page a key", k.value(QStringLiteral("keys")).toStringList() == QStringList{QStringLiteral("Ctrl+Alt+K")});
    });
    steps->push_back([=] { press(Qt::Key_K, Qt::ControlModifier | Qt::AltModifier); });
    steps->push_back([=] {
        QObject* page = rootObject->findChild<QObject*>(QStringLiteral("controlsDialog"));
        check("the new key opens the Controls page", page != nullptr && page->property("visible").toBool());
        if (!grabFile.isEmpty()) {
            QString controlsFile = grabFile;
            controlsFile.insert(controlsFile.lastIndexOf(QLatin1Char('.')), QStringLiteral("-controls"));
            w->grabWindow().save(controlsFile);
        }
        if (page != nullptr) QMetaObject::invokeMethod(page, "close");
        const QVariantMap r = project->run(QStringLiteral("controls.bind"), {{QStringLiteral("action"), QStringLiteral("ui.controls")},
                                                                             {QStringLiteral("reset"), true}}).toMap();
        check("reset takes the new key away", r.value(QStringLiteral("keys")).toList().isEmpty());
        const QVariantMap actions = project->run(QStringLiteral("actions.list")).toMap();
        check("actions.list lists the app's actions", actions.value(QStringLiteral("actions")).toList().size() >= 50);
    });
    // About shows the licenses embedded in the build.
    steps->push_back([=] {
        QObject* about = rootObject->findChild<QObject*>(QStringLiteral("aboutDialog"));
        if (about == nullptr) return;
        QMetaObject::invokeMethod(about, "open");
        QMetaObject::invokeMethod(about, "select", Q_ARG(QVariant, 0)); // Product
    });
    steps->push_back([=] {
        QObject* about = rootObject->findChild<QObject*>(QStringLiteral("aboutDialog"));
        QObject* splash = rootObject->findChild<QObject*>(QStringLiteral("aboutSplash"));
        check("About's Product shows the splash picture",
              splash != nullptr && splash->property("visible").toBool() && splash->property("status").toInt() == 1); // Image.Ready
        if (about != nullptr) QMetaObject::invokeMethod(about, "select", Q_ARG(QVariant, 4)); // LGPL-3.0
    });
    steps->push_back([=] {
        QObject* about = rootObject->findChild<QObject*>(QStringLiteral("aboutDialog"));
        const QString text = about != nullptr ? about->property("shownText").toString() : QString();
        check("About shows the LGPL text", text.contains(QStringLiteral("GNU LESSER GENERAL PUBLIC LICENSE")));
        if (about != nullptr) QMetaObject::invokeMethod(about, "close");
    });
    // New with unsaved changes asks first; Cancel keeps the project.
    steps->push_back([=] {
        project->run(QStringLiteral("callout.add"), {{QStringLiteral("start"), 1.0}, {QStringLiteral("duration"), 3.0}, {QStringLiteral("text"), QStringLiteral("Unsaved")}});
        QMetaObject::invokeMethod(rootObject, "askNew");
    });
    steps->push_back([=] {
        QObject* prompt = rootObject->findChild<QObject*>(QStringLiteral("savePrompt"));
        const bool asked = prompt != nullptr && prompt->property("visible").toBool();
        if (prompt != nullptr) QMetaObject::invokeMethod(prompt, "reject");
        check("New with unsaved changes asks", asked);
    });
    steps->push_back([=] {
        check("Cancel keeps the project", project->modified() && !project->tracks().isEmpty());
        project->undo();
    });
    steps->push_back([=] {
        std::printf("%s\n", *failures == 0 ? "strip test passed" : "strip test FAILED");
        std::fflush(stdout);
        QCoreApplication::exit(*failures == 0 ? 0 : 1);
    });

    auto next = std::make_shared<std::function<void(std::size_t)>>();
    *next = [steps, next, w](std::size_t i) {
        if (w.isNull() || i >= steps->size()) return;
        (*steps)[i]();
        QTimer::singleShot(300, w, [next, i] { (*next)(i + 1); });
    };
    QTimer::singleShot(1200, window, [next] { (*next)(0); });
}

} // namespace canawesome::app
