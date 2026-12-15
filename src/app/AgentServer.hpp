// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QPair>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

#include <functional>
#include <memory>
#include <optional>

#include "AgentAccess.hpp"
#include "ProjectController.hpp"

#include "canawesome/core/CommandBus.hpp"

class QIODevice;
class QLocalServer;
class QTcpServer;

namespace canawesome::core::mcp {
class Session;
}

namespace canawesome::app {

class AgentMedia;

// The agent socket: JSON-RPC 2.0, one request per line, answered on the GUI thread by the project's command
// bus (core::rpc), plus look.* and listen.* (AgentMedia), which render on a worker thread. It listens only
// while `enabled`, which is off by default, in up to two places:
//  - the local socket `name` (a named pipe on Windows, a Unix socket elsewhere), which only the signed-in
//    user can open. `canawesome-cli call` and `canawesome-cli mcp` use it.
//  - with `network` on (Preferences > Agents > Network Security), a TCP port, on this computer only unless
//    `allowed` lists other addresses. It speaks the same JSON-RPC lines (after an `auth` request with the
//    token, when one is needed), and HTTP: POST /mcp is a Model Context Protocol server (streamable HTTP,
//    JSON replies) and POST /rpc takes JSON-RPC. Other computers always need the token; this computer only
//    with `tokenLocal`. A browser page is turned away unless it has the token.
// Every edit an agent makes is marked with its name in the undo history (ProjectController::setActingAgent).
class AgentServer : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(canawesome::app::ProjectController* project READ project WRITE setProject NOTIFY projectChanged)
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(QString name READ name WRITE setName NOTIFY statusChanged)
    Q_PROPERTY(bool listening READ listening NOTIFY statusChanged)
    Q_PROPERTY(int clients READ clients NOTIFY statusChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    // The network socket.
    Q_PROPERTY(bool network READ network WRITE setNetwork NOTIFY networkChanged)
    Q_PROPERTY(int port READ port WRITE setPort NOTIFY networkChanged)
    Q_PROPERTY(bool allowLocal READ allowLocal WRITE setAllowLocal NOTIFY networkChanged)
    Q_PROPERTY(QString allowed READ allowed WRITE setAllowed NOTIFY networkChanged)
    Q_PROPERTY(QString token READ token WRITE setToken NOTIFY networkChanged)
    Q_PROPERTY(bool tokenLocal READ tokenLocal WRITE setTokenLocal NOTIFY networkChanged)
    Q_PROPERTY(bool networkListening READ networkListening NOTIFY statusChanged)
    Q_PROPERTY(QString networkStatus READ networkStatus NOTIFY statusChanged)
    Q_PROPERTY(QStringList allowedProblems READ allowedProblems NOTIFY networkChanged)
    Q_PROPERTY(QString lastRefused READ lastRefused NOTIFY statusChanged)
    Q_PROPERTY(QString mcpUrl READ mcpUrl NOTIFY networkChanged)

public:
    // The socket's default name; canawesome-cli uses the same one.
    static constexpr const char* kDefaultName = "canawesome-agent";
    static constexpr int kDefaultPort = 47800;
    // Longest request line (or HTTP body) accepted; a client that sends more is disconnected.
    static constexpr qsizetype kMaxLine = 4 * 1024 * 1024;
    // MCP sessions kept at once on the network socket; the oldest goes first.
    static constexpr int kMaxSessions = 32;

    explicit AgentServer(QObject* parent = nullptr);
    ~AgentServer() override;

    ProjectController* project() const { return project_; }
    void setProject(ProjectController* project);
    bool enabled() const { return enabled_; }
    void setEnabled(bool on);
    QString name() const { return name_; }
    void setName(const QString& name);
    bool listening() const;
    int clients() const { return clients_; }
    QString status() const { return status_; }

    bool network() const { return network_; }
    void setNetwork(bool on);
    int port() const { return port_; }
    void setPort(int port);
    bool allowLocal() const { return allowLocal_; }
    void setAllowLocal(bool on);
    QString allowed() const { return allowedText_; }
    void setAllowed(const QString& text);
    QString token() const { return token_; }
    void setToken(const QString& token);
    bool tokenLocal() const { return tokenLocal_; }
    void setTokenLocal(bool on);
    bool networkListening() const { return !tcp_.isEmpty(); }
    QString networkStatus() const { return networkStatus_; }
    QStringList allowedProblems() const { return allow_.problems; }
    QString lastRefused() const { return lastRefused_; }
    QString mcpUrl() const;

    Q_INVOKABLE static QString newToken();
    // The command that adds this app to Claude Code as an MCP server, with the token when one is needed.
    Q_INVOKABLE QString claudeCommand() const;
    Q_INVOKABLE void copyText(const QString& text) const;

    // Handles one JSON-RPC request or batch from an agent called `agent` and calls `done` with the reply
    // (nullopt for notifications), now or, for look.* and listen.*, once rendered.
    void dispatch(const core::Json& request, const QString& agent, std::function<void(std::optional<core::Json>)> done);

signals:
    void projectChanged();
    void enabledChanged();
    void networkChanged();
    void statusChanged();

private:
    struct Conn;
    void restart();
    void stop();
    void restartNetwork();
    void stopNetwork();
    void acceptLocal();
    void acceptTcp(QTcpServer* server);
    void track(const std::shared_ptr<Conn>& conn);
    void serve(const std::shared_ptr<Conn>& conn);
    bool serveLines(const std::shared_ptr<Conn>& conn);
    bool serveHttp(const std::shared_ptr<Conn>& conn);
    void dispatchOne(const core::Json& request, const QString& agent, std::function<void(std::optional<core::Json>)> done);
    void handleMcp(const std::shared_ptr<Conn>& conn, const agentnet::HttpRequest& request);
    void finishHttp(const std::shared_ptr<Conn>& conn, const QByteArray& response, bool close);
    void refuse(const QString& who, const QString& why);
    void setStatus(const QString& s);
    void setNetworkStatus(const QString& s);

    QPointer<ProjectController> project_;
    bool enabled_ = false;
    QString name_ = QString::fromLatin1(kDefaultName);
    QLocalServer* server_ = nullptr;
    int clients_ = 0;
    QString status_;

    bool network_ = false;
    int port_ = kDefaultPort;
    bool allowLocal_ = true;
    QString allowedText_;
    agentnet::AllowList allow_;
    QString token_;
    bool tokenLocal_ = false;
    QList<QTcpServer*> tcp_;
    QString networkStatus_;
    QString lastRefused_;
    AgentMedia* media_ = nullptr;
    // MCP sessions on the network socket, by Mcp-Session-Id, oldest first.
    QList<QPair<QByteArray, std::shared_ptr<core::mcp::Session>>> sessions_;
};

} // namespace canawesome::app
