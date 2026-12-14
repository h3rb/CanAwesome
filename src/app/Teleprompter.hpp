// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <QWindow>

namespace canawesome::app {

// What the teleprompter window needs from outside QML: reading a script file, the displays it can go on (and
// which of them look like a prompter's own screen), and keeping itself out of recordings.
class Teleprompter : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
public:
    using QObject::QObject;

    // A script's text from a file: plain text or Markdown (headings, emphasis and list marks are taken out so
    // only what is read aloud shows). Empty and `error` set when it cannot be read.
    Q_INVOKABLE QString readScript(const QUrl& file);
    Q_INVOKABLE QString lastError() const { return error_; }

    // Every display, in Qt.application.screens order: {index, name, manufacturer, model, x, y, width, height,
    // prompter}. `prompter` is true for one that names itself a prompter (the Elgato Prompter is a USB screen
    // Windows sees as a monitor; glass prompters over an ordinary monitor, tablet or phone cannot be told apart).
    Q_INVOKABLE QVariantList displays() const;
    // The index of the first display that looks like a prompter, or -1.
    Q_INVOKABLE int prompterDisplay() const;
    // Keeps `window` out of recordings and screenshots (Windows 10 2004 and later). False where the system
    // cannot, so the page can say the script will show in a recording of that display.
    Q_INVOKABLE bool excludeFromCapture(QWindow* window) const;

private:
    QString error_;
};

} // namespace canawesome::app
