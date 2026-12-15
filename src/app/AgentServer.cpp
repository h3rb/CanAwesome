// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AgentServer.hpp"

#include "ProjectController.hpp"

#include "canawesome/core/Rpc.hpp"

#include <QLocalServer>
#include <QLocalSocket>

namespace canawesome::app {

AgentServer::AgentServer(QObject* parent) : QObject(parent) {}

AgentServer::~AgentServer()
{
    stop();
}

void AgentServer::setProject(ProjectController* project)
{
    if (project == project_) return;
    project_ = project;
    emit projectChanged();
    restart();
}

void AgentServer::setEnabled(bool on)
{
    if (on == enabled_) return;
    enabled_ = on;
    emit enabledChanged();
    restart();
}

void AgentServer::setName(const QString& name)
{
    if (name == name_ || name.isEmpty()) return;
    name_ = name;
    restart();
}

bool AgentServer::listening() const
{
    return server_ != nullptr && server_->isListening();
}

void AgentServer::setStatus(const QString& s)
{
    status_ = s;
    emit statusChanged();
}

void AgentServer::stop()
{
    if (server_ == nullptr) return;
    server_->close();
    delete server_; // its sockets are its children and go with it
    server_ = nullptr;
    clients_ = 0;
}

void AgentServer::restart()
{
    stop();
    if (!enabled_ || project_ == nullptr) {
        setStatus(enabled_ ? tr("Waiting for a project") : tr("Off"));
        return;
    }
    {
        // Is someone already answering on this name? Windows lets a second process open more instances of
        // the same pipe, so listen() alone would succeed and clients would reach either app at random.
        QLocalSocket probe;
        probe.connectToServer(name_);
        if (probe.waitForConnected(200)) {
            probe.disconnectFromServer();
            setStatus(tr("Another CanAwesome is already listening on %1").arg(name_));
            return;
        }
    }
    server_ = new QLocalServer(this);
    server_->setSocketOptions(QLocalServer::UserAccessOption); // only this user's processes may connect
    bool ok = server_->listen(name_);
    if (!ok && server_->serverError() == QAbstractSocket::AddressInUseError) {
        // Nothing answered, so this is a Unix socket file left behind by a crash.
        QLocalServer::removeServer(name_);
        ok = server_->listen(name_);
    }
    if (!ok) {
        setStatus(tr("Could not listen on %1: %2").arg(name_, server_->errorString()));
        stop();
        emit statusChanged();
        return;
    }
    connect(server_, &QLocalServer::newConnection, this, &AgentServer::accept);
    setStatus(tr("Listening on %1").arg(server_->fullServerName()));
}

void AgentServer::accept()
{
    while (server_ != nullptr && server_->hasPendingConnections()) {
        QLocalSocket* socket = server_->nextPendingConnection();
        ++clients_;
        emit statusChanged();
        connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
            --clients_;
            emit statusChanged();
            socket->deleteLater();
        });
        connect(socket, &QLocalSocket::readyRead, this, [this, socket] { serve(socket); });
        serve(socket); // anything that arrived with the connection
    }
}

void AgentServer::serve(QLocalSocket* socket)
{
    while (socket->canReadLine()) {
        const QByteArray line = socket->readLine(kMaxLine + 1).trimmed();
        if (line.isEmpty()) continue;
        if (project_ == nullptr) {
            socket->disconnectFromServer();
            return;
        }
        // Runs on the GUI thread, like a click: the bus is not thread-safe.
        // Steps it makes carry the agent's mark (the robot in the history sidebar).
        core::CommandBus& bus = project_->bus();
        const std::string before = bus.source();
        bus.setSource("agent");
        const auto reply = core::rpc::handleLine(bus, line.toStdString());
        bus.setSource(before);
        if (reply) {
            socket->write(QByteArray::fromStdString(*reply));
            socket->write("\n");
        }
    }
    if (socket->bytesAvailable() > kMaxLine) {
        socket->write(R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"request line too long"}})" "\n");
        socket->disconnectFromServer();
    }
}

} // namespace canawesome::app
