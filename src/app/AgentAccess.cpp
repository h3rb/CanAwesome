// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AgentAccess.hpp"

#include <QRandomGenerator>

#include <algorithm>

namespace canawesome::app::agentnet {

QHostAddress plain(const QHostAddress& address)
{
    bool v4 = false;
    const quint32 ip = address.toIPv4Address(&v4);
    return v4 ? QHostAddress(ip) : address;
}

AllowList parseAllowList(const QString& text, bool allowLocal)
{
    AllowList out;
    out.local = allowLocal;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i) {
        QString line = lines[i];
        if (const qsizetype hash = line.indexOf(QLatin1Char('#')); hash >= 0) line.truncate(hash);
        line = line.trimmed();
        if (line.isEmpty()) continue;
        if (line.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0) {
            out.local = true;
            continue;
        }
        QPair<QHostAddress, int> subnet;
        if (line.contains(QLatin1Char('/'))) {
            subnet = QHostAddress::parseSubnet(line);
        } else if (QHostAddress a(line); !a.isNull()) {
            a = plain(a);
            subnet = {a, a.protocol() == QAbstractSocket::IPv4Protocol ? 32 : 128};
        } else {
            subnet = {QHostAddress(), -1};
        }
        if (subnet.first.isNull() || subnet.second < 0) {
            out.problems.append(QStringLiteral("line %1: %2").arg(i + 1).arg(lines[i].trimmed()));
            continue;
        }
        if (subnet.first.isLoopback()) {
            out.local = true; // 127.0.0.1 or ::1: this computer
            continue;
        }
        out.subnets.append(subnet);
    }
    return out;
}

bool AllowList::allows(const QHostAddress& peer) const
{
    const QHostAddress p = plain(peer);
    if (p.isNull()) return false;
    if (p.isLoopback()) return local;
    for (const auto& s : subnets) {
        if (p.isInSubnet(s)) return true;
    }
    return false;
}

bool hostHeaderOk(const QByteArray& value)
{
    QByteArray host = value.trimmed().toLower();
    if (host.isEmpty()) return false;
    if (host.startsWith('[')) {
        const qsizetype end = host.indexOf(']');
        if (end < 0) return false;
        host = host.mid(1, end - 1);
    } else if (host.count(':') == 1) {
        host.truncate(host.indexOf(':'));
    }
    if (host == "localhost") return true;
    return !QHostAddress(QString::fromLatin1(host)).isNull();
}

bool sameToken(const QByteArray& a, const QByteArray& b)
{
    if (a.isEmpty() || b.isEmpty()) return false;
    unsigned char diff = a.size() == b.size() ? 0 : 1;
    const qsizetype n = std::min(a.size(), b.size());
    for (qsizetype i = 0; i < n; ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

QString newToken()
{
    QByteArray bytes(32, Qt::Uninitialized);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32*>(bytes.data()), bytes.size() / 4);
    return QString::fromLatin1(bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

HttpParse parseHttp(QByteArray& buffer, HttpRequest& out, QByteArray* why, qsizetype maxBody)
{
    constexpr qsizetype kMaxHead = 64 * 1024;
    const qsizetype end = buffer.indexOf("\r\n\r\n");
    if (end < 0) {
        if (buffer.size() > kMaxHead) {
            *why = "headers too long";
            return HttpParse::Bad;
        }
        return HttpParse::Incomplete;
    }
    const QList<QByteArray> lines = buffer.left(end).split('\n');
    const QList<QByteArray> start = lines.value(0).trimmed().split(' ');
    if (start.size() != 3 || !start[2].startsWith("HTTP/1.")) {
        *why = "not an HTTP/1 request";
        return HttpParse::Bad;
    }
    HttpRequest r;
    r.method = start[0];
    r.path = start[1];
    if (const qsizetype q = r.path.indexOf('?'); q >= 0) r.path.truncate(q);
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines[i].trimmed();
        const qsizetype colon = line.indexOf(':');
        if (colon <= 0) continue;
        r.headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
    }
    if (!r.header("transfer-encoding").isEmpty()) {
        *why = "chunked requests are not supported: send Content-Length";
        return HttpParse::Bad;
    }
    bool ok = true;
    const QByteArray lengthText = r.header("content-length");
    const qsizetype length = lengthText.isEmpty() ? 0 : lengthText.toLongLong(&ok);
    if (!ok || length < 0 || length > maxBody) {
        *why = "bad or too large Content-Length";
        return HttpParse::Bad;
    }
    if (buffer.size() < end + 4 + length) return HttpParse::Incomplete;
    r.body = buffer.mid(end + 4, length);
    buffer.remove(0, end + 4 + length);
    const QByteArray connection = r.header("connection").toLower();
    r.keepAlive = start[2] == "HTTP/1.1" ? !connection.contains("close") : connection.contains("keep-alive");
    out = std::move(r);
    return HttpParse::Done;
}

QByteArray httpResponse(int status, const QByteArray& contentType, const QByteArray& body,
                        const QList<QPair<QByteArray, QByteArray>>& headers, bool close)
{
    const char* reason = "OK";
    switch (status) {
    case 200: reason = "OK"; break;
    case 202: reason = "Accepted"; break;
    case 204: reason = "No Content"; break;
    case 400: reason = "Bad Request"; break;
    case 401: reason = "Unauthorized"; break;
    case 403: reason = "Forbidden"; break;
    case 404: reason = "Not Found"; break;
    case 405: reason = "Method Not Allowed"; break;
    case 413: reason = "Content Too Large"; break;
    default: reason = "Error"; break;
    }
    QByteArray out = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason + "\r\n";
    if (!contentType.isEmpty()) out += "Content-Type: " + contentType + "\r\n";
    out += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    out += "Cache-Control: no-store\r\n";
    for (const auto& h : headers) out += h.first + ": " + h.second + "\r\n";
    out += close ? "Connection: close\r\n" : "Connection: keep-alive\r\n";
    out += "\r\n";
    out += body;
    return out;
}

} // namespace canawesome::app::agentnet
