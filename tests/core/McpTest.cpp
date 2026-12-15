// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/Mcp.hpp"
#include "canawesome/core/Rpc.hpp"
#include "canawesome/core/Timeline.hpp"

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <string>
#include <vector>

using namespace canawesome::core;

namespace {

// A session talking straight to a bus, the way the app's /mcp does, remembering the agent names it was sent.
struct Rig {
    Project project;
    CommandBus bus;
    std::vector<std::string> agents;
    mcp::Session session{[this](const Json& request, std::function<void(mcp::Reply)> done) {
        agents.push_back(request.value("agent", std::string()));
        done({rpc::handle(bus, request), {}});
    }};
    Rig() { addTimelineCommands(bus, project); }

    Json send(const Json& message)
    {
        std::optional<Json> reply;
        bool called = false;
        session.handle(message, [&](std::optional<Json> r) {
            called = true;
            reply = std::move(r);
        });
        REQUIRE(called);
        return reply ? *reply : Json();
    }
};

} // namespace

TEST_CASE("MCP: initialize, list tools, call one, as the CLI and the app share it", "[core][mcp]")
{
    Rig rig;
    const Json init = rig.send({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"},
                                {"params", {{"protocolVersion", "2025-03-26"}, {"clientInfo", {{"name", "claude-code"}}}}}});
    CHECK(init["result"]["protocolVersion"] == "2025-03-26");
    CHECK(rig.session.clientName() == "claude-code");
    CHECK(rig.send({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}).is_null());

    const Json tools = rig.send({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/list"}})["result"]["tools"];
    bool split = false;
    bool undo = false;
    for (const Json& t : tools) {
        if (t["name"] == "clip_split") split = t["title"] == "clip.split";
        if (t["name"] == "undo") undo = true;
        if (t["name"] == "project_get") CHECK(t["annotations"]["readOnlyHint"] == true);
    }
    CHECK(split);
    CHECK(undo);

    const Json added = rig.send({{"jsonrpc", "2.0"}, {"id", 3}, {"method", "tools/call"},
                                 {"params", {{"name", "media_add"}, {"arguments", {{"path", "a.mkv"}, {"duration", 5}}}}}});
    CHECK(added["result"]["isError"] == false);
    CHECK(Json::parse(added["result"]["content"][0]["text"].get<std::string>()) == Json{{"id", "m1"}});
    // Every request names the client, so its edits are marked as that agent's.
    CHECK(rig.agents.back() == "claude-code");

    const Json refused = rig.send({{"jsonrpc", "2.0"}, {"id", 4}, {"method", "tools/call"},
                                   {"params", {{"name", "clip_split"}, {"arguments", {{"clip", "c99"}, {"at", 1}}}}}});
    CHECK(refused["result"]["isError"] == true);

    CHECK(rig.send({{"jsonrpc", "2.0"}, {"id", 5}, {"method", "nope"}})["error"]["code"] == -32601);
}

TEST_CASE("MCP: batches answer every request in order", "[core][mcp]")
{
    Rig rig;
    const Json replies = rig.send(Json::array({{{"jsonrpc", "2.0"}, {"id", 1}, {"method", "ping"}},
                                               {{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}},
                                               {{"jsonrpc", "2.0"}, {"id", 2}, {"method", "ping"}}}));
    REQUIRE(replies.is_array());
    REQUIRE(replies.size() == 2);
    CHECK(replies[0]["id"] == 1);
    CHECK(replies[1]["id"] == 2);
}

TEST_CASE("MCP: pictures and sound in a result become image and audio content", "[core][mcp]")
{
    const Json result = {{"at", 1.5},
                         {"media", Json::array({{{"kind", "image"}, {"mimeType", "image/png"}, {"data", "iVBORw0K"}},
                                                {{"kind", "audio"}, {"mimeType", "audio/wav"}, {"data", "UklGRg=="}},
                                                {{"kind", "video"}, {"mimeType", "video/mp4"}, {"path", "C:/x.mp4"}}})}};
    const Json now = mcp::toolResult(result, "2025-06-18");
    REQUIRE(now["content"].size() == 3);
    const Json text = Json::parse(now["content"][0]["text"].get<std::string>());
    CHECK_FALSE(text["media"][0].contains("data")); // not twice
    CHECK(text["media"][0]["sent"] == "content 1");
    CHECK(text["media"][2]["path"] == "C:/x.mp4");
    CHECK(now["content"][1] == Json{{"type", "image"}, {"data", "iVBORw0K"}, {"mimeType", "image/png"}});
    CHECK(now["content"][2]["type"] == "audio");

    // Before 2025-03-26 there was no audio content: the sound goes as a resource.
    const Json old = mcp::toolResult(result, "2024-11-05");
    CHECK(old["content"][2]["type"] == "resource");
    CHECK(old["content"][2]["resource"]["blob"] == "UklGRg==");
    CHECK(mcp::toolResult(Json(), "2025-06-18")["content"][0]["text"] == "done");
}

TEST_CASE("MCP: tool names", "[core][mcp]")
{
    CHECK(mcp::toolName("clip.split") == "clip_split");
    CHECK(mcp::toolName("project.add-files") == "project_add_files");
    CHECK(mcp::toolName("look.frame") == "look_frame");
}
