// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QGuiApplication>
#include <QRect>
#include <QScreen>
#include <QSettings>
#include <QWindow>

namespace canawesome::app {

// Where the main window was, kept in the settings ("window/geometry", "window/maximized") so the next start opens
// it in the same place and size. The geometry is the window's normal (not maximized) frame.

// True when at least 100 x 100 pixels of `r` are on some screen, so a window put there can be reached.
inline bool reachable(const QRect& r)
{
    for (const QScreen* s : QGuiApplication::screens()) {
        const QRect on = s->availableGeometry().intersected(r);
        if (on.width() >= 100 && on.height() >= 100) return true;
    }
    return false;
}

// Where the main window was last time, when it is still on a screen: nothing on a first start, or when that
// place is off every screen now (a monitor was unplugged).
inline QRect savedWindowGeometry()
{
    const QRect g = QSettings().value(QStringLiteral("window/geometry")).toRect();
    return g.isValid() && g.width() >= 400 && g.height() >= 300 && reachable(g) ? g : QRect();
}

inline bool savedWindowMaximized()
{
    return QSettings().value(QStringLiteral("window/maximized")).toBool();
}

// Follows `w` from now on and saves its place whenever it changes. A maximized or minimized window keeps the
// normal geometry saved before it, so un-maximizing next time goes back to it.
inline void trackWindowPlacement(QWindow* w)
{
    const auto save = [w] {
        QSettings s;
        const Qt::WindowStates st = w->windowStates();
        if (st & Qt::WindowMinimized) return;
        // Folded down to the Record strip: the place to keep is the one it unfolds to.
        if (w->property("folded").toBool()) return;
        s.setValue(QStringLiteral("window/maximized"), static_cast<bool>(st & (Qt::WindowMaximized | Qt::WindowFullScreen)));
        if (!(st & (Qt::WindowMaximized | Qt::WindowFullScreen)) && w->isVisible()) s.setValue(QStringLiteral("window/geometry"), w->geometry());
    };
    QObject::connect(w, &QWindow::xChanged, w, save);
    QObject::connect(w, &QWindow::yChanged, w, save);
    QObject::connect(w, &QWindow::widthChanged, w, save);
    QObject::connect(w, &QWindow::heightChanged, w, save);
    QObject::connect(w, &QWindow::windowStateChanged, w, save);
}

} // namespace canawesome::app
