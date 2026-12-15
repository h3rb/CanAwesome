// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// canawesome-cli call: one JSON-RPC request to a running app's agent socket.
#include "CallCommand.hpp"

#include "canawesome/core/CommandBus.hpp"

#include "AgentConnection.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>

namespace canawesome::cli {

namespace {

using core::Json;

void usage()
{
    std::cout << "Usage: canawesome-cli call METHOD [PARAMS] [--save DIR] [connection options]\n"
                 "       canawesome-cli call --list\n"
                 "\n"
                 "Sends one JSON-RPC request to a running CanAwesome (start it with --agent, or switch\n"
                 "\"Agents\" on in the Preview toolbar) and prints the result as JSON.\n"
                 "  METHOD   a command name (clip.split, record.start, look.frame, ...), undo, redo, history.list,\n"
                 "           history.jump, history.commit or commands.list\n"
                 "  PARAMS   a JSON object, e.g. '{\"clip\":\"c3\",\"at\":2.5}' (default {})\n"
                 "  --list   the commands with their parameters (same as METHOD commands.list)\n"
                 "  --save   write pictures and sound a result carries (look.frame, listen.audio) into DIR;\n"
                 "           without it they are left out of what is printed\n"
              << Endpoint::kOptionsHelp
              << "Exit status: 0 result, 1 the command was refused, 2 no connection or bad arguments.\n";
}

std::string decodeBase64(const std::string& in)
{
    static const auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::string out;
    out.reserve(in.size() * 3 / 4);
    unsigned bits = 0;
    int count = 0;
    for (const char c : in) {
        const int v = value(c);
        if (v < 0) continue; // padding, line breaks
        bits = (bits << 6) | static_cast<unsigned>(v);
        count += 6;
        if (count >= 8) {
            count -= 8;
            out.push_back(static_cast<char>((bits >> count) & 0xff));
        }
    }
    return out;
}

std::string extensionFor(const std::string& mime)
{
    if (mime == "image/png") return ".png";
    if (mime == "image/jpeg") return ".jpg";
    if (mime == "audio/wav") return ".wav";
    if (mime == "video/mp4") return ".mp4";
    return ".bin";
}

// Media in a result: written to `dir` with their path put in their place, or (no dir) left out with a note.
void handleMedia(Json& result, const std::string& method, const std::string& dir)
{
    if (!result.is_object() || !result.contains("media") || !result["media"].is_array()) return;
    int n = 0;
    for (Json& m : result["media"]) {
        if (!m.is_object() || !m.contains("data") || !m["data"].is_string()) continue;
        ++n;
        const std::string data = m["data"].get<std::string>();
        m.erase("data");
        if (dir.empty()) {
            m["data"] = "(" + std::to_string(data.size()) + " characters of base64 left out: use --save DIR)";
            continue;
        }
        const std::filesystem::path folder(std::u8string(dir.begin(), dir.end()));
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        std::string name = method + "-" + std::to_string(n);
        for (char& c : name) {
            if (c == '.') c = '-';
        }
        const std::string file = name + extensionFor(m.value("mimeType", std::string()));
        const auto path = folder / std::filesystem::path(std::u8string(file.begin(), file.end()));
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        const std::string bytes = decodeBase64(data);
        f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        const std::u8string saved = std::filesystem::absolute(path, ec).u8string();
        m["saved"] = f ? std::string(saved.begin(), saved.end()) : std::string("(could not write)");
    }
}

} // namespace

int runCallCommand(int argc, char** argv)
{
    std::string method;
    std::string params = "{}";
    std::string saveDir;
    Endpoint endpoint;
    int positional = 0;
    const std::vector<std::string> args = utf8Args(argc, argv);
    for (int i = 2; i < argc; ++i) {
        const std::string_view a = args[static_cast<std::size_t>(i)];
        if (a == "--help" || a == "-h") {
            usage();
            return 0;
        }
        if (endpoint.parse(args, i)) continue;
        if (a == "--list") {
            method = "commands.list";
        } else if (a == "--save" && i + 1 < argc) {
            saveDir = args[static_cast<std::size_t>(++i)];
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
    if (method.empty() || (endpoint.host.empty() && endpoint.socket.empty())) {
        usage();
        return 2;
    }
    Json request = {{"jsonrpc", "2.0"}, {"id", 1}, {"method", method}, {"agent", "canawesome-cli"}};
    try {
        request["params"] = Json::parse(params);
    } catch (const Json::exception& e) {
        std::cerr << "PARAMS is not JSON: " << e.what() << '\n';
        return 2;
    }

    Connection c(endpoint);
    if (!c.ok()) {
        if (!c.refused().empty()) {
            std::cerr << "CanAwesome refused the connection: " << c.refused() << '\n';
        } else if (endpoint.host.empty()) {
            std::cerr << "no CanAwesome is listening on " << endpoint.socket
                      << " (start it with --agent, or switch \"Agents\" on in the Preview toolbar)\n";
        } else {
            std::cerr << "nothing answered on " << endpoint.describe()
                      << " (switch on the network socket in Preferences > Agents > Network Security)\n";
        }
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
    Json result = reply.value("result", Json());
    handleMedia(result, method, saveDir);
    std::cout << result.dump(2, ' ', false, Json::error_handler_t::replace) << '\n';
    return 0;
}

} // namespace canawesome::cli
