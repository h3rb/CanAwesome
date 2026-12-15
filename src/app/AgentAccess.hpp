// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QHash>
#include <QHostAddress>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>

// Who may use the agent network socket, and the little HTTP it speaks (AgentServer). Kept apart so the
// tests can check them without a window.
namespace canawesome::app::agentnet {

// Preferences > Agents > Network Security: this computer (loopback) if allowed, plus the addresses and
// subnets listed one per line ("192.168.1.20", "192.168.1.0/24", "fd00::/8", "localhost"; # starts a note).
struct AllowList {
    bool local = true;
    QList<QPair<QHostAddress, int>> subnets;
    QStringList problems; // lines that are not an address or subnet, as "line N: text"

    // An address that is not this computer: the socket has to listen on every network, not just loopback.
    [[nodiscard]] bool remote() const { return !subnets.isEmpty(); }
    [[nodiscard]] bool allows(const QHostAddress& peer) const;
};
AllowList parseAllowList(const QString& text, bool allowLocal);

// An IPv4 address reached over IPv6 (::ffff:1.2.3.4) as plain IPv4.
QHostAddress plain(const QHostAddress& address);

// The Host header names this computer or an address, not a web site: a page in a browser that got a name to
// point at 127.0.0.1 (DNS rebinding) sends its own name, and is turned away.
bool hostHeaderOk(const QByteArray& host);

// Compares in a time that does not depend on where they differ.
bool sameToken(const QByteArray& a, const QByteArray& b);

// A fresh access token: 32 random bytes as base64url.
QString newToken();

struct HttpRequest {
    QByteArray method;
    QByteArray path; // without the query
    QHash<QByteArray, QByteArray> headers; // names in lower case
    QByteArray body;
    bool keepAlive = true;
    [[nodiscard]] QByteArray header(const QByteArray& name) const { return headers.value(name); }
};
enum class HttpParse { Incomplete, Done, Bad };
// Takes one whole request off the front of `buffer`. Bad: `why` says what (and the connection should close).
HttpParse parseHttp(QByteArray& buffer, HttpRequest& out, QByteArray* why, qsizetype maxBody);
QByteArray httpResponse(int status, const QByteArray& contentType, const QByteArray& body,
                        const QList<QPair<QByteArray, QByteArray>>& headers = {}, bool close = false);

} // namespace canawesome::app::agentnet
