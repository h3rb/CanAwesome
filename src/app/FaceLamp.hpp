// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QImage>
#include <QObject>
#include <QQuickItem>
#include <QRect>
#include <QString>
#include <QUrl>
#include <QWindow>
#include <QtQml/qqmlregistration.h>

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace canawesome::app {

// What the face lamp's window (FaceLampWindow.qml) needs from outside QML.
class FaceLamp : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
public:
    using QObject::QObject;

    // Whether enough of a saved place is still on a display to reach it (a monitor may have been unplugged).
    Q_INVOKABLE bool reachable(const QRect& place) const;
    // Puts the window, not showing yet, at `place` as a plain window, whatever it was when it was closed.
    // `activate` false: showing it leaves the keyboard with the app in front, such as a game being recorded.
    Q_INVOKABLE void prepare(QWindow* window, const QRect& place, bool activate) const;
};

// Plays a video or an animated picture over and over, without its sound, filling the item (what does not fit
// the item's proportions is cropped). It decodes on a thread of its own, and only while `playing`.
class LampVideo : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QUrl source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY playingChanged)
    // True once a picture of `source` is there to show.
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    // Why `source` cannot be played; empty while it can.
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    // Pictures shown so far, and times it went back to the start.
    Q_PROPERTY(int shown READ shown NOTIFY frameShown)
    Q_PROPERTY(int loops READ loops NOTIFY frameShown)

public:
    explicit LampVideo(QQuickItem* parent = nullptr);
    ~LampVideo() override;

    QUrl source() const { return source_; }
    void setSource(const QUrl& source);
    bool playing() const { return playing_; }
    void setPlaying(bool on);
    bool ready() const { return !image_.isNull(); }
    QString error() const { return error_; }
    int shown() const { return shown_; }
    int loops() const { return loops_; }

signals:
    void sourceChanged();
    void playingChanged();
    void readyChanged();
    void errorChanged();
    void frameShown();

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override;
    void geometryChange(const QRectF& now, const QRectF& before) override;

private:
    void restart();
    void stopWorker();
    void work(const std::string& path, quint64 run);
    void take(const QImage& image, int loops, quint64 run);
    void fail(const QString& why, quint64 run);

    QUrl source_;
    bool playing_ = false;
    QImage image_;
    bool imageNew_ = false;
    QString error_;
    int shown_ = 0;
    int loops_ = 0;

    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    quint64 run_ = 0; // which worker a picture came from: one from a stopped worker is dropped
};

} // namespace canawesome::app
