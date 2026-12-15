// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AgentAccess.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace canawesome::app::agentnet;

TEST_CASE("agent network: who may connect", "[app][agent]")
{
    const AllowList none = parseAllowList(QString(), true);
    CHECK(none.allows(QHostAddress(QStringLiteral("127.0.0.1"))));
    CHECK(none.allows(QHostAddress(QStringLiteral("::1"))));
    CHECK(none.allows(QHostAddress(QStringLiteral("::ffff:127.0.0.1"))));
    CHECK_FALSE(none.allows(QHostAddress(QStringLiteral("192.168.1.20"))));
    CHECK_FALSE(none.remote());

    const AllowList list = parseAllowList(QStringLiteral("192.168.1.20  # the laptop\n172.16.0.0/12\nfd00::/8\nnonsense\n\n"), false);
    CHECK(list.remote());
    CHECK_FALSE(list.allows(QHostAddress(QStringLiteral("127.0.0.1")))); // this computer was not ticked
    CHECK(list.allows(QHostAddress(QStringLiteral("192.168.1.20"))));
    CHECK(list.allows(QHostAddress(QStringLiteral("::ffff:192.168.1.20"))));
    CHECK_FALSE(list.allows(QHostAddress(QStringLiteral("192.168.1.21"))));
    CHECK(list.allows(QHostAddress(QStringLiteral("172.29.4.1")))); // WSL
    CHECK(list.allows(QHostAddress(QStringLiteral("fd12::1"))));
    REQUIRE(list.problems.size() == 1);
    CHECK(list.problems.front().startsWith(QStringLiteral("line 4")));

    // Naming this computer in the list allows it, and does not open the socket to the network.
    const AllowList local = parseAllowList(QStringLiteral("localhost\n127.0.0.1"), false);
    CHECK(local.local);
    CHECK_FALSE(local.remote());
}

TEST_CASE("agent network: Host header, tokens", "[app][agent]")
{
    CHECK(hostHeaderOk("127.0.0.1:47800"));
    CHECK(hostHeaderOk("localhost:47800"));
    CHECK(hostHeaderOk("[::1]:47800"));
    CHECK(hostHeaderOk("192.168.1.5"));
    CHECK_FALSE(hostHeaderOk("evil.example.com:47800")); // DNS rebinding
    CHECK_FALSE(hostHeaderOk(""));

    CHECK(sameToken("abc", "abc"));
    CHECK_FALSE(sameToken("abc", "abd"));
    CHECK_FALSE(sameToken("abc", "abcd"));
    CHECK_FALSE(sameToken("", ""));
    const QString t = newToken();
    CHECK(t.size() >= 40);
    CHECK(t != newToken());
}

TEST_CASE("agent network: HTTP requests", "[app][agent]")
{
    QByteArray buf = "POST /mcp?x=1 HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 4\r\nMcp-Session-Id: ab\r\n\r\n{}";
    HttpRequest r;
    QByteArray why;
    CHECK(parseHttp(buf, r, &why, 1024) == HttpParse::Incomplete);
    buf += "\n\nGET / HTTP/1.1\r\n";
    REQUIRE(parseHttp(buf, r, &why, 1024) == HttpParse::Done);
    CHECK(r.method == "POST");
    CHECK(r.path == "/mcp");
    CHECK(r.header("mcp-session-id") == "ab");
    CHECK(r.body == "{}\n\n");
    CHECK(r.keepAlive);
    CHECK(buf == "GET / HTTP/1.1\r\n"); // the next request stays

    QByteArray big = "POST /rpc HTTP/1.1\r\nContent-Length: 99999\r\n\r\n";
    CHECK(parseHttp(big, r, &why, 1024) == HttpParse::Bad);
    QByteArray chunked = "POST /rpc HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n";
    CHECK(parseHttp(chunked, r, &why, 1024) == HttpParse::Bad);

    const QByteArray out = httpResponse(401, "text/plain", "no\n", {{"WWW-Authenticate", "Bearer"}}, true);
    CHECK(out.startsWith("HTTP/1.1 401 Unauthorized\r\n"));
    CHECK(out.contains("Content-Length: 3\r\n"));
    CHECK(out.contains("Connection: close\r\n"));
    CHECK(out.endsWith("\r\n\r\nno\n"));
}
