// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "SourceLevels.hpp"

#include <string>
#include <vector>

namespace canawesome::app {

SourceLevels::SourceLevels(QObject* parent) : QObject(parent)
{
    timer_.setInterval(50);
    connect(&timer_, &QTimer::timeout, this, &SourceLevels::poll);
}

void SourceLevels::setSources(const QStringList& ids)
{
    if (ids == sources_) return;
    sources_ = ids;
    if (!listener_ && !ids.isEmpty()) listener_ = std::make_unique<capture::AudioLevels>();
    if (listener_) {
        std::vector<std::string> list;
        for (const QString& id : ids) list.push_back(id.toStdString());
        listener_->listen(std::move(list));
    }
    if (ids.isEmpty()) {
        timer_.stop();
    } else {
        timer_.start();
    }
    emit sourcesChanged();
    poll();
}

void SourceLevels::poll()
{
    QVariantMap levels, problems;
    if (listener_) {
        for (const auto& l : listener_->levels()) {
            const QString id = QString::fromStdString(l.id);
            levels.insert(id, l.db);
            if (!l.problem.empty()) problems.insert(id, QString::fromStdString(l.problem));
        }
    }
    if (levels != levels_) {
        levels_ = levels;
        emit levelsChanged();
    }
    if (problems != problems_) {
        problems_ = problems;
        emit problemsChanged();
    }
}

} // namespace canawesome::app
