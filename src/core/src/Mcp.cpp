// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/Mcp.hpp"

#include "canawesome/core/BuildInfo.hpp"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace canawesome::core::mcp {

namespace {

bool endsWith(const std::string& s, const char* tail)
{
    const std::string t(tail);
    return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0;
}

bool startsWith(const std::string& s, const char* head)
{
    return s.rfind(head, 0) == 0;
}

// Commands that only look: the client may run them without asking.
bool readOnly(const std::string& method)
{
    return startsWith(method, "look.") || startsWith(method, "listen.") || endsWith(method, ".get") ||
           endsWith(method, ".status") || endsWith(method, ".list") || endsWith(method, ".types") ||
           endsWith(method, ".models") || method == "media.probe" || method == "project.missing-media";
}

bool destructive(const std::string& method)
{
    return method == "project.new" || method == "project.open" || method == "clip.delete" || method == "track.delete" ||
           method == "media.remove";
}

Json textBlock(const std::string& text)
{
    return {{"type", "text"}, {"text", text}};
}

} // namespace

bool knownProtocol(const std::string& version)
{
    return version == "2024-11-05" || version == "2025-03-26" || version == "2025-06-18";
}

std::string toolName(std::string method)
{
    std::replace(method.begin(), method.end(), '.', '_');
    std::replace(method.begin(), method.end(), '-', '_');
    return method;
}

Json toolResult(const Json& result, const std::string& protocol)
{
    Json content = Json::array();
    if (result.is_null()) {
        content.push_back(textBlock("done"));
        return {{"content", content}, {"isError", false}};
    }
    Json text = result;
    Json extra = Json::array();
    const bool audioContent = protocol >= std::string("2025-03-26"); // ISO dates compare as text
    if (text.is_object() && text.contains("media") && text["media"].is_array()) {
        int n = 0;
        for (Json& m : text["media"]) {
            if (!m.is_object() || !m.contains("data") || !m["data"].is_string()) continue;
            const std::string kind = m.value("kind", std::string());
            const std::string mime = m.value("mimeType", std::string("application/octet-stream"));
            ++n;
            if (kind == "image") {
                extra.push_back({{"type", "image"}, {"data", m["data"]}, {"mimeType", mime}});
            } else if (kind == "audio" && audioContent) {
                extra.push_back({{"type", "audio"}, {"data", m["data"]}, {"mimeType", mime}});
            } else {
                extra.push_back({{"type", "resource"},
                                 {"resource", {{"uri", "canawesome://agent/" + kind + "/" + std::to_string(n)}, {"mimeType", mime}, {"blob", m["data"]}}}});
            }
            m.erase("data");
            m["sent"] = "content " + std::to_string(n); // the content item holding it (the text is 0)
        }
    }
    content.push_back(textBlock(text.dump(-1, ' ', false, Json::error_handler_t::replace)));
    for (Json& e : extra) content.push_back(std::move(e));
    return {{"content", content}, {"isError", false}};
}

Session::Session(Call call) : call_(std::move(call)) {}

Json Session::error(const Json& id, int code, const std::string& message)
{
    return Json{{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", message}}}};
}

void Session::handle(const Json& message, std::function<void(std::optional<Json>)> done)
{
    if (!message.is_array()) {
        handleOne(message, std::move(done));
        return;
    }
    // A batch, one after another (the app runs commands one at a time anyway).
    struct Batch {
        std::vector<Json> messages;
        std::size_t next = 0;
        Json replies = Json::array();
        std::function<void(std::optional<Json>)> done;
    };
    auto batch = std::make_shared<Batch>();
    batch->messages.assign(message.begin(), message.end());
    batch->done = std::move(done);
    auto step = std::make_shared<std::function<void()>>();
    *step = [this, batch, step] {
        if (batch->next >= batch->messages.size()) {
            auto finish = std::move(batch->done);
            auto replies = std::move(batch->replies);
            *step = nullptr; // break the cycle
            if (replies.empty()) {
                finish(std::nullopt);
            } else {
                finish(std::move(replies));
            }
            return;
        }
        const Json m = batch->messages[batch->next++];
        handleOne(m, [batch, step](std::optional<Json> r) {
            if (r) batch->replies.push_back(std::move(*r));
            (*step)();
        });
    };
    (*step)();
}

void Session::handleOne(const Json& msg, std::function<void(std::optional<Json>)> done)
{
    if (!msg.is_object() || !msg.contains("method") || !msg["method"].is_string()) {
        done(std::nullopt); // a response to us: we send no requests
        return;
    }
    const std::string method = msg["method"].get<std::string>();
    const bool notification = !msg.contains("id");
    const Json id = notification ? Json() : msg["id"];
    const Json params = msg.contains("params") && msg["params"].is_object() ? msg["params"] : Json::object();
    const auto answer = [done, id, notification](Json result) {
        if (notification) {
            done(std::nullopt);
        } else {
            done(Json{{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}});
        }
    };
    const auto fail = [done, id, notification](int code, const std::string& why) {
        if (notification) {
            done(std::nullopt);
        } else {
            done(error(id, code, why));
        }
    };
    if (method == "initialize") {
        answer(initialize(params));
    } else if (method == "ping") {
        answer(Json::object());
    } else if (method == "tools/list") {
        listTools([answer, fail](std::optional<Json> tools, std::string why) {
            if (tools) {
                answer({{"tools", std::move(*tools)}});
            } else {
                fail(-32000, why);
            }
        });
    } else if (method == "tools/call") {
        callTool(params, [answer](Json result) { answer(std::move(result)); });
    } else if (notification) {
        done(std::nullopt); // notifications/initialized and friends
    } else {
        fail(-32601, "method not found: " + method);
    }
}

Json Session::initialize(const Json& params)
{
    // Answer in the client's version when it is one we know; the tools part has not changed between them.
    const std::string asked = params.value("protocolVersion", std::string(kLatestProtocol));
    protocol_ = knownProtocol(asked) ? asked : kLatestProtocol;
    if (params.contains("clientInfo") && params["clientInfo"].is_object()) {
        client_ = params["clientInfo"].value("name", std::string());
        if (client_.size() > 40) client_.resize(40);
    }
    initialized_ = true;
    return {{"protocolVersion", protocol_},
            {"capabilities", {{"tools", {{"listChanged", false}}}}},
            {"serverInfo", {{"name", "canawesome"}, {"title", "CanAwesome"}, {"version", std::string(buildInfo().version)}}},
            {"instructions",
             "Tools that edit, record, look at and listen to the CanAwesome project open on this computer. Times are in "
             "seconds. Call project_get first to see the tracks and clip ids. Every edit is one undo step and shows in "
             "the person's undo history marked as an agent's: call undo to take back a mistake. The person sees every "
             "change live. look_frame and look_frames return pictures of the timeline as it would export (or of some "
             "tracks or one clip), listen_audio returns its sound, and look_video saves a short video file."}};
}

void Session::callApp(const std::string& method, const Json& params, std::function<void(Reply)> done)
{
    Json request = {{"jsonrpc", "2.0"}, {"id", nextId_++}, {"method", method}, {"params", params}};
    if (!client_.empty()) request["agent"] = client_;
    call_(request, std::move(done));
}

void Session::listTools(std::function<void(std::optional<Json>, std::string)> done)
{
    callApp("commands.list", Json::object(), [this, done](Reply reply) {
        if (!reply.response) {
            done(std::nullopt, reply.failure);
            return;
        }
        const Json& r = *reply.response;
        if (r.contains("error")) {
            done(std::nullopt, r["error"].value("message", std::string("error")));
            return;
        }
        Json tools = Json::array();
        names_.clear();
        for (const Json& c : r.value("result", Json::array())) {
            const std::string method = c.value("name", std::string());
            if (method.empty()) continue;
            const std::string name = toolName(method);
            names_[name] = method;
            Json schema = c.value("params", Json::object());
            if (!schema.is_object() || schema.value("type", std::string()) != "object") schema = {{"type", "object"}};
            std::string description = c.value("summary", std::string());
            if (!c.value("undoable", false) && !readOnly(method)) description += " (not undoable)";
            tools.push_back({{"name", name},
                             {"title", method},
                             {"description", description},
                             {"inputSchema", schema},
                             {"annotations", {{"destructiveHint", destructive(method)}, {"readOnlyHint", readOnly(method)}}}});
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
        done(std::move(tools), std::string());
    });
}

void Session::callTool(const Json& params, std::function<void(Json)> done)
{
    const std::string name = params.value("name", std::string());
    const Json arguments = params.contains("arguments") && params["arguments"].is_object() ? params["arguments"] : Json::object();
    const auto run = [this, name, arguments, done] {
        const auto it = names_.find(name);
        const std::string method = it != names_.end() ? it->second : name;
        callApp(method, arguments, [this, done](Reply reply) {
            const auto toolError = [](const std::string& message) {
                return Json{{"content", Json::array({textBlock(message)})}, {"isError", true}};
            };
            if (!reply.response) {
                done(toolError(reply.failure));
                return;
            }
            const Json& r = *reply.response;
            // A refused or unknown command is a tool error the model can read and correct, not a protocol error.
            if (r.contains("error")) {
                done(toolError(r["error"].value("message", std::string("error"))));
                return;
            }
            done(toolResult(r.value("result", Json()), protocol_));
        });
    };
    if (!names_.empty()) {
        run();
        return;
    }
    listTools([run](std::optional<Json>, std::string) { run(); }); // a client that calls before listing
}

} // namespace canawesome::core::mcp
