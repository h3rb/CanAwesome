// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// canawesome-cli call: one JSON-RPC request to a running app's agent socket.
#include "CallCommand.hpp"

#include "canawesome/core/CommandBus.hpp"

#include "AgentConnection.hpp"

#include <iostream>
#include <string>
#include <string_view>

namespace canawesome::cli {

namespace {

using core::Json;

void usage()
{
    std::cout << "Usage: canawesome-cli call METHOD [PARAMS] [--socket NAME]\n"
                 "       canawesome-cli call --list\n"
                 "\n"
                 "Sends one JSON-RPC request to a running CanAwesome (start it with --agent, or switch\n"
                 "\"Agents\" on in the Preview toolbar) and prints the result as JSON.\n"
                 "  METHOD   a command name (clip.split, record.start, ...), undo, redo, history.list,\n"
                 "           history.jump, history.commit or commands.list\n"
                 "  PARAMS   a JSON object, e.g. '{\"clip\":\"c3\",\"at\":2.5}' (default {})\n"
                 "  --list   the commands with their parameters (same as METHOD commands.list)\n"
                 "  --socket the socket name (default canawesome-agent)\n"
                 "Exit status: 0 result, 1 the command was refused, 2 no connection or bad arguments.\n";
}

} // namespace

int runCallCommand(int argc, char** argv)
{
    std::string method;
    std::string params = "{}";
    std::string socket = "canawesome-agent";
    int positional = 0;
    const std::vector<std::string> args = utf8Args(argc, argv);
    for (int i = 2; i < argc; ++i) {
        const std::string_view a = args[static_cast<std::size_t>(i)];
        if (a == "--help" || a == "-h") {
            usage();
            return 0;
        }
        if (a == "--list") {
            method = "commands.list";
        } else if (a == "--socket" && i + 1 < argc) {
            socket = args[static_cast<std::size_t>(++i)];
        } else if (positional == 0 && method.empty()) {
            method = a;
            ++positional;
        } else if (positional <= 1) {
            params = a;
            positional = 2;
        } else {
            std::cerr << "unexpected argument: " << a << '\n';
            return 2;
        }
    }
    if (method.empty() || socket.empty()) {
        usage();
        return 2;
    }
    Json request = {{"jsonrpc", "2.0"}, {"id", 1}, {"method", method}};
    try {
        request["params"] = Json::parse(params);
    } catch (const Json::exception& e) {
        std::cerr << "PARAMS is not JSON: " << e.what() << '\n';
        return 2;
    }

    Connection c(socket);
    if (!c.ok()) {
        std::cerr << "no CanAwesome is listening on " << socket
                  << " (start it with --agent, or switch \"Agents\" on in the Preview toolbar)\n";
        return 2;
    }
    if (!c.send(request.dump() + "\n")) {
        std::cerr << "could not send the request\n";
        return 2;
    }
    const auto line = c.readLine();
    if (!line) {
        std::cerr << "the app closed the connection without answering\n";
        return 2;
    }
    Json reply;
    try {
        reply = Json::parse(*line);
    } catch (const Json::exception& e) {
        std::cerr << "the app sent something that is not JSON: " << e.what() << '\n';
        return 2;
    }
    if (reply.contains("error")) {
        const Json& e = reply["error"];
        std::cerr << e.value("message", std::string("error")) << " (" << e.value("data", Json::object()).value("code", std::string("error"))
                  << ")\n";
        return 1;
    }
    std::cout << reply.value("result", Json()).dump(2) << '\n';
    return 0;
}

} // namespace canawesome::cli
