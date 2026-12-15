// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/core/CommandBus.hpp"
#include "canawesome/core/Timeline.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>

namespace canawesome::core {

// Crash recovery for the open project. A journal is a JSON Lines file: a header with a snapshot of the
// project (the base) and free-form metadata, then one line per change the command bus made (execute,
// undo or redo, with the command's name and params). Each line is flushed as it is written, so after a
// crash, replaying the lines on the base gives back the project and its undo history, minus at most a
// line cut off mid-write.
//
//   {"format":"canawesome-journal/0","meta":{...},"project":{...}}
//   {"kind":"execute","name":"clip.move","params":{"clip":"c3","start":2.5}}
//   {"kind":"undo","name":"clip.move","params":{...}}
//   {"kind":"commit","name":"","params":{}}
//
// Lines with an empty name are the bus's own: "trial", "keep" and "drop" (CommandBus::beginTrial and
// endTrial) and "commit" (CommandBus::commitUndos).
//
// Only undoable commands belong in a journal (the caller filters): replaying record.start would start
// recording. Not thread-safe.
class Journal {
public:
    Journal() = default;
    ~Journal();
    Journal(const Journal&) = delete;
    Journal& operator=(const Journal&) = delete;

    // Starts a journal at `path`, replacing any file there. Throws std::runtime_error if it cannot be written.
    void start(const std::filesystem::path& path, const Json& base, const Json& meta);
    // Keeps writing to an existing journal (one just recovered). Throws std::runtime_error.
    void resume(const std::filesystem::path& path);
    void append(const std::string& kind, const std::string& name, const Json& params);
    // Closes the file; `remove` also deletes it (a clean exit, or a project that was just saved).
    void close(bool remove);

    [[nodiscard]] bool isOpen() const { return out_.is_open(); }
    [[nodiscard]] const std::filesystem::path& path() const { return path_; }
    [[nodiscard]] std::size_t entries() const { return entries_; }

    struct Summary {
        Json meta;
        std::size_t entries = 0; // complete change lines after the header
    };
    // Reads a journal's header and counts its changes. Throws std::invalid_argument if it is not one.
    static Summary peek(const std::filesystem::path& path);

    struct Replayed {
        Json meta;
        std::size_t applied = 0; // changes replayed
        std::size_t skipped = 0; // changes that could not be replayed (and everything after them)
    };
    // Loads the base into `project`, clears `bus`'s history and replays the changes through `bus`, which
    // must have the project's commands registered on `project`. Stops at the first change that fails.
    // Throws std::invalid_argument if the file is not a journal or its base is not a valid project.
    static Replayed replay(const std::filesystem::path& path, Project& project, CommandBus& bus);

private:
    std::ofstream out_;
    std::filesystem::path path_;
    std::size_t entries_ = 0;
};

} // namespace canawesome::core
