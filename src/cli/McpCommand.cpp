// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// canawesome-cli mcp: a Model Context Protocol server on stdin/stdout that turns every command of a
// running app (through its agent socket) into an MCP tool. The protocol itself is core::mcp, which the
// app's own MCP endpoint (POST /mcp on its network socket) shares, so both offer the same tools.
#include "McpCommand.hpp"

#include "canawesome/core/Mcp.hpp"

#include "AgentConnection.hpp"

#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace canawesome::cli {

namespace {

using core::Json;

// One request to the app; a fresh connection each time, so the app can be started or restarted while the
// MCP client stays connected.
core::mcp::Reply callApp(const Endpoint& endpoint, const Json& request)
{
    Connection c(endpoint);
    if (!c.ok()) {
        if (!c.refused().empty()) return {std::nullopt, "CanAwesome refused the connection: " + c.refused()};
        return {std::nullopt, endpoint.host.empty()
                                  ? "CanAwesome is not running with agents allowed. Start it with --agent, or switch \"Agents\" on "
                                    "in the Preview toolbar, then try again."
                                  : "Nothing answered on " + endpoint.describe() +
                                        ". Switch on the network socket in CanAwesome's Preferences > Agents > Network Security."};
    }
    if (!c.send(request.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n")) return {std::nullopt, "could not send the request to CanAwesome"};
    const auto line = c.readLine();
    if (!line) return {std::nullopt, "CanAwesome closed the connection without answering"};
    try {
        return {Json::parse(*line), {}};
    } catch (const Json::exception&) {
        return {std::nullopt, "CanAwesome sent something that is not JSON"};
    }
}

} // namespace

int runMcpCommand(int argc, char** argv)
{
    Endpoint endpoint;
    const std::vector<std::string> args = utf8Args(argc, argv);
    for (int i = 2; i < argc; ++i) {
        const std::string_view a = args[static_cast<std::size_t>(i)];
        if (endpoint.parse(args, i)) continue;
        if (a == "--help" || a == "-h") {
            std::cout << "Usage: canawesome-cli mcp [--socket NAME | --host HOST[:PORT] --token TOKEN]\n"
                         "\n"
                         "A Model Context Protocol server on stdin/stdout. Each command of a running CanAwesome\n"
                         "(started with --agent, or with \"Agents\" on) becomes a tool: clip_split, record_start,\n"
                         "look_frame, listen_audio, ... Add it to an MCP client, e.g. for Claude Code:\n"
                         "  claude mcp add canawesome -- canawesome-cli mcp\n"
                         "Or skip this program: with the network socket on, the app is an MCP server itself at\n"
                         "  http://127.0.0.1:47800/mcp   (claude mcp add --transport http canawesome <that URL>)\n"
                         "\n"
                      << Endpoint::kOptionsHelp;
            return 0;
        }
        std::cerr << "unexpected argument: " << a << '\n';
        return 2;
    }
    std::ios::sync_with_stdio(false);
    core::mcp::Session session([&endpoint](const Json& request, std::function<void(core::mcp::Reply)> done) {
        done(callApp(endpoint, request));
    });
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::optional<Json> reply;
        try {
            session.handle(Json::parse(line), [&reply](std::optional<Json> r) { reply = std::move(r); });
        } catch (const Json::exception& e) {
            reply = core::mcp::Session::error(nullptr, -32700, std::string("parse error: ") + e.what());
        }
        if (!reply) continue;
        // One message per line, nothing else on stdout.
        std::cout << reply->dump(-1, ' ', false, Json::error_handler_t::replace) << '\n' << std::flush;
    }
    return 0;
}

} // namespace canawesome::cli
