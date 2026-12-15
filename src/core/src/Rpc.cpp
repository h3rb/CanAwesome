// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/Rpc.hpp"

#include <cstdint>
#include <exception>

namespace canawesome::core::rpc {

namespace {

Json error(const Json& id, int code, const std::string& message, const char* name = nullptr)
{
    Json e = {{"code", code}, {"message", message}};
    if (name != nullptr) e["data"] = {{"code", name}};
    return {{"jsonrpc", "2.0"}, {"id", id}, {"error", std::move(e)}};
}

int codeFor(CommandError::Code c)
{
    switch (c) {
    case CommandError::Code::UnknownCommand: return kMethodNotFound;
    case CommandError::Code::InvalidParams: return kInvalidParams;
    case CommandError::Code::Failed: return kFailed;
    case CommandError::Code::NothingToUndo: return kNothingToUndo;
    case CommandError::Code::NothingToRedo: return kNothingToRedo;
    }
    return kFailed;
}

std::optional<Json> handleOne(CommandBus& bus, const Json& req)
{
    if (!req.is_object() || req.value("jsonrpc", "") != "2.0" || !req.contains("method") || !req["method"].is_string()) {
        return error(req.is_object() && req.contains("id") ? req["id"] : Json(), kInvalidRequest, "not a JSON-RPC 2.0 request");
    }
    const bool notification = !req.contains("id");
    const Json id = notification ? Json() : req["id"];
    if (!id.is_null() && !id.is_string() && !id.is_number_integer()) return error(Json(), kInvalidRequest, "id must be a string or an integer");
    const std::string method = req["method"].get<std::string>();
    const Json params = req.value("params", Json::object());
    if (!params.is_object()) return notification ? std::nullopt : std::optional<Json>(error(id, kInvalidParams, "params must be an object", "invalid_params"));

    Json result;
    try {
        if (method == "commands.list") {
            result = bus.describe();
        } else if (method == "undo") {
            const std::string label = bus.undoLabel();
            bus.undo();
            result = {{"undone", label}};
        } else if (method == "redo") {
            const std::string label = bus.redoLabel();
            bus.redo();
            result = {{"redone", label}};
        } else if (method == "history.list") {
            const Json steps = bus.steps();
            std::size_t kept = 0;
            for (const Json& st : steps) kept += st.value("done", false) ? 1 : 0;
            result = {{"kept", kept}, {"steps", steps}};
        } else if (method == "history.jump") {
            const auto k = params.find("kept");
            if (k == params.end() || !k->is_number_integer() || k->get<std::int64_t>() < 0)
                throw CommandError(CommandError::Code::InvalidParams, "params.kept: a whole number of steps to keep, 0 or more");
            bus.jumpTo(k->get<std::size_t>());
            result = {{"kept", bus.undoCount()}};
        } else if (method == "history.commit") {
            result = {{"committed", bus.commitUndos()}};
        } else {
            result = bus.execute(method, params);
        }
    } catch (const CommandError& e) {
        if (notification) return std::nullopt;
        return error(id, codeFor(e.code()), e.what(), e.codeName());
    } catch (const std::exception& e) {
        if (notification) return std::nullopt;
        return error(id, kFailed, e.what(), "failed");
    }
    if (notification) return std::nullopt;
    return Json{{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
}

} // namespace

std::optional<Json> handle(CommandBus& bus, const Json& request)
{
    if (!request.is_array()) return handleOne(bus, request);
    if (request.empty()) return error(Json(), kInvalidRequest, "empty batch");
    Json out = Json::array();
    for (const Json& r : request) {
        if (auto response = handleOne(bus, r)) out.push_back(std::move(*response));
    }
    if (out.empty()) return std::nullopt;
    return out;
}

std::optional<std::string> handleLine(CommandBus& bus, const std::string& line)
{
    Json request;
    try {
        request = Json::parse(line);
    } catch (const Json::exception& e) {
        return error(Json(), kParseError, std::string("parse error: ") + e.what()).dump();
    }
    auto response = handle(bus, request);
    if (!response) return std::nullopt;
    // Replace invalid UTF-8 rather than throw: a path from the file system may not be valid UTF-8.
    return response->dump(-1, ' ', false, Json::error_handler_t::replace);
}

} // namespace canawesome::core::rpc
