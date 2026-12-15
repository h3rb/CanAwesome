// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// canawesome-cli mcp: a Model Context Protocol server on stdin/stdout that turns every command of a
// running app (through its agent socket) into an MCP tool.
#include "McpCommand.hpp"

#include "canawesome/core/BuildInfo.hpp"
#include "canawesome/core/CommandBus.hpp"

#include "AgentConnection.hpp"

#include <algorithm>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace canawesome::cli {

namespace {

using core::Json;

constexpr const char* kLatestProtocol = "2025-06-18";

// One request to the app; a fresh connection each time, so the app can be started or restarted while the
// MCP client stays connected. Returns the JSON-RPC reply, or nullopt (with `why`) when nothing answered.
std::optional<Json> callApp(const std::string& socket, const std::string& method, const Json& params, std::string& why)
{
    Connection c(socket);
    if (!c.ok()) {
        why = "CanAwesome is not running with agents allowed. Start it with --agent, or switch \"Agents\" on in "
              "the Preview toolbar, then try again.";
        return std::nullopt;
    }
    const Json request = {{"jsonrpc", "2.0"}, {"id", 1}, {"method", method}, {"params", params}};
    if (!c.send(request.dump() + "\n")) {
        why = "could not send the request to CanAwesome";
        return std::nullopt;
    }
    const auto line = c.readLine();
    if (!line) {
        why = "CanAwesome closed the connection without answering";
        return std::nullopt;
    }
    try {
        return Json::parse(*line);
    } catch (const Json::exception&) {
        why = "CanAwesome sent something that is not JSON";
        return std::nullopt;
    }
}

// Tool names in snake case: "clip.split" becomes "clip_split", "project.add-files" "project_add_files".
std::string toolName(std::string method)
{
    std::replace(method.begin(), method.end(), '.', '_');
    std::replace(method.begin(), method.end(), '-', '_');
    return method;
}

class Server {
public:
    explicit Server(std::string socket) : socket_(std::move(socket)) {}

    // The reply to one message, or nothing for a notification.
    std::optional<Json> handle(const Json& msg)
    {
        if (!msg.is_object() || !msg.contains("method")) return std::nullopt; // a response to us: we send no requests
        const std::string method = msg.value("method", std::string());
        const bool notification = !msg.contains("id");
        const Json params = msg.value("params", Json::object());
        Json result;
        try {
            if (method == "initialize") {
                result = initialize(params);
            } else if (method == "ping") {
                result = Json::object();
            } else if (method == "tools/list") {
                result = listTools();
            } else if (method == "tools/call") {
                result = callTool(params);
            } else {
                if (notification) return std::nullopt; // notifications/initialized and friends
                return error(msg["id"], -32601, "method not found: " + method);
            }
        } catch (const ProtocolError& e) {
            if (notification) return std::nullopt;
            return error(msg["id"], e.code, e.what());
        }
        if (notification) return std::nullopt;
        return Json{{"jsonrpc", "2.0"}, {"id", msg["id"]}, {"result", result}};
    }

    static Json error(const Json& id, int code, const std::string& message)
    {
        return Json{{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", message}}}};
    }

private:
    struct ProtocolError : std::runtime_error {
        ProtocolError(int c, const std::string& m) : std::runtime_error(m), code(c) {}
        int code;
    };

    Json initialize(const Json& params) const
    {
        // Answer in the client's version when it is one we know; the tools part has not changed between them.
        std::string version = params.value("protocolVersion", std::string(kLatestProtocol));
        if (version != "2024-11-05" && version != "2025-03-26" && version != "2025-06-18") version = kLatestProtocol;
        return {{"protocolVersion", version},
                {"capabilities", {{"tools", {{"listChanged", false}}}}},
                {"serverInfo", {{"name", "canawesome"}, {"title", "CanAwesome"}, {"version", std::string(core::buildInfo().version)}}},
                {"instructions",
                 "Tools that edit and record in the CanAwesome project open on this computer. Times are in seconds. "
                 "Call project_get first to see the tracks and clip ids. Every edit is one undo step: call undo to "
                 "take back a mistake. The person sees every change live."}};
    }

    Json listTools()
    {
        std::string why;
        const auto reply = callApp(socket_, "commands.list", Json::object(), why);
        if (!reply) throw ProtocolError(-32000, why);
        if (reply->contains("error")) throw ProtocolError(-32000, (*reply)["error"].value("message", std::string("error")));
        Json tools = Json::array();
        names_.clear();
        for (const Json& c : (*reply)["result"]) {
            const std::string method = c.value("name", std::string());
            if (method.empty()) continue;
            const std::string name = toolName(method);
            names_[name] = method;
            Json schema = c.value("params", Json::object());
            if (!schema.is_object() || schema.value("type", std::string()) != "object") schema = {{"type", "object"}};
            std::string description = c.value("summary", std::string());
            if (!c.value("undoable", false)) description += " (not undoable)";
            tools.push_back({{"name", name}, {"title", method}, {"description", description}, {"inputSchema", schema},
                             {"annotations", {{"destructiveHint", method == "project.new" || method == "project.open" ||
                                                                      method == "clip.delete"},
                                              {"readOnlyHint", method == "project.get" || method == "record.status" ||
                                                                   method == "export.status" || method == "media.probe"}}}});
        }
        for (const char* extra : {"undo", "redo"}) {
            names_[extra] = extra;
            tools.push_back({{"name", extra},
                             {"description", std::string(extra[0] == 'u' ? "Take back the last edit" : "Make the last undone edit again")},
                             {"inputSchema", {{"type", "object"}, {"properties", Json::object()}}}});
        }
        // The history sidebar's own actions, so an agent can do what the person can there.
        names_["history_list"] = "history.list";
        tools.push_back({{"name", "history_list"},
                         {"title", "history.list"},
                         {"description", "This session's edits, oldest first: {kept, steps: [{label, at (ms since 1970), agent, done}]}. "
                                         "Steps with done false are undone and can come back with history_jump until history_commit"},
                         {"inputSchema", {{"type", "object"}, {"properties", Json::object()}}},
                         {"annotations", {{"readOnlyHint", true}}}});
        names_["history_jump"] = "history.jump";
        tools.push_back({{"name", "history_jump"},
                         {"title", "history.jump"},
                         {"description", "Undo or redo until exactly `kept` steps of history_list are done"},
                         {"inputSchema", {{"type", "object"},
                                          {"properties", {{"kept", {{"type", "integer"}, {"minimum", 0}}}}},
                                          {"required", Json::array({"kept"})}}}});
        names_["history_commit"] = "history.commit";
        tools.push_back({{"name", "history_commit"},
                         {"title", "history.commit"},
                         {"description", "Forget the undone steps, so they can no longer be redone"},
                         {"inputSchema", {{"type", "object"}, {"properties", Json::object()}}},
                         {"annotations", {{"destructiveHint", true}}}});
        return {{"tools", tools}};
    }

    Json callTool(const Json& params)
    {
        const std::string name = params.value("name", std::string());
        if (names_.empty()) {
            try {
                listTools(); // a client that calls before listing
            } catch (const ProtocolError&) {
            }
        }
        const auto it = names_.find(name);
        const std::string method = it != names_.end() ? it->second : name;
        std::string why;
        const auto reply = callApp(socket_, method, params.value("arguments", Json::object()), why);
        if (!reply) return toolError(why);
        if (reply->contains("error")) {
            const Json& e = (*reply)["error"];
            // A refused or unknown command is a tool error the model can read and correct, not a protocol error.
            return toolError(e.value("message", std::string("error")));
        }
        const Json result = reply->value("result", Json());
        return {{"content", Json::array({{{"type", "text"}, {"text", result.is_null() ? std::string("done") : result.dump()}}})},
                {"isError", false}};
    }

    static Json toolError(const std::string& message)
    {
        return {{"content", Json::array({{{"type", "text"}, {"text", message}}})}, {"isError", true}};
    }

    std::string socket_;
    std::map<std::string, std::string> names_; // tool name -> command name
};

} // namespace

int runMcpCommand(int argc, char** argv)
{
    std::string socket = "canawesome-agent";
    for (int i = 2; i < argc; ++i) {
        const std::string_view a = argv[i];
        if (a == "--socket" && i + 1 < argc) {
            socket = argv[++i];
        } else if (a == "--help" || a == "-h") {
            std::cout << "Usage: canawesome-cli mcp [--socket NAME]\n"
                         "\n"
                         "A Model Context Protocol server on stdin/stdout. Each command of a running CanAwesome\n"
                         "(started with --agent, or with \"Agents\" on) becomes a tool: clip_split, record_start,\n"
                         "export_start, ... Add it to an MCP client, e.g. for Claude Code:\n"
                         "  claude mcp add canawesome -- canawesome-cli mcp\n";
            return 0;
        } else {
            std::cerr << "unexpected argument: " << a << '\n';
            return 2;
        }
    }
    std::ios::sync_with_stdio(false);
    Server server(socket);
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        Json reply;
        try {
            const Json msg = Json::parse(line);
            if (msg.is_array()) {
                reply = Json::array();
                for (const Json& m : msg) {
                    if (auto r = server.handle(m)) reply.push_back(*r);
                }
                if (reply.empty()) continue;
            } else {
                auto r = server.handle(msg);
                if (!r) continue;
                reply = *r;
            }
        } catch (const Json::exception& e) {
            reply = Server::error(nullptr, -32700, std::string("parse error: ") + e.what());
        }
        std::cout << reply.dump() << '\n' << std::flush; // one message per line, nothing else on stdout
    }
    return 0;
}

} // namespace canawesome::cli
