// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace canawesome::core {

using Json = nlohmann::json;

// Why a command was refused; the code maps onto JSON-RPC errors for the agent socket and MCP server.
class CommandError : public std::runtime_error {
public:
    enum class Code { UnknownCommand, InvalidParams, Failed, NothingToUndo, NothingToRedo };
    CommandError(Code code, const std::string& message) : std::runtime_error(message), code_(code) {}
    [[nodiscard]] Code code() const { return code_; }
    [[nodiscard]] const char* codeName() const;

private:
    Code code_;
};

// What a command is: its name (noun.verb, e.g. clip.trim), one line for people and agents, and its
// parameters as a JSON Schema object. The bus checks params against the schema before the handler runs.
// Supported schema keywords: type (object, array, string, number, integer, boolean, null), properties,
// required, additionalProperties (false), items, enum, minimum, maximum, minLength, default.
struct CommandSpec {
    std::string name;
    std::string summary;
    Json params = Json{{"type", "object"}};
    bool undoable = true; // false for queries and for actions that cannot be taken back (record.start)
};

// A finished command: what it returns to the caller, and how to take it back.
struct CommandResult {
    Json value;                    // returned to the caller (null by default)
    std::function<void()> undo;    // empty: nothing to undo (a query, or no change)
    std::function<void()> redo;    // empty: run the handler again with the same params
    std::string label;             // shown as "Undo <label>"; empty: the command's summary
};

using CommandHandler = std::function<CommandResult(const Json& params)>;

// The one way anything changes a project. The UI calls it in-process; the CLI, the agent socket and the
// MCP server call the same commands by name with JSON params, so everything a person can do, an agent
// can do and undo. Not thread-safe: call it from one thread (the GUI thread in the app).
class CommandBus {
public:
    CommandBus();
    ~CommandBus();
    CommandBus(const CommandBus&) = delete;
    CommandBus& operator=(const CommandBus&) = delete;

    // Throws std::invalid_argument for a duplicate or malformed name (expected noun.verb, lowercase).
    void add(CommandSpec spec, CommandHandler handler);
    [[nodiscard]] bool has(const std::string& name) const;
    // False for queries and irreversible actions, and for unknown names.
    [[nodiscard]] bool undoable(const std::string& name) const;
    // Every command with its schema: [{name, summary, params, undoable}], sorted by name. For --help,
    // the agent socket's discovery call and the MCP tool list.
    [[nodiscard]] Json describe() const;

    // Checks params (missing ones take their schema default), runs the command and records its undo step.
    // A command that changes something clears the redo stack. Throws CommandError.
    Json execute(const std::string& name, const Json& params = Json::object());

    // Several commands as one undo step (a drag, a paste of many clips). Groups nest; the outermost
    // label wins. An empty group records nothing.
    void beginGroup(const std::string& label);
    void endGroup();

    [[nodiscard]] bool canUndo() const;
    [[nodiscard]] bool canRedo() const;
    [[nodiscard]] std::string undoLabel() const; // empty when there is nothing to undo
    [[nodiscard]] std::size_t undoCount() const;  // the undo steps recorded (a trial change can tell if it made one)
    [[nodiscard]] std::string redoLabel() const;
    void undo(); // throws CommandError NothingToUndo
    void redo(); // throws CommandError NothingToRedo
    void clearHistory();

    // The session's steps for the history sidebar, oldest first: the done ones, then the undone ones in the
    // order redo would bring them back. [{label, at (ms since 1970, UTC), agent (an agent made it), done}].
    // While a trial is open its steps are left out, and the undone steps it put aside are shown.
    [[nodiscard]] Json steps() const;
    // Undoes or redoes until exactly `kept` steps are done: the step clicked in the history is the last kept
    // one, and the ones after it are undone but can still come back. Throws InvalidParams past the end,
    // Failed while a trial is open.
    void jumpTo(std::size_t kept);
    // Forgets the undone steps, so they can no longer be redone (a new change does the same). Returns how many.
    std::size_t commitUndos();

    // A change tried out before the person decides (a drag from the sidebar over the picture). Steps
    // recorded in a trial are undone by endTrial(false) as if never made: the redo stack they would have
    // cleared comes back, and the history log never sees them. endTrial(true) keeps them as ordinary steps.
    void beginTrial();
    void endTrial(bool keep);
    [[nodiscard]] bool inTrial() const;

    // Who is making the next steps: "" for the person at the app, "agent" for the agent socket. Recorded
    // with each step, for the robot mark in the history.
    void setSource(std::string source);
    [[nodiscard]] const std::string& source() const;

    // Called after every successful execute, undo and redo, with what happened: for the autosave journal,
    // dirty flags and the UI. kind: "execute", "undo" or "redo"; and, with an empty name, "trial", "keep" and
    // "drop" (beginTrial, endTrial) and "commit" (commitUndos), so a journal can replay them.
    using Observer = std::function<void(const std::string& kind, const std::string& name, const Json& params)>;
    void setObserver(Observer observer);
    // Called once per undo step: when one is recorded (a command, or a group when it ends), undone or redone,
    // with its label. kind: "do", "undo" or "redo"; "commit" with the number of undone steps forgotten as the
    // label. Steps made and dropped in a trial are never reported. For the project's history log.
    using StepObserver = std::function<void(const std::string& kind, const std::string& label)>;
    void setStepObserver(StepObserver observer);

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

// Checks `value` against `schema` (the subset described at CommandSpec) and fills in defaults.
// Returns the first problem as "path: what is wrong", or nullopt when it conforms.
[[nodiscard]] std::optional<std::string> validate(const Json& schema, Json& value, const std::string& path = "params");

} // namespace canawesome::core
