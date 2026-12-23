// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/capture/AudioLevels.hpp"

#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <memory>

namespace canawesome::app {

// The Record strip's meters before recording: listens to `sources` and says how loud each one is. Nothing is
// kept or written. An empty list lets every device go.
class SourceLevels : public QObject {
    Q_OBJECT
    QML_ELEMENT
    // Device ids as RecorderController lists them; "default-system" is computer audio.
    Q_PROPERTY(QStringList sources READ sources WRITE setSources NOTIFY sourcesChanged)
    // By device id: the level now in dBFS, and why a device cannot be heard (only those that cannot).
    Q_PROPERTY(QVariantMap levels READ levels NOTIFY levelsChanged)
    Q_PROPERTY(QVariantMap problems READ problems NOTIFY problemsChanged)

public:
    explicit SourceLevels(QObject* parent = nullptr);

    QStringList sources() const { return sources_; }
    void setSources(const QStringList& ids);
    QVariantMap levels() const { return levels_; }
    QVariantMap problems() const { return problems_; }

signals:
    void sourcesChanged();
    void levelsChanged();
    void problemsChanged();

private:
    void poll();

    QStringList sources_;
    QVariantMap levels_, problems_;
    std::unique_ptr<capture::AudioLevels> listener_; // made when there is first something to listen to
    QTimer timer_;
};

} // namespace canawesome::app
