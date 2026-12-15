// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/Journal.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace canawesome::core;

namespace {

// A project with its bus, journaling every undoable change the way the app does.
struct Session {
    Project project;
    CommandBus bus;
    Journal journal;

    Session()
    {
        addTimelineCommands(bus, project);
        bus.setObserver([this](const std::string& kind, const std::string& name, const Json& params) {
            if (name.empty() || bus.undoable(name)) journal.append(kind, name, params); // "" : trial, keep, drop, commit
        });
    }
};

std::filesystem::path tempJournal(const char* name)
{
    return std::filesystem::temp_directory_path() / (std::string("canawesome-test-") + name + ".journal");
}

} // namespace

TEST_CASE("replaying a journal gives back the project and its undo history", "[core][journal]")
{
    const auto path = tempJournal("replay");
    Json finalState;
    {
        Session s;
        s.bus.execute("media.add", {{"path", "a.mkv"}, {"duration", 10.0}});
        s.bus.execute("track.add", {});
        s.journal.start(path, s.project.toJson(), {{"file", "C:/Projects/demo.canawesome"}});
        s.bus.beginGroup("Add and split");
        s.bus.execute("clip.add", {{"track", "t2"}, {"media", "m1"}, {"start", 0}});
        s.bus.execute("clip.split", {{"clip", "c3"}, {"at", 4.0}});
        s.bus.endGroup();
        s.bus.execute("project.get"); // a query: not journaled
        s.bus.execute("clip.move", {{"clip", "c4"}, {"start", 6.0}});
        s.bus.undo();
        s.bus.redo();
        s.bus.execute("clip.delete", {{"clip", "c3"}});
        s.bus.undo();
        CHECK(s.journal.entries() == 7);
        finalState = s.project.toJson();
        // No close: as after a crash.
    }

    const auto summary = Journal::peek(path);
    CHECK(summary.entries == 7);
    CHECK(summary.meta["file"] == "C:/Projects/demo.canawesome");

    Session r;
    const auto replayed = Journal::replay(path, r.project, r.bus);
    CHECK(replayed.applied == 7);
    CHECK(replayed.skipped == 0);
    CHECK(r.project.toJson() == finalState);
    // The history came back too: redo the delete, then undo back to the base.
    REQUIRE(r.bus.canRedo());
    r.bus.redo();
    CHECK(r.project.tracks[0].clips.size() == 1);
    int undos = 0;
    while (r.bus.canUndo()) {
        r.bus.undo();
        ++undos;
    }
    CHECK(undos == 4); // delete, move, split, add (replayed one by one, so the group is two steps)
    CHECK(r.project.tracks[0].clips.empty());
    std::filesystem::remove(path);
}

TEST_CASE("trials and commits replay, so the redo steps come back as they were", "[core][journal][history]")
{
    const auto path = tempJournal("trial");
    Json finalState;
    {
        Session s;
        s.bus.execute("media.add", {{"path", "a.mkv"}, {"duration", 10.0}});
        s.bus.execute("track.add", {});
        s.journal.start(path, s.project.toJson(), {});
        s.bus.execute("clip.add", {{"track", "t2"}, {"media", "m1"}, {"start", 0}});
        s.bus.execute("clip.move", {{"clip", "c3"}, {"start", 2.0}});
        s.bus.execute("clip.move", {{"clip", "c3"}, {"start", 4.0}});
        s.bus.jumpTo(3); // media, track and clip kept; both moves undone
        s.bus.beginTrial();
        s.bus.execute("clip.move", {{"clip", "c3"}, {"start", 9.0}});
        s.bus.endTrial(false); // the moves can still come back
        s.bus.jumpTo(4);
        CHECK(s.bus.commitUndos() == 1);
        finalState = s.project.toJson();
    }
    Session r;
    const auto replayed = Journal::replay(path, r.project, r.bus);
    CHECK(replayed.skipped == 0);
    CHECK(r.project.toJson() == finalState);
    CHECK(r.bus.undoCount() == 2); // the journal's base already has the media and track
    CHECK_FALSE(r.bus.canRedo());
    std::filesystem::remove(path);
}

TEST_CASE("a line cut off by a crash is ignored, and a resumed journal keeps counting", "[core][journal]")
{
    const auto path = tempJournal("truncated");
    {
        Session s;
        s.journal.start(path, s.project.toJson(), Json::object());
        s.bus.execute("media.add", {{"path", "a.mkv"}, {"duration", 3.0}});
        s.bus.execute("track.add", {});
        s.journal.close(false);
    }
    {
        std::ofstream out(path, std::ios::binary | std::ios::app);
        out << R"({"kind":"execute","name":"clip.add","params":{"track":"t2","me)"; // no newline, no end
    }
    CHECK(Journal::peek(path).entries == 2);

    Session r;
    const auto replayed = Journal::replay(path, r.project, r.bus);
    CHECK(replayed.applied == 2);
    CHECK(r.project.media.size() == 1);
    CHECK(r.project.tracks.size() == 1);

    // Carry on writing where the crash left off (after rewriting the file without the broken line).
    r.journal.start(path, Project{}.toJson(), Json::object());
    r.journal.append("execute", "media.add", {{"path", "a.mkv"}, {"duration", 3.0}});
    r.journal.close(false);
    r.journal.resume(path);
    CHECK(r.journal.entries() == 1);
    r.journal.append("execute", "track.add", Json::object());
    r.journal.close(false);
    CHECK(Journal::peek(path).entries == 2);
    std::filesystem::remove(path);
}

TEST_CASE("files that are not journals are refused", "[core][journal]")
{
    const auto path = tempJournal("bad");
    {
        std::ofstream out(path, std::ios::binary);
        out << R"({"format":"canawesome-project/0"})" << '\n';
    }
    CHECK_THROWS_AS(Journal::peek(path), std::invalid_argument);
    Project p;
    CommandBus bus;
    CHECK_THROWS_AS(Journal::replay(path, p, bus), std::invalid_argument);
    CHECK_THROWS_AS(Journal::peek(tempJournal("missing")), std::invalid_argument);
    std::filesystem::remove(path);
}

TEST_CASE("journals and projects from when the app was called AwesomeCam or CamAwesome still open", "[core][journal]")
{
    const std::string oldName = GENERATE("awesomecam", "camawesome");
    const auto path = tempJournal(("old-name-" + oldName).c_str());
    Json finalState;
    {
        Session s;
        s.bus.execute("media.add", {{"path", "a.mkv"}, {"duration", 10.0}});
        s.bus.execute("track.add", {});
        s.journal.start(path, s.project.toJson(), {});
        s.bus.execute("clip.add", {{"track", "t2"}, {"media", "m1"}, {"start", 0}});
        finalState = s.project.toJson();
    }
    // Written as the old app did: its name in both formats.
    std::string text;
    {
        std::ifstream in(path, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), {});
    }
    for (std::size_t at; (at = text.find("canawesome-")) != std::string::npos;) text.replace(at, 11, oldName + "-");
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << text;
    }
    CHECK(text.find(oldName + "-journal/0") != std::string::npos);
    Session r;
    CHECK(Journal::replay(path, r.project, r.bus).applied == 1);
    CHECK(r.project.toJson() == finalState);

    Json old = finalState;
    old["format"] = oldName + "-project/0";
    CHECK(Project::fromJson(old).toJson() == finalState);
    std::filesystem::remove(path);
}
