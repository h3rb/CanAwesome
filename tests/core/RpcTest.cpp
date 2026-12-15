// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/Rpc.hpp"
#include "canawesome/core/Timeline.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace canawesome::core;

namespace {

Json call(CommandBus& bus, const std::string& line)
{
    const auto out = rpc::handleLine(bus, line);
    REQUIRE(out.has_value());
    return Json::parse(*out);
}

} // namespace

TEST_CASE("bus commands are JSON-RPC methods, with undo, redo and a command list", "[core][rpc]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);

    CHECK(call(bus, R"({"jsonrpc":"2.0","id":1,"method":"media.add","params":{"path":"a.mkv","duration":5}})") ==
          Json{{"jsonrpc", "2.0"}, {"id", 1}, {"result", {{"id", "m1"}}}});
    CHECK(call(bus, R"({"jsonrpc":"2.0","id":"t","method":"track.add"})")["result"]["id"] == "t2");
    call(bus, R"({"jsonrpc":"2.0","id":2,"method":"clip.add","params":{"track":"t2","media":"m1","start":0}})");
    CHECK(p.tracks[0].clips.size() == 1);

    CHECK(call(bus, R"({"jsonrpc":"2.0","id":3,"method":"undo"})")["result"] == Json{{"undone", "Add clip"}});
    CHECK(p.tracks[0].clips.empty());
    CHECK(call(bus, R"({"jsonrpc":"2.0","id":4,"method":"redo"})")["result"] == Json{{"redone", "Add clip"}});
    CHECK(p.tracks[0].clips.size() == 1);

    const Json list = call(bus, R"({"jsonrpc":"2.0","id":5,"method":"commands.list"})")["result"];
    REQUIRE(list.is_array());
    CHECK(list.size() >= 20); // every timeline command (callouts, annotations, captions, clip sound, cursor, transitions, relinking, zooms, the look), and more as features add theirs

    // A notification runs but gets no reply.
    CHECK_FALSE(rpc::handleLine(bus, R"({"jsonrpc":"2.0","method":"clip.split","params":{"clip":"c3","at":2}})").has_value());
    CHECK(p.tracks[0].clips.size() == 2);

    // A batch answers each request that has an id.
    const Json batch = call(bus, R"([{"jsonrpc":"2.0","id":6,"method":"project.get"},
                                     {"jsonrpc":"2.0","method":"undo"},
                                     {"jsonrpc":"2.0","id":7,"method":"clip.delete","params":{"clip":"c9"}}])");
    REQUIRE(batch.size() == 2);
    CHECK(batch[0]["result"]["duration"] == 5.0);
    CHECK(batch[1]["error"]["code"] == rpc::kFailed);
}

TEST_CASE("the history sidebar's list, jump and commit are methods too", "[core][rpc][history]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);
    const std::size_t tracks = p.tracks.size();
    call(bus, R"({"jsonrpc":"2.0","id":1,"method":"media.add","params":{"path":"a.mkv","duration":5}})");
    call(bus, R"({"jsonrpc":"2.0","id":2,"method":"track.add"})");
    Json h = call(bus, R"({"jsonrpc":"2.0","id":3,"method":"history.list"})")["result"];
    CHECK(h["kept"] == 2);
    REQUIRE(h["steps"].size() == 2);
    CHECK(call(bus, R"({"jsonrpc":"2.0","id":4,"method":"history.jump","params":{"kept":0}})")["result"]["kept"] == 0);
    CHECK(p.tracks.size() == tracks);
    CHECK(p.media.empty());
    h = call(bus, R"({"jsonrpc":"2.0","id":5,"method":"history.list"})")["result"];
    CHECK(h["kept"] == 0);
    CHECK(h["steps"][1]["done"] == false);
    CHECK(call(bus, R"({"jsonrpc":"2.0","id":6,"method":"history.jump","params":{"kept":1}})")["result"]["kept"] == 1);
    CHECK(call(bus, R"({"jsonrpc":"2.0","id":7,"method":"history.jump","params":{"kept":9}})")["error"]["code"] == rpc::kInvalidParams);
    CHECK(call(bus, R"({"jsonrpc":"2.0","id":8,"method":"history.jump"})")["error"]["code"] == rpc::kInvalidParams);
    CHECK(call(bus, R"({"jsonrpc":"2.0","id":9,"method":"history.commit"})")["result"]["committed"] == 1);
    CHECK_FALSE(bus.canRedo());
}

TEST_CASE("bad requests get JSON-RPC errors with the bus's reason", "[core][rpc]")
{
    Project p;
    CommandBus bus;
    addTimelineCommands(bus, p);

    CHECK(call(bus, "{not json")["error"]["code"] == rpc::kParseError);
    CHECK(call(bus, R"({"id":1,"method":"undo"})")["error"]["code"] == rpc::kInvalidRequest);
    CHECK(call(bus, R"({"jsonrpc":"2.0","id":1,"method":"clip.fly"})")["error"] ==
          Json{{"code", rpc::kMethodNotFound}, {"message", "no command clip.fly"}, {"data", {{"code", "unknown_command"}}}});
    const Json bad = call(bus, R"({"jsonrpc":"2.0","id":2,"method":"media.add","params":{"duration":1}})");
    CHECK(bad["error"]["code"] == rpc::kInvalidParams);
    CHECK(bad["error"]["message"] == "params.path: required");
    CHECK(call(bus, R"({"jsonrpc":"2.0","id":3,"method":"undo"})")["error"]["code"] == rpc::kNothingToUndo);
    CHECK(call(bus, R"({"jsonrpc":"2.0","id":4,"method":"media.add","params":[1]})")["error"]["code"] == rpc::kInvalidParams);
    CHECK(call(bus, "[]")["error"]["code"] == rpc::kInvalidRequest);
    CHECK(p.media.empty());
}
