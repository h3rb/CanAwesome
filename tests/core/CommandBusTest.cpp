// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/CommandBus.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using canawesome::core::CommandBus;
using canawesome::core::CommandError;
using canawesome::core::CommandResult;
using canawesome::core::CommandSpec;
using canawesome::core::Json;

namespace {

// A tiny model: a list of clip names, with add and rename commands and a query.
struct Model {
    std::vector<std::string> clips;
};

void addCommands(CommandBus& bus, Model& m)
{
    bus.add({"clip.add", "Add clip",
             Json::parse(R"({"type":"object","properties":{"name":{"type":"string","minLength":1},
                             "at":{"type":"integer","minimum":0}},"required":["name"],"additionalProperties":false})")},
            [&m](const Json& p) {
                const auto name = p["name"].get<std::string>();
                const auto at = p.contains("at") ? std::min<std::size_t>(p["at"].get<std::size_t>(), m.clips.size()) : m.clips.size();
                m.clips.insert(m.clips.begin() + static_cast<std::ptrdiff_t>(at), name);
                CommandResult r;
                r.value = {{"index", at}};
                r.undo = [&m, at] { m.clips.erase(m.clips.begin() + static_cast<std::ptrdiff_t>(at)); };
                return r;
            });
    bus.add({"clip.rename", "Rename clip",
             Json::parse(R"({"type":"object","properties":{"index":{"type":"integer","minimum":0},
                             "name":{"type":"string"}},"required":["index","name"]})")},
            [&m](const Json& p) {
                const auto i = p["index"].get<std::size_t>();
                if (i >= m.clips.size()) throw std::out_of_range("no clip " + std::to_string(i));
                const std::string before = m.clips[i];
                const std::string after = p["name"].get<std::string>();
                m.clips[i] = after;
                CommandResult r;
                r.undo = [&m, i, before] { m.clips[i] = before; };
                r.redo = [&m, i, after] { m.clips[i] = after; };
                r.label = "Rename " + before;
                return r;
            });
    bus.add({"clip.count", "Count clips", Json{{"type", "object"}}, false},
            [&m](const Json&) { return CommandResult{Json(m.clips.size()), {}, {}, {}}; });
}

} // namespace

TEST_CASE("commands run by name with checked params, and undo and redo", "[core][commands]")
{
    Model m;
    CommandBus bus;
    addCommands(bus, m);

    CHECK(bus.execute("clip.add", {{"name", "intro"}})["index"] == 0);
    CHECK(bus.execute("clip.add", {{"name", "outro"}}) == Json{{"index", 1}});
    bus.execute("clip.add", {{"name", "middle"}, {"at", 1.0}}); // an integral float counts as an integer
    CHECK(m.clips == std::vector<std::string>{"intro", "middle", "outro"});
    CHECK(bus.execute("clip.count") == 3);

    bus.execute("clip.rename", {{"index", 0}, {"name", "opening"}});
    CHECK(bus.undoLabel() == "Rename intro");
    bus.undo();
    CHECK(m.clips[0] == "intro");
    CHECK(bus.redoLabel() == "Rename intro");
    bus.redo();
    CHECK(m.clips[0] == "opening");

    bus.undo(); // rename
    bus.undo(); // add middle
    CHECK(m.clips == std::vector<std::string>{"intro", "outro"});
    bus.redo(); // add middle again, by running the handler with the same params
    CHECK(m.clips == std::vector<std::string>{"intro", "middle", "outro"});

    // A new change drops what could be redone.
    bus.undo();
    CHECK(bus.canRedo());
    bus.execute("clip.add", {{"name", "credits"}});
    CHECK_FALSE(bus.canRedo());
}

TEST_CASE("bad calls are refused with a reason and change nothing", "[core][commands]")
{
    Model m;
    CommandBus bus;
    addCommands(bus, m);

    const auto code = [&](const std::string& name, const Json& params) {
        try {
            bus.execute(name, params);
        } catch (const CommandError& e) {
            return std::string(e.codeName()) + " " + e.what();
        }
        return std::string("ok");
    };
    CHECK(code("clip.delete", {}) == "unknown_command no command clip.delete");
    CHECK(code("clip.add", {}) == "invalid_params params.name: required");
    CHECK(code("clip.add", {{"name", ""}}) == "invalid_params params.name: must be at least 1 characters");
    CHECK(code("clip.add", {{"name", "x"}, {"at", -1}}) == "invalid_params params.at: must be at least 0");
    CHECK(code("clip.add", {{"name", "x"}, {"at", 1.5}}) == "invalid_params params.at: expected \"integer\", got number");
    CHECK(code("clip.add", {{"name", "x"}, {"colour", "red"}}) == "invalid_params params.colour: not a parameter of this command");
    CHECK(code("clip.rename", {{"index", 4}, {"name", "x"}}) == "failed clip.rename: no clip 4");
    CHECK(m.clips.empty());
    CHECK_FALSE(bus.canUndo());
    CHECK_THROWS_AS(bus.undo(), CommandError);

    CHECK_THROWS_AS(bus.add({"Clip.Add", "", Json::object()}, [](const Json&) { return CommandResult{}; }), std::invalid_argument);
    CHECK_THROWS_AS(bus.add({"clip.add", "", Json::object()}, [](const Json&) { return CommandResult{}; }), std::invalid_argument);
}

TEST_CASE("a group is one undo step; queries leave no history", "[core][commands]")
{
    Model m;
    CommandBus bus;
    addCommands(bus, m);
    std::vector<std::string> seen;
    bus.setObserver([&](const std::string& kind, const std::string& name, const Json&) { seen.push_back(kind + " " + name); });

    bus.beginGroup("Paste 3 clips");
    bus.beginGroup("inner");
    bus.execute("clip.add", {{"name", "a"}});
    bus.execute("clip.add", {{"name", "b"}});
    bus.endGroup();
    bus.execute("clip.add", {{"name", "c"}});
    bus.endGroup();
    bus.execute("clip.count");
    CHECK(bus.undoLabel() == "Paste 3 clips");

    bus.undo();
    CHECK(m.clips.empty());
    CHECK_FALSE(bus.canUndo());
    bus.redo();
    CHECK(m.clips == std::vector<std::string>{"a", "b", "c"});

    bus.beginGroup("nothing");
    bus.endGroup();
    CHECK(bus.undoLabel() == "Paste 3 clips");

    CHECK(seen == std::vector<std::string>{"execute clip.add", "execute clip.add", "execute clip.add", "execute clip.count",
                                           "undo clip.add", "undo clip.add", "undo clip.add", "redo clip.add", "redo clip.add",
                                           "redo clip.add"});
}

TEST_CASE("describe lists every command with its schema, for agents", "[core][commands]")
{
    Model m;
    CommandBus bus;
    addCommands(bus, m);
    const Json d = bus.describe();
    REQUIRE(d.size() == 3);
    CHECK(d[0]["name"] == "clip.add");
    CHECK(d[0]["params"]["required"] == Json::array({"name"}));
    CHECK(d[1]["name"] == "clip.count");
    CHECK(d[1]["undoable"] == false);
    CHECK(d[2]["summary"] == "Rename clip");
}

TEST_CASE("the history jumps to a kept step and forward again until committed", "[core][commands][history]")
{
    Model m;
    CommandBus bus;
    addCommands(bus, m);
    std::vector<std::string> log;
    bus.setStepObserver([&](const std::string& kind, const std::string& label) { log.push_back(kind + " " + label); });
    bus.execute("clip.add", {{"name", "a"}});
    bus.setSource("agent");
    bus.execute("clip.add", {{"name", "b"}});
    bus.setSource("");
    bus.execute("clip.add", {{"name", "c"}});

    Json steps = bus.steps();
    REQUIRE(steps.size() == 3);
    CHECK(steps[1]["agent"] == true);
    CHECK(steps[0]["agent"] == false);
    CHECK(steps[2]["at"].get<std::int64_t>() > 0);

    bus.jumpTo(1); // "a" is the last kept step
    CHECK(m.clips == std::vector<std::string>{"a"});
    steps = bus.steps();
    REQUIRE(steps.size() == 3);
    CHECK(steps[0]["done"] == true);
    CHECK(steps[1]["done"] == false);
    CHECK(steps[2]["done"] == false);
    CHECK(steps[1]["agent"] == true); // in redo order, still marked

    bus.jumpTo(3); // and forward again
    CHECK(m.clips == std::vector<std::string>{"a", "b", "c"});
    bus.jumpTo(0);
    CHECK(m.clips.empty());
    bus.jumpTo(2);
    CHECK(m.clips == std::vector<std::string>{"a", "b"});
    CHECK_THROWS_AS(bus.jumpTo(4), CommandError);

    log.clear();
    CHECK(bus.commitUndos() == 1);
    CHECK(log == std::vector<std::string>{"commit 1"});
    CHECK(bus.steps().size() == 2);
    CHECK_FALSE(bus.canRedo());
    CHECK(bus.commitUndos() == 0);
}

TEST_CASE("a dropped trial leaves no trace, and keeps the redo steps", "[core][commands][history]")
{
    Model m;
    CommandBus bus;
    addCommands(bus, m);
    std::vector<std::string> log;
    std::vector<std::string> kinds;
    bus.setStepObserver([&](const std::string& kind, const std::string& label) { log.push_back(kind + " " + label); });
    bus.setObserver([&](const std::string& kind, const std::string&, const Json&) { kinds.push_back(kind); });
    bus.execute("clip.add", {{"name", "a"}});
    bus.execute("clip.add", {{"name", "b"}});
    bus.undo(); // "b" can come back
    log.clear();
    kinds.clear();

    bus.beginTrial();
    bus.execute("clip.add", {{"name", "trial"}});
    CHECK(m.clips == std::vector<std::string>{"a", "trial"});
    CHECK(bus.undoCount() == 2);       // counted while it is tried
    CHECK(bus.steps().size() == 2);    // but the history shows a, and b undone
    CHECK(bus.steps()[1]["label"] == "Add clip");
    CHECK(bus.steps()[1]["done"] == false);
    CHECK_THROWS_AS(bus.jumpTo(0), CommandError);
    bus.endTrial(false);
    CHECK(m.clips == std::vector<std::string>{"a"});
    CHECK(log.empty());
    CHECK(kinds == std::vector<std::string>{"trial", "execute", "drop"});
    REQUIRE(bus.canRedo());
    bus.redo();
    CHECK(m.clips == std::vector<std::string>{"a", "b"});

    // Kept: an ordinary step, which clears the redo stack as any change does.
    bus.undo();
    log.clear();
    bus.beginTrial();
    bus.execute("clip.add", {{"name", "kept"}});
    bus.endTrial(true);
    CHECK(log == std::vector<std::string>{"do Add clip"});
    CHECK_FALSE(bus.canRedo());
    CHECK(m.clips == std::vector<std::string>{"a", "kept"});
}
