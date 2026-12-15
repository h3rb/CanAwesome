// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/core/CommandBus.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>

namespace canawesome::core::mcp {

// The Model Context Protocol on top of the agent socket's JSON-RPC, shared by `canawesome-cli mcp` (stdin and
// stdout) and the app's own MCP endpoint (POST /mcp on the network socket), so both offer the same tools in
// the same way. Every command from commands.list is a tool ("clip.split" is clip_split), plus undo and redo.
// A command's result is the tool's text; a result carrying pictures or sound (look.frame, listen.audio: a
// "media" array of {kind, mimeType, data}) also comes back as MCP image and audio content.

// The newest protocol version spoken, and the ones accepted from a client.
inline constexpr const char* kLatestProtocol = "2025-06-18";
[[nodiscard]] bool knownProtocol(const std::string& version);

// "clip.split" -> "clip_split", "project.add-files" -> "project_add_files".
[[nodiscard]] std::string toolName(std::string method);

// What came back from the app for one JSON-RPC request: the response object, or why nothing answered.
struct Reply {
    std::optional<Json> response;
    std::string failure;
};
// Sends one JSON-RPC request (an object with jsonrpc, id, method, params and, from a session that knows its
// client, "agent": the client's name) and calls `done` exactly once with the reply. May call it at once.
using Call = std::function<void(const Json& request, std::function<void(Reply)> done)>;

// An MCP tool result for a command's result: its JSON as text, with any media sent as image, audio or
// resource content instead of inline in the text. `protocol` decides whether audio content exists
// (2025-03-26 and later) or goes as an embedded resource.
[[nodiscard]] Json toolResult(const Json& result, const std::string& protocol);

// One MCP client's conversation: what it asked to speak, its name, and the tool names it was given.
class Session {
public:
    explicit Session(Call call);

    // Handles one message or a batch. `done` gets the reply, or nullopt for notifications and responses;
    // it is called exactly once, perhaps before handle() returns.
    void handle(const Json& message, std::function<void(std::optional<Json>)> done);

    [[nodiscard]] const std::string& clientName() const { return client_; }
    [[nodiscard]] const std::string& protocol() const { return protocol_; }
    [[nodiscard]] bool initialized() const { return initialized_; }

    static Json error(const Json& id, int code, const std::string& message);

private:
    void handleOne(const Json& msg, std::function<void(std::optional<Json>)> done);
    Json initialize(const Json& params);
    void listTools(std::function<void(std::optional<Json> tools, std::string why)> done);
    void callTool(const Json& params, std::function<void(Json result)> done);
    void callApp(const std::string& method, const Json& params, std::function<void(Reply)> done);

    Call call_;
    std::string client_;
    std::string protocol_ = kLatestProtocol;
    bool initialized_ = false;
    std::map<std::string, std::string> names_; // tool name -> command name
    int nextId_ = 1;
};

} // namespace canawesome::core::mcp
