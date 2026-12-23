// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "CloseTest.hpp"

#include "RecorderController.hpp"
#include "ScreenMarks.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QRectF>
#include <QTimer>
#include <QVariant>

#include <cstdio>
#include <memory>

namespace canawesome::app {

namespace {

bool say(const QString& what, bool ok)
{
    std::printf("%s: %s\n", what.toUtf8().constData(), ok ? "ok" : "FAILED");
    std::fflush(stdout);
    return ok;
}

} // namespace

void startCloseTest(QQuickWindow* window, const QString& which)
{
    auto* page = window->findChild<QObject*>(QStringLiteral("recorderPage"));
    auto* rec = window->findChild<RecorderController*>(QStringLiteral("recorder"));
    auto* marks = window->findChild<QObject*>(QStringLiteral("recordMarks"));
    if (page == nullptr || rec == nullptr || marks == nullptr) {
        say(QStringLiteral("the Record tab is there"), false);
        QTimer::singleShot(0, window, [] { QCoreApplication::exit(1); });
        return;
    }
    const QString name = which == QStringLiteral("outline")    ? QStringLiteral("windowOutline")
                         : which == QStringLiteral("deck")     ? QStringLiteral("controlDeck")
                         : which == QStringLiteral("lamp")     ? QStringLiteral("faceLampWindow")
                         : which == QStringLiteral("prompter") ? QStringLiteral("teleprompterWindow")
                         : which == QStringLiteral("audio")    ? QStringLiteral("audioEditorWindow")
                                                               : QString();
    const auto target = [=]() -> QQuickWindow* {
        if (which != QStringLiteral("dimmer")) return window->findChild<QQuickWindow*>(name);
        QVariant found; // made on demand, one for each display
        const int display = rec->displays().value(0).toMap().value(QStringLiteral("index")).toInt();
        QMetaObject::invokeMethod(marks, "dimmerFor", Q_RETURN_ARG(QVariant, found), Q_ARG(QVariant, display));
        return qobject_cast<QQuickWindow*>(found.value<QObject*>());
    };

    QTimer::singleShot(1500, window, [=] {
        if (which == QStringLiteral("outline")) {
            // Set on the marks themselves, so the Record tab's saved choices stay as they are.
            ScreenMarks places;
            for (const QVariant& v : rec->windows()) {
                const QString handle = v.toMap().value(QStringLiteral("handle")).toString();
                if (places.windowBounds(handle).isEmpty()) continue;
                marks->setProperty("windowHandle", handle);
                marks->setProperty("outlineOn", true);
                break;
            }
        } else if (which == QStringLiteral("dimmer")) {
            const QVariantMap d = rec->displays().value(0).toMap();
            marks->setProperty("region", QVariantList{d.value(QStringLiteral("x")).toInt() + 100, d.value(QStringLiteral("y")).toInt() + 80, 480, 270});
            marks->setProperty("dimOn", true);
        } else if (which == QStringLiteral("deck")) {
            const QVariant folder = rec->property("outputFolder");
            QObject::connect(qGuiApp, &QCoreApplication::aboutToQuit, rec, [rec, folder] { rec->setProperty("outputFolder", folder); });
            const QString temp = QDir::temp().filePath(QStringLiteral("canawesome-close-test"));
            QDir().mkpath(temp);
            rec->setProperty("outputFolder", temp);
            rec->start({{QStringLiteral("target"), QStringLiteral("display")}, {QStringLiteral("fps"), 30}, {QStringLiteral("format"), QStringLiteral("mkv")}});
            page->setProperty("deckShown", true);
            std::printf("recording into %s\n", temp.toUtf8().constData());
        } else if (QQuickWindow* w = target(); w != nullptr) {
            w->show();
        }
    });
    QTimer::singleShot(4000, window, [=] {
        const QQuickWindow* w = target();
        if (!say(which + QStringLiteral(" is showing"), w != nullptr && w->isVisible() && window->isVisible())) {
            QCoreApplication::exit(1);
            return;
        }
        const auto stuck = std::make_shared<bool>(false);
        QObject::connect(qGuiApp, &QCoreApplication::aboutToQuit, window, [stuck] {
            if (!*stuck) say(QStringLiteral("closing the main window ends CanAwesome"), true);
        });
        QTimer::singleShot(5000, qGuiApp, [stuck] {
            *stuck = true;
            for (const QWindow* open : QGuiApplication::topLevelWindows())
                if (open->isVisible()) std::printf("still showing: %s\n", open->objectName().toUtf8().constData());
            say(QStringLiteral("closing the main window ends CanAwesome"), false);
            QCoreApplication::exit(1);
        });
        window->setProperty("closeAnyway", true); // no question about unsaved changes
        window->close();
    });
}

} // namespace canawesome::app
