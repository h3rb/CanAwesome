// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AgentServer.hpp"

#include "AgentMedia.hpp"
#include "ProjectController.hpp"

#include "canawesome/core/BuildInfo.hpp"
#include "canawesome/core/Mcp.hpp"
#include "canawesome/core/Rpc.hpp"

#include <QClipboard>
#include <QDateTime>
#include <QGuiApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>

#include <algorithm>
#include <cctype>

namespace canawesome::app {

namespace {

using core::Json;
namespace rpc = core::rpc;

// The network socket wants the token first, or it was wrong.
constexpr int kAuthRequired = -32003;

Json rpcError(const Json& id, int code, const std::string& message, const char* name = nullptr)
{
    Json e = {{"code", code}, {"message", message}};
    if (name != nullptr) e["data"] = {{"code", name}};
    return {{"jsonrpc", "2.0"}, {"id", id}, {"error", std::move(e)}};
}

QByteArray line(const Json& j)
{
    // Replace invalid UTF-8 rather than throw: a path from the file system may not be valid UTF-8.
    return QByteArray::fromStdString(j.dump(-1, ' ', false, Json::error_handler_t::replace)) + '\n';
}

QByteArray body(const Json& j)
{
    return QByteArray::fromStdString(j.dump(-1, ' ', false, Json::error_handler_t::replace));
}

int rpcCode(core::CommandError::Code c)
{
    switch (c) {
    case core::CommandError::Code::UnknownCommand: return rpc::kMethodNotFound;
    case core::CommandError::Code::InvalidParams: return rpc::kInvalidParams;
    default: return rpc::kFailed;
    }
}

QString agentName(const Json& request, const QString& fallback)
{
    if (request.is_object() && request.contains("agent") && request["agent"].is_string()) {
        const QString n = QString::fromStdString(request["agent"].get<std::string>()).trimmed().left(40);
        if (!n.isEmpty()) return n;
    }
    return fallback;
}

} // namespace

// One client: a local socket or a TCP connection, speaking JSON-RPC lines or HTTP.
struct AgentServer::Conn {
    QPointer<QIODevice> io;
    bool network = false;
    QString peer;        // for messages: an address, or "local socket"
    bool loopback = true;
    bool needToken = false;
    bool authed = false;
    enum class Mode { Unknown, Lines, Http } mode = Mode::Unknown;
    QByteArray buf;
    bool busy = false; // a request is being answered; the next waits
    QString agent = QStringLiteral("agent");

    void write(const QByteArray& bytes)
    {
        if (io != nullptr) io->write(bytes);
    }
    void close()
    {
        if (auto* l = qobject_cast<QLocalSocket*>(io.data())) {
            l->disconnectFromServer();
        } else if (auto* t = qobject_cast<QTcpSocket*>(io.data())) {
            t->disconnectFromHost(); // after what was written has gone
        }
    }
};

AgentServer::AgentServer(QObject* parent) : QObject(parent), media_(new AgentMedia(this))
{
    allow_ = agentnet::parseAllowList(allowedText_, allowLocal_);
}

AgentServer::~AgentServer()
{
    stop();
    stopNetwork();
}

void AgentServer::setProject(ProjectController* project)
{
    if (project == project_) return;
    project_ = project;
    emit projectChanged();
    restart();
    restartNetwork();
}

void AgentServer::setEnabled(bool on)
{
    if (on == enabled_) return;
    enabled_ = on;
    emit enabledChanged();
    restart();
    restartNetwork();
}

void AgentServer::setName(const QString& name)
{
    if (name == name_ || name.isEmpty()) return;
    name_ = name;
    restart();
}

void AgentServer::setNetwork(bool on)
{
    if (on == network_) return;
    network_ = on;
    emit networkChanged();
    restartNetwork();
}

void AgentServer::setPort(int port)
{
    if (port == port_ || port < 1 || port > 65535) return;
    port_ = port;
    emit networkChanged();
    restartNetwork();
}

void AgentServer::setAllowLocal(bool on)
{
    if (on == allowLocal_) return;
    allowLocal_ = on;
    allow_ = agentnet::parseAllowList(allowedText_, allowLocal_);
    emit networkChanged();
    restartNetwork();
}

void AgentServer::setAllowed(const QString& text)
{
    if (text == allowedText_) return;
    allowedText_ = text;
    allow_ = agentnet::parseAllowList(allowedText_, allowLocal_);
    emit networkChanged();
    restartNetwork(); // loopback only or every network, and the count in the status
}

void AgentServer::setToken(const QString& token)
{
    if (token == token_) return;
    token_ = token;
    emit networkChanged();
}

void AgentServer::setTokenLocal(bool on)
{
    if (on == tokenLocal_) return;
    tokenLocal_ = on;
    emit networkChanged();
}

QString AgentServer::newToken()
{
    return agentnet::newToken();
}

QString AgentServer::mcpUrl() const
{
    return QStringLiteral("http://127.0.0.1:%1/mcp").arg(port_);
}

QString AgentServer::claudeCommand() const
{
    QString cmd = QStringLiteral("claude mcp add --transport http canawesome %1").arg(mcpUrl());
    if (tokenLocal_) cmd += QStringLiteral(" --header \"Authorization: Bearer %1\"").arg(token_);
    return cmd;
}

void AgentServer::copyText(const QString& text) const
{
    if (auto* clipboard = QGuiApplication::clipboard()) clipboard->setText(text);
}

bool AgentServer::listening() const
{
    return (server_ != nullptr && server_->isListening()) || networkListening();
}

void AgentServer::setStatus(const QString& s)
{
    status_ = s;
    emit statusChanged();
}

void AgentServer::setNetworkStatus(const QString& s)
{
    networkStatus_ = s;
    emit statusChanged();
}

void AgentServer::refuse(const QString& who, const QString& why)
{
    lastRefused_ = tr("%1 at %2: %3").arg(who, QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")), why);
    emit statusChanged();
}

// ---- the local socket ----

void AgentServer::stop()
{
    if (server_ == nullptr) return;
    server_->close();
    delete server_; // its sockets are its children and go with it
    server_ = nullptr;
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
        const QString why = server_->errorString();
        stop();
        setStatus(tr("Could not listen on %1: %2").arg(name_, why));
        return;
    }
    connect(server_, &QLocalServer::newConnection, this, &AgentServer::acceptLocal);
    setStatus(tr("Listening on %1").arg(server_->fullServerName()));
}

void AgentServer::acceptLocal()
{
    while (server_ != nullptr && server_->hasPendingConnections()) {
        auto conn = std::make_shared<Conn>();
        conn->io = server_->nextPendingConnection();
        conn->peer = tr("local socket");
        conn->mode = Conn::Mode::Lines;
        track(conn);
    }
}

// ---- the network socket ----

void AgentServer::stopNetwork()
{
    for (QTcpServer* s : std::as_const(tcp_)) {
        s->close();
        delete s; // and its connections
    }
    tcp_.clear();
    sessions_.clear();
}

void AgentServer::restartNetwork()
{
    stopNetwork();
    if (!network_) {
        setNetworkStatus(tr("Off"));
        return;
    }
    if (!enabled_ || project_ == nullptr) {
        setNetworkStatus(enabled_ ? tr("Waiting for a project") : tr("Off until agents are allowed"));
        return;
    }
    if (!allow_.local && !allow_.remote()) {
        setNetworkStatus(tr("Not listening: allow this computer or list an address"));
        return;
    }
    if (token_.isEmpty()) {
        token_ = newToken();
        emit networkChanged(); // saved by the settings
    }
    // Loopback only, unless another computer may connect: then every network, and each peer is checked.
    QList<QHostAddress> addresses;
    if (allow_.remote()) {
        addresses = {QHostAddress(QHostAddress::Any)};
    } else {
        addresses = {QHostAddress(QHostAddress::LocalHost), QHostAddress(QHostAddress::LocalHostIPv6)};
    }
    QString why;
    for (const QHostAddress& a : addresses) {
        auto* s = new QTcpServer(this);
        if (!s->listen(a, static_cast<quint16>(port_))) {
            if (why.isEmpty() && a != QHostAddress(QHostAddress::LocalHostIPv6)) why = s->errorString(); // no IPv6 is fine
            delete s;
            continue;
        }
        connect(s, &QTcpServer::pendingConnectionAvailable, this, [this, s] { acceptTcp(s); });
        tcp_.append(s);
    }
    if (tcp_.isEmpty()) {
        setNetworkStatus(tr("Could not listen on port %1: %2").arg(port_).arg(why));
        return;
    }
    if (!allow_.remote()) {
        setNetworkStatus(tr("Listening on 127.0.0.1:%1, this computer only").arg(port_));
    } else {
        setNetworkStatus(tr("Listening on port %1 for %2%n allowed address(es)", nullptr, static_cast<int>(allow_.subnets.size()))
                             .arg(port_)
                             .arg(allow_.local ? tr("this computer and ") : QString()));
    }
}

void AgentServer::acceptTcp(QTcpServer* server)
{
    while (server->hasPendingConnections()) {
        QTcpSocket* socket = server->nextPendingConnection();
        const QHostAddress peer = agentnet::plain(socket->peerAddress());
        const QString who = peer.toString();
        if (!allow_.allows(peer)) {
            refuse(who, peer.isLoopback() ? tr("this computer is not allowed") : tr("not an allowed address"));
            socket->abort();
            socket->deleteLater();
            continue;
        }
        auto conn = std::make_shared<Conn>();
        conn->io = socket;
        conn->network = true;
        conn->peer = who;
        conn->loopback = peer.isLoopback();
        conn->needToken = !conn->loopback || tokenLocal_;
        track(conn);
    }
}

void AgentServer::track(const std::shared_ptr<Conn>& conn)
{
    QIODevice* io = conn->io;
    ++clients_;
    emit statusChanged();
    connect(io, &QObject::destroyed, this, [this] {
        --clients_;
        emit statusChanged();
    });
    if (auto* l = qobject_cast<QLocalSocket*>(io)) {
        connect(l, &QLocalSocket::disconnected, l, &QObject::deleteLater);
    } else if (auto* t = qobject_cast<QTcpSocket*>(io)) {
        connect(t, &QTcpSocket::disconnected, t, &QObject::deleteLater);
    }
    // The connection lives as long as its socket: the lambda holds it.
    connect(io, &QIODevice::readyRead, this, [this, conn] { serve(conn); });
    serve(conn); // anything that arrived with the connection
}

void AgentServer::serve(const std::shared_ptr<Conn>& conn)
{
    if (conn->io == nullptr) return;
    conn->buf += conn->io->readAll();
    while (!conn->busy && conn->io != nullptr) {
        if (conn->mode == Conn::Mode::Unknown) {
            // A JSON-RPC line starts with { or [; anything else on the network socket is HTTP.
            qsizetype i = 0;
            while (i < conn->buf.size() && std::isspace(static_cast<unsigned char>(conn->buf[i]))) ++i;
            if (i == conn->buf.size()) return;
            const char c = conn->buf[i];
            conn->mode = c == '{' || c == '[' ? Conn::Mode::Lines : Conn::Mode::Http;
        }
        const bool more = conn->mode == Conn::Mode::Lines ? serveLines(conn) : serveHttp(conn);
        if (!more) return;
    }
}

// One request off the buffer; true if another may follow at once.
bool AgentServer::serveLines(const std::shared_ptr<Conn>& conn)
{
    const qsizetype nl = conn->buf.indexOf('\n');
    if (nl < 0) {
        if (conn->buf.size() > kMaxLine) {
            conn->write(line(rpcError(nullptr, rpc::kInvalidRequest, "request line too long")));
            conn->buf.clear();
            conn->close();
        }
        return false;
    }
    const QByteArray text = conn->buf.left(nl).trimmed();
    conn->buf.remove(0, nl + 1);
    if (text.isEmpty()) return true;
    Json request;
    try {
        request = Json::parse(text.toStdString());
    } catch (const Json::exception& e) {
        conn->write(line(rpcError(nullptr, rpc::kParseError, std::string("parse error: ") + e.what())));
        return true;
    }
    // auth {token, client}: once per connection, before anything else when the token is needed.
    if (request.is_object() && request.value("method", std::string()) == "auth") {
        const Json id = request.value("id", Json());
        const Json params = request.value("params", Json::object());
        const QByteArray token = params.is_object() ? QByteArray::fromStdString(params.value("token", std::string())) : QByteArray();
        if (conn->needToken && !agentnet::sameToken(token, token_.toUtf8())) {
            refuse(conn->peer, token.isEmpty() ? tr("no token") : tr("wrong token"));
            conn->write(line(rpcError(id, kAuthRequired, token.isEmpty() ? "this connection needs the access token (Preferences > Agents > Network Security)"
                                                                          : "wrong access token")));
            conn->close();
            return false;
        }
        conn->authed = true;
        if (params.is_object() && params.contains("client") && params["client"].is_string()) {
            const QString client = QString::fromStdString(params["client"].get<std::string>()).trimmed().left(40);
            if (!client.isEmpty()) conn->agent = client;
        }
        if (!id.is_null()) conn->write(line({{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"ok", true}, {"agent", conn->agent.toStdString()}}}}));
        return true;
    }
    if (conn->needToken && !conn->authed) {
        refuse(conn->peer, tr("no token"));
        conn->write(line(rpcError(request.is_object() ? request.value("id", Json()) : Json(), kAuthRequired,
                                  "send auth {\"token\": ...} first (Preferences > Agents > Network Security)")));
        conn->close();
        return false;
    }
    conn->busy = true;
    auto sync = std::make_shared<bool>(true);
    dispatch(request, agentName(request, conn->agent), [this, conn, sync](std::optional<Json> reply) {
        if (reply) conn->write(line(*reply));
        conn->busy = false;
        if (!*sync) serve(conn); // answered later: go on with what came meanwhile
    });
    *sync = false;
    return !conn->busy;
}

bool AgentServer::serveHttp(const std::shared_ptr<Conn>& conn)
{
    using agentnet::httpResponse;
    agentnet::HttpRequest req;
    QByteArray why;
    const auto parsed = agentnet::parseHttp(conn->buf, req, &why, kMaxLine);
    if (parsed == agentnet::HttpParse::Incomplete) return false;
    if (parsed == agentnet::HttpParse::Bad) {
        conn->write(httpResponse(400, "text/plain", why + '\n', {}, true));
        conn->buf.clear();
        conn->close();
        return false;
    }
    const bool keep = req.keepAlive;
    const auto reply = [&](int status, const QByteArray& type, const QByteArray& text, const QList<QPair<QByteArray, QByteArray>>& headers = {}) {
        conn->write(httpResponse(status, type, text, headers, !keep));
        if (!keep) conn->close();
        return keep;
    };
    // A web page that got its name to point here (DNS rebinding) sends its own Host.
    if (!agentnet::hostHeaderOk(req.header("host"))) {
        refuse(conn->peer, tr("HTTP request for another host"));
        return reply(403, "text/plain", "Host must be an address or localhost\n");
    }
    QByteArray token = req.header("authorization");
    if (token.toLower().startsWith("bearer ")) token = token.mid(7).trimmed();
    const bool tokenOk = agentnet::sameToken(token, token_.toUtf8());
    // A browser sends Origin; a page may only come in with the token, which it cannot know.
    if (!req.header("origin").isEmpty() && !tokenOk) {
        refuse(conn->peer, tr("browser page without the token"));
        return reply(403, "text/plain", "browser pages need the access token\n");
    }
    if (conn->needToken && !tokenOk) {
        refuse(conn->peer, token.isEmpty() ? tr("no token") : tr("wrong token"));
        return reply(401, "text/plain", "send the access token: Authorization: Bearer <token> (Preferences > Agents > Network Security)\n",
                     {{"WWW-Authenticate", "Bearer realm=\"CanAwesome\""}});
    }
    const QString agent = conn->loopback ? QStringLiteral("agent") : tr("agent at %1").arg(conn->peer);
    if (req.path == "/" || req.path == "/health") {
        if (req.method != "GET") return reply(405, "text/plain", "GET only\n", {{"Allow", "GET"}});
        return reply(200, "application/json",
                     body({{"name", "CanAwesome"}, {"version", std::string(core::buildInfo().version)}, {"mcp", "/mcp"}, {"rpc", "/rpc"}}));
    }
    if (req.path == "/mcp") {
        handleMcp(conn, req);
        return !conn->busy && keep;
    }
    if (req.path == "/rpc") {
        if (req.method != "POST") return reply(405, "text/plain", "POST a JSON-RPC request\n", {{"Allow", "POST"}});
        Json request;
        try {
            request = Json::parse(req.body.toStdString());
        } catch (const Json::exception& e) {
            return reply(200, "application/json", body(rpcError(nullptr, rpc::kParseError, std::string("parse error: ") + e.what())));
        }
        conn->busy = true;
        auto sync = std::make_shared<bool>(true);
        dispatch(request, agentName(request, agent), [this, conn, sync, keep](std::optional<Json> r) {
            finishHttp(conn, r ? httpResponse(200, "application/json", body(*r), {}, !keep) : httpResponse(204, {}, {}, {}, !keep), !keep);
            if (!*sync) serve(conn);
        });
        *sync = false;
        return !conn->busy && keep;
    }
    return reply(404, "text/plain", "CanAwesome answers on /mcp (Model Context Protocol) and /rpc (JSON-RPC)\n");
}

void AgentServer::finishHttp(const std::shared_ptr<Conn>& conn, const QByteArray& response, bool close)
{
    conn->write(response);
    conn->busy = false;
    if (close) conn->close();
}

void AgentServer::handleMcp(const std::shared_ptr<Conn>& conn, const agentnet::HttpRequest& req)
{
    using agentnet::httpResponse;
    const bool close = !req.keepAlive;
    const QByteArray id = req.header("mcp-session-id");
    if (req.method == "DELETE") {
        sessions_.removeIf([&](const auto& s) { return s.first == id; });
        finishHttp(conn, httpResponse(200, {}, {}, {}, close), close);
        return;
    }
    if (req.method != "POST") {
        // No stream of server messages: every answer comes back on its request.
        finishHttp(conn, httpResponse(405, "text/plain", "POST MCP messages here\n", {{"Allow", "POST, DELETE"}}, close), close);
        return;
    }
    Json message;
    try {
        message = Json::parse(req.body.toStdString());
    } catch (const Json::exception& e) {
        finishHttp(conn, httpResponse(400, "application/json", body(core::mcp::Session::error(nullptr, -32700, std::string("parse error: ") + e.what())), {}, close),
                   close);
        return;
    }
    const bool initialize = message.is_object() && message.value("method", std::string()) == "initialize";
    std::shared_ptr<core::mcp::Session> session;
    QByteArray sessionId = id;
    QPointer<AgentServer> self(this);
    const auto makeSession = [self] {
        return std::make_shared<core::mcp::Session>([self](const Json& request, std::function<void(core::mcp::Reply)> done) {
            if (self == nullptr) {
                done({std::nullopt, "CanAwesome is closing"});
                return;
            }
            self->dispatch(request, agentName(request, QStringLiteral("agent")), [done](std::optional<Json> r) {
                done({std::move(r), "no answer"});
            });
        });
    };
    if (initialize) {
        session = makeSession();
        QByteArray random(16, Qt::Uninitialized);
        QRandomGenerator::system()->fillRange(reinterpret_cast<quint32*>(random.data()), 4);
        sessionId = random.toHex();
        sessions_.append({sessionId, session});
        while (sessions_.size() > kMaxSessions) sessions_.removeFirst();
    } else if (!id.isEmpty()) {
        const auto it = std::find_if(sessions_.begin(), sessions_.end(), [&](const auto& s) { return s.first == id; });
        if (it == sessions_.end()) {
            // An old session (the app restarted): the client starts a new one.
            finishHttp(conn, httpResponse(404, "text/plain", "unknown MCP session\n", {}, close), close);
            return;
        }
        session = it->second;
    } else {
        session = makeSession(); // a client that keeps no session
    }
    conn->busy = true;
    auto sync = std::make_shared<bool>(true);
    session->handle(message, [this, conn, session, sessionId, initialize, close, sync](std::optional<Json> r) {
        QList<QPair<QByteArray, QByteArray>> headers;
        if (initialize) headers.append({"Mcp-Session-Id", sessionId});
        finishHttp(conn, r ? httpResponse(200, "application/json", body(*r), headers, close) : httpResponse(202, {}, {}, headers, close), close);
        if (!*sync) serve(conn);
    });
    *sync = false;
}

// ---- requests ----

void AgentServer::dispatch(const Json& request, const QString& agent, std::function<void(std::optional<Json>)> done)
{
    if (!request.is_array()) {
        dispatchOne(request, agent, std::move(done));
        return;
    }
    if (request.empty()) {
        done(rpcError(nullptr, rpc::kInvalidRequest, "empty batch"));
        return;
    }
    // A batch, one request after another, like a person doing them in turn.
    struct Batch {
        std::vector<Json> requests;
        std::size_t next = 0;
        Json replies = Json::array();
        std::function<void(std::optional<Json>)> done;
    };
    auto batch = std::make_shared<Batch>();
    batch->requests.assign(request.begin(), request.end());
    batch->done = std::move(done);
    auto step = std::make_shared<std::function<void()>>();
    QPointer<AgentServer> self(this);
    *step = [self, batch, step, agent] {
        if (self == nullptr) return;
        if (batch->next >= batch->requests.size()) {
            auto finish = std::move(batch->done);
            Json replies = std::move(batch->replies);
            *step = nullptr;
            if (replies.empty()) {
                finish(std::nullopt);
            } else {
                finish(std::move(replies));
            }
            return;
        }
        const Json r = batch->requests[batch->next++];
        self->dispatchOne(r, agentName(r, agent), [batch, step](std::optional<Json> reply) {
            if (reply) batch->replies.push_back(std::move(*reply));
            if (*step) (*step)();
        });
    };
    (*step)();
}

void AgentServer::dispatchOne(const Json& request, const QString& agent, std::function<void(std::optional<Json>)> done)
{
    if (project_ == nullptr) {
        done(rpcError(request.is_object() ? request.value("id", Json()) : Json(), rpc::kFailed, "no project", "failed"));
        return;
    }
    const std::string method = request.is_object() && request.contains("method") && request["method"].is_string()
                                   ? request["method"].get<std::string>()
                                   : std::string();
    if (AgentMedia::handles(method) && request.value("jsonrpc", std::string()) == "2.0") {
        const bool notification = !request.contains("id");
        const Json id = notification ? Json() : request["id"];
        const Json params = request.value("params", Json::object());
        try {
            if (!params.is_object()) throw core::CommandError(core::CommandError::Code::InvalidParams, "params must be an object");
            media_->run(method, params, project_->project(), [id, notification, done](Json result, QString error) {
                if (notification) {
                    done(std::nullopt);
                } else if (!error.isEmpty()) {
                    done(rpcError(id, rpc::kFailed, error.toStdString(), "failed"));
                } else {
                    done(Json{{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}});
                }
            });
        } catch (const core::CommandError& e) {
            done(notification ? std::nullopt : std::optional<Json>(rpcError(id, rpcCode(e.code()), e.what(), e.codeName())));
        } catch (const std::exception& e) {
            done(notification ? std::nullopt : std::optional<Json>(rpcError(id, rpc::kFailed, e.what(), "failed")));
        }
        return;
    }
    // Everything else runs on the bus now, as a click would, marked as this agent's in the undo history.
    // Steps it makes carry the agent's mark (the robot in the history sidebar) and, in the log, its name.
    core::CommandBus& bus = project_->bus();
    const std::string before = bus.source();
    bus.setSource("agent");
    project_->setActingAgent(agent);
    std::optional<Json> reply = rpc::handle(bus, request);
    project_->setActingAgent(QString());
    bus.setSource(before);
    if (method == "commands.list" && reply && reply->contains("result") && (*reply)["result"].is_array()) {
        Json& list = (*reply)["result"];
        for (const Json& m : AgentMedia::describe()) list.push_back(m);
        std::sort(list.begin(), list.end(), [](const Json& a, const Json& b) { return a.value("name", std::string()) < b.value("name", std::string()); });
    }
    done(std::move(reply));
}

} // namespace canawesome::app
