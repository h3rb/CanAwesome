// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "LampTest.hpp"

#include "FaceLamp.hpp"
#include "RecorderController.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QMouseEvent>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QTimer>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

namespace canawesome::app {

namespace {

bool say(const char* what, bool ok)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    std::fflush(stdout);
    return ok;
}

void mouse(QWindow* w, QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons held)
{
    QMouseEvent e(type, at, w->mapToGlobal(at), button, held, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &e);
}

bool near(QColor a, QColor b)
{
    return std::abs(a.red() - b.red()) < 12 && std::abs(a.green() - b.green()) < 12 && std::abs(a.blue() - b.blue()) < 12;
}

} // namespace

void startLampTest(QQuickWindow* window, const QString& folderPath)
{
    auto* page = window->findChild<QObject*>(QStringLiteral("recorderPage"));
    auto* rec = window->findChild<RecorderController*>(QStringLiteral("recorder"));
    auto* lamp = window->findChild<QQuickWindow*>(QStringLiteral("faceLampWindow"));
    auto* video = lamp != nullptr ? lamp->findChild<LampVideo*>(QStringLiteral("lampVideo")) : nullptr;
    auto* tick = window->findChild<QObject*>(QStringLiteral("showFaceLamp"));
    if (page == nullptr || rec == nullptr || lamp == nullptr || video == nullptr || tick == nullptr) {
        say("the lamp and the Record tab are there", false);
        QTimer::singleShot(0, window, [] { QCoreApplication::exit(1); });
        return;
    }
    const QDir folder(folderPath);
    QDir().mkpath(folder.absolutePath());

    const auto pixel = [lamp](double fx, double fy) {
        const QImage g = lamp->grabWindow();
        return g.isNull() ? QColor() : g.pixelColor(static_cast<int>(fx * (g.width() - 1)), static_cast<int>(fy * (g.height() - 1)));
    };
    const auto light = [lamp] { return lamp->property("light").value<QColor>(); };
    const auto grab = [lamp, folder](const char* name) { return say(name, lamp->grabWindow().save(folder.filePath(QString::fromLatin1(name)))); };
    const auto open = [lamp] { QMetaObject::invokeMethod(lamp, "open", Q_ARG(QVariant, true)); };
    // Drags by a quarter of the window across and a quarter up.
    const auto drag = [lamp] {
        const QPointF from(lamp->width() * 0.4, lamp->height() * 0.7);
        const QPointF by(lamp->width() * 0.25, -lamp->height() * 0.25);
        mouse(lamp, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 20; ++i) mouse(lamp, QEvent::MouseMove, from + by * i / 20.0, Qt::NoButton, Qt::LeftButton);
        mouse(lamp, QEvent::MouseButtonRelease, from + by, Qt::LeftButton, Qt::NoButton);
    };
    const auto set = [lamp](const char* name, const QVariant& v) { lamp->setProperty(name, v); };
    const auto number = [lamp](const char* name) { return lamp->property(name).toDouble(); };
    const auto record = [page] {
        page->setProperty("whileRecording", QStringLiteral("open"));
        const QVariantMap config{{QStringLiteral("target"), QStringLiteral("display")}, {QStringLiteral("fps"), 30}, {QStringLiteral("format"), QStringLiteral("mkv")}};
        QMetaObject::invokeMethod(page, "begin", Q_ARG(QVariant, QVariant(config)));
    };
    const auto tickLamp = [tick](bool on) {
        if (tick->property("checked").toBool() != on) {
            QMetaObject::invokeMethod(tick, "toggle");
            QMetaObject::invokeMethod(tick, "toggled");
        }
    };
    const auto idle = [rec] { return !rec->recording() && !rec->saving(); };
    const auto place = std::make_shared<QRect>();
    // Its recordings go in the test's folder; the last step puts back where they went.
    const QVariant outputFolder = rec->property("outputFolder");
    rec->setProperty("outputFolder", folder.absolutePath());

    struct Step {
        int wait;
        std::function<bool()> run;
    };
    std::vector<Step> steps{
        {1500, [=] {
             QMetaObject::invokeMethod(lamp, "resetToDefault");
             set("shape", QStringLiteral("square"));
             set("keepOpen", true);
             set("startFullScreen", false);
             open();
             return say("Configure opens the lamp", lamp->isVisible()) && say("its title", lamp->title() == QStringLiteral("Lamp for Webcam"));
         }},
        {800, [=] {
             return say("2200 K to start with", near(light(), QColor(255, 146, 39))) && say("Square fills the window", near(pixel(0.02, 0.9), light()))
                    && grab("lamp-square.png");
         }},
        {100, [=] {
             lamp->resize(640, 400);
             lamp->setPosition(lamp->position() + QPoint(37, 21));
             set("shape", QStringLiteral("circle"));
             return true;
         }},
        {700, [=] {
             *place = lamp->geometry();
             return say("Circle fits the window", near(pixel(0.5, 0.97), light()) && near(pixel(0.5, 0.5), light()) && near(pixel(0.1, 0.5), Qt::black)
                                                      && near(pixel(0.22, 0.05), Qt::black))
                    && grab("lamp-circle.png");
         }},
        {100, [=] { set("shape", QStringLiteral("ring")); return true; }},
        {500, [=] {
             return say("Ring has a dark middle", near(pixel(0.5, 0.96), light()) && near(pixel(0.5, 0.5), Qt::black)) && grab("lamp-ring.png");
         }},
        {100, [=] {
             set("shape", QStringLiteral("square"));
             set("intensity", 0.5);
             const double hue = number("hue");
             const double saturation = number("saturation");
             drag();
             return say("dragging changes the hue and the intensity", std::abs(number("hue") - hue - 0.25) < 0.03 && std::abs(number("intensity") - 0.75) < 0.03
                                                                           && std::abs(number("saturation") - saturation) < 0.001);
         }},
        {100, [=] {
             set("dragMode", QStringLiteral("hue-saturation"));
             set("saturation", 0.5);
             const double intensity = number("intensity");
             drag();
             const bool first = say("or the hue and the saturation", std::abs(number("saturation") - 0.75) < 0.03 && std::abs(number("intensity") - intensity) < 0.001);
             set("dragMode", QStringLiteral("intensity"));
             set("intensity", 0.5);
             const double hue = number("hue");
             drag();
             return first && say("or the intensity alone", std::abs(number("hue") - hue) < 0.001 && std::abs(number("intensity") - 0.75) < 0.03);
         }},
        {100, [=] { QMetaObject::invokeMethod(lamp, "toggleFullScreen"); return true; }},
        {1500, [=] {
             return say("full screen on its display", lamp->visibility() == QWindow::FullScreen && lamp->size() == lamp->screen()->size()) && grab("lamp-full.png");
         }},
        {3500, [=] {
             auto* buttons = lamp->findChild<QQuickItem*>(QStringLiteral("lampButtons"));
             const bool hidden = say("the buttons go away", buttons != nullptr && !buttons->isVisible());
             mouse(lamp, QEvent::MouseMove, QPointF(lamp->width() * 0.3, lamp->height() * 0.6), Qt::NoButton, Qt::NoButton);
             const bool still = say("and stay away over the light", !buttons->property("shown").toBool());
             mouse(lamp, QEvent::MouseMove, QPointF(lamp->width() - 60, 40), Qt::NoButton, Qt::NoButton);
             return hidden && still && say("the top right brings them", buttons->property("shown").toBool());
         }},
        {500, [=] {
             auto* x = lamp->findChild<QQuickItem*>(QStringLiteral("lampClose"));
             const bool there = say("with an X", x != nullptr && x->isVisible()) && grab("lamp-full-buttons.png");
             mouse(lamp, QEvent::MouseMove, x->mapToScene(QPointF(x->width() / 2, x->height() / 2)), Qt::NoButton, Qt::NoButton);
             return there;
         }},
        {600, [=] {
             auto* x = lamp->findChild<QQuickItem*>(QStringLiteral("lampClose"));
             const QPointF at = x->mapToScene(QPointF(x->width() / 2, x->height() / 2));
             mouse(lamp, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
             std::printf("X at %.0f,%.0f: hovered %d, pressed %d\n", at.x(), at.y(), x->property("hovered").toBool(), x->property("pressed").toBool());
             mouse(lamp, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
             return say("which closes it", !lamp->isVisible());
         }},
        {500, [=] { open(); return true; }},
        {1200, [=] {
             const bool full = say("it opens full screen again", lamp->visibility() == QWindow::FullScreen);
             QMetaObject::invokeMethod(lamp, "toggleFullScreen");
             return full;
         }},
        {1200, [=] {
             std::printf("place: %d,%d %dx%d, was %d,%d %dx%d\n", lamp->x(), lamp->y(), lamp->width(), lamp->height(), place->x(), place->y(), place->width(), place->height());
             return say("To Window goes back where it was", lamp->visibility() == QWindow::Windowed && lamp->geometry() == *place);
         }},
        {100, [=] {
             lamp->close();
             open();
             return true;
         }},
        {800, [=] { return say("closed and opened, it is in the same place", lamp->isVisible() && lamp->geometry() == *place); }},
        {100, [=] {
             mouse(lamp, QEvent::MouseButtonPress, QPointF(60, 60), Qt::RightButton, Qt::RightButton);
             mouse(lamp, QEvent::MouseButtonRelease, QPointF(60, 60), Qt::RightButton, Qt::NoButton);
             return true;
         }},
        {700, [=] {
             auto* menu = lamp->findChild<QObject*>(QStringLiteral("lampMenu"));
             const bool shown = say("right-click opens the menu", menu != nullptr && menu->property("opened").toBool());
             int i = 0;
             for (QWindow* w : QGuiApplication::topLevelWindows())
                 if (auto* q = qobject_cast<QQuickWindow*>(w); q != nullptr && q != lamp && q != window && q->isVisible())
                     q->grabWindow().save(folder.filePath(QStringLiteral("lamp-menu-%1.png").arg(i++)));
             auto* sub = lamp->findChild<QObject*>(QStringLiteral("lampShapeMenu"));
             QMetaObject::invokeMethod(sub, "open");
             return shown;
         }},
        {500, [=] {
             int i = 0;
             for (QWindow* w : QGuiApplication::topLevelWindows())
                 if (auto* q = qobject_cast<QQuickWindow*>(w); q != nullptr && q != lamp && q != window && q->isVisible())
                     q->grabWindow().save(folder.filePath(QStringLiteral("lamp-shapes-%1.png").arg(i++)));
             QMetaObject::invokeMethod(lamp->findChild<QObject*>(QStringLiteral("lampShapeMenu")), "close");
             QMetaObject::invokeMethod(lamp->findChild<QObject*>(QStringLiteral("lampMenu")), "close");
             auto* dialog = lamp->findChild<QQuickWindow*>(QStringLiteral("lampColorDialog"));
             if (dialog == nullptr) return say("the colour dialog is there", false);
             QMetaObject::invokeMethod(dialog, "start");
             return true;
         }},
        {700, [=] {
             auto* dialog = lamp->findChild<QQuickWindow*>(QStringLiteral("lampColorDialog"));
             const QColor before = light();
             const bool saved = say("lamp-color.png", dialog->grabWindow().save(folder.filePath(QStringLiteral("lamp-color.png"))));
             QMetaObject::invokeMethod(lamp, "setLight", Q_ARG(QVariant, QColor(0, 128, 255)));
             const bool live = say("a colour shows at once", near(light(), QColor(0, 128, 255)));
             QMetaObject::invokeMethod(dialog, "finish", Q_ARG(QVariant, false));
             const bool back = say("Cancel puts the old one back", near(light(), before));
             QMetaObject::invokeMethod(dialog, "start");
             QMetaObject::invokeMethod(lamp, "setLight", Q_ARG(QVariant, QColor(0, 128, 255)));
             QMetaObject::invokeMethod(dialog, "finish", Q_ARG(QVariant, true));
             return saved && live && back && say("OK keeps the new one", near(light(), QColor(0, 128, 255)));
         }},
    };
    for (const char* name : {"loop.gif", "loop.mp4"}) {
        const QString file = folder.filePath(QString::fromLatin1(name));
        if (!QFile::exists(file)) continue;
        const bool gif = file.endsWith(QStringLiteral(".gif"));
        steps.push_back({100, [=] { set("intensity", 1.0); set("shape", QStringLiteral("circle")); set("video", QUrl::fromLocalFile(file)); return true; }});
        steps.push_back({3500, [=] {
                             std::printf("%s: %d pictures, %d rounds %s\n", file.toUtf8().constData(), video->shown(), video->loops(), video->error().toUtf8().constData());
                             return say("it plays in a loop", video->ready() && video->shown() > 20 && (gif || video->loops() >= 1))
                                    && grab(gif ? "lamp-gif.png" : "lamp-video.png");
                         }});
    }
    const std::vector<Step> rest{
        {100, [=] { set("video", QUrl::fromLocalFile(folder.filePath(QStringLiteral("none.mp4")))); return true; }},
        {800, [=] {
             const bool told = say("a file it cannot play says so", !video->error().isEmpty());
             QMetaObject::invokeMethod(lamp, "resetToDefault");
             return told && say("Reset to Default", near(light(), QColor(255, 146, 39)) && lamp->property("video").toUrl().isEmpty()
                                                        && lamp->property("dragMode").toString() == QStringLiteral("hue-intensity"));
         }},
        {300, [=] { return grab("lamp-reset.png"); }},
        // Recording with the box not ticked and the lamp open: it stays, and so does the box.
        {100, [=] { tickLamp(false); record(); return say("recording", rec->recording()); }},
        {1500, [=] {
             const bool there = say("not ticked: an open lamp stays", lamp->isVisible() && !tick->property("checked").toBool());
             rec->stop();
             return there;
         }},
        {3000, [=] {
             const bool kept = say("Keep Open keeps it after recording", idle() && lamp->isVisible());
             lamp->close();
             record();
             return kept;
         }},
        {1500, [=] {
             const bool away = say("not ticked: a closed lamp stays closed", rec->recording() && !lamp->isVisible());
             rec->stop();
             return away;
         }},
        {3000, [=] { tickLamp(true); set("keepOpen", false); record(); return true; }},
        {1500, [=] {
             const bool shows = say("ticked: recording opens it", rec->recording() && lamp->isVisible());
             rec->stop();
             return shows;
         }},
        {3000, [=] {
             const bool gone = say("Keep Open off closes it after recording", idle() && !lamp->isVisible());
             tickLamp(false);
             set("keepOpen", true);
             rec->setProperty("outputFolder", outputFolder);
             return gone && say("record-tab.png", window->grabWindow().save(folder.filePath(QStringLiteral("record-tab.png"))));
         }},
        // The last window to close ends the app, lamp or no lamp.
        {100, [=] {
             open();
             QObject::connect(qGuiApp, &QGuiApplication::lastWindowClosed, window, [] { say("closing CanAwesome closes the lamp", true); });
             window->setProperty("closeAnyway", true);
             window->close();
             return say("the lamp closed with it", !lamp->isVisible());
         }},
        {3000, [] { return say("CanAwesome quit", false); }},
    };
    steps.insert(steps.end(), rest.begin(), rest.end());

    const auto all = std::make_shared<std::vector<Step>>(std::move(steps));
    const auto next = std::make_shared<std::function<void(std::size_t)>>();
    *next = [all, next, window](std::size_t i) {
        if (i >= all->size()) return;
        QTimer::singleShot((*all)[i].wait, window, [all, next, i] {
            if ((*all)[i].run()) (*next)(i + 1);
            else QCoreApplication::exit(1);
        });
    };
    (*next)(0);
}

} // namespace canawesome::app
