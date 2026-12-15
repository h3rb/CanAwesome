// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/core/CommandBus.hpp"
#include "canawesome/core/Timeline.hpp"

#include <QObject>
#include <QString>
#include <QThreadPool>

#include <functional>
#include <memory>
#include <string>

class QTemporaryDir;

namespace canawesome::app {

// How agents see and hear the project: look.frame, look.frames, look.video and listen.audio render a part of
// the timeline through the exporter (the same pictures and sound an export makes) on a worker thread, so
// the window keeps going meanwhile. The whole picture by default; `tracks` or `clip` render only those, as
// recorded (without the project's look and zooms). Pictures and sound come back inline as base64 (MCP turns
// them into image and audio content), or as files. Served by AgentServer next to the command bus, and
// listed in its commands.list, so the CLI, the socket and MCP all have them.
class AgentMedia : public QObject {
    Q_OBJECT

public:
    explicit AgentMedia(QObject* parent = nullptr);
    ~AgentMedia() override;

    [[nodiscard]] static bool handles(const std::string& method);
    // The methods as commands.list entries: [{name, summary, params, undoable: false}].
    [[nodiscard]] static core::Json describe();

    // What a request asks for, checked against the project, or a CommandError (invalid params, failed).
    // Then renders it off the GUI thread and calls `done` on the GUI thread with the result, or with an
    // error message (result null). `done` is not called if this object is gone by then.
    using Done = std::function<void(core::Json result, QString error)>;
    void run(const std::string& method, core::Json params, const core::Project& project, Done done);

    // The longest stretch listen.audio and look.video render, in seconds.
    static constexpr double kMaxSeconds = 600;
    // Larger files are not sent inline but kept, with their path.
    static constexpr qint64 kMaxInlineBytes = 24 * 1024 * 1024;

private:
    QString scratch(); // a temporary folder of our own, removed when the app ends
    QThreadPool pool_; // one render at a time
    std::unique_ptr<QTemporaryDir> dir_;
    int serial_ = 0;
};

} // namespace canawesome::app
