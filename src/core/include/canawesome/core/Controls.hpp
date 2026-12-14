// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/core/CommandBus.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Physical controls (keys now; MIDI, jog wheels and other devices later) bound to actions. Qt-free: the
// app turns key presses and device messages into control names, and this decides what they do.
// Design: docs/dev/controls.md.
namespace canawesome::core::controls {

inline constexpr const char* kFormat = "canawesome-controls/1";

// One control doing one thing. `control` names the control on its device: a key is its portable key text
// ("Ctrl+Shift+X"); devices will use "midi:<port>#n/cc:<ch>:<n>" and the like. `gesture` is press,
// release, hold, double, turn or move; `context` limits where it acts (everywhere, edit, record, ...);
// `layer` is a held modifier control's layer, empty for the base layer. `params` may hold context tokens:
// a string "$playhead" is replaced by the playhead's time when the action runs.
struct Binding {
    std::string control;
    std::string action;
    std::string gesture = "press";
    std::string context = "everywhere";
    std::string layer = {};  // default initializer keeps {control, action} aggregates warning-free on GCC/Clang
    Json params = Json::object();

    bool operator==(const Binding&) const = default;
};

// The bindings of one device model. A built-in profile ships with the app; a person's changes are kept as
// overrides: for each action they changed, the whole list of its bindings (empty: unbound). Actions the
// app adds later keep their built-in bindings.
struct Profile {
    std::string id;     // "keyboard", "shuttlepro-v2", ...
    std::string name;   // shown in the Controls page
    std::string device; // what the profile is for: "keyboard", or a device's model id
    std::vector<Binding> bindings;
};

using Overrides = std::map<std::string, std::vector<Binding>>;

[[nodiscard]] Json toJson(const Binding& binding);
[[nodiscard]] Binding bindingFromJson(const Json& json); // throws std::invalid_argument
[[nodiscard]] Json toJson(const Profile& profile);
[[nodiscard]] Profile profileFromJson(const Json& json); // throws std::invalid_argument

// A person's overrides as a file: {"format", "device", "overrides": {action: [binding, ...]}}.
[[nodiscard]] Json overridesToJson(const std::string& device, const Overrides& overrides);
[[nodiscard]] Overrides overridesFromJson(const Json& json, const std::string& device); // throws std::invalid_argument

// The built-in profile with each overridden action's bindings replaced.
[[nodiscard]] Profile applyOverrides(const Profile& base, const Overrides& overrides);

// The binding for a control's gesture. `contexts` lists the contexts in force, most specific first;
// "everywhere" always matches, after them. A binding on `layer` wins over a base-layer one; with no
// layer binding, the base layer's acts.
[[nodiscard]] const Binding* find(const Profile& profile, std::string_view control, std::string_view gesture,
                                  const std::vector<std::string>& contexts, std::string_view layer = {});

// The controls bound to an action, in profile order, each once.
[[nodiscard]] std::vector<std::string> controlsFor(const Profile& profile, std::string_view action);

// Two or more actions on the same control, gesture, context and layer: only one can act.
struct Conflict {
    std::string control, gesture, context, layer;
    std::vector<std::string> actions;
};
[[nodiscard]] std::vector<Conflict> conflicts(const Profile& profile);

// Replaces every string in `params` (at any depth) that starts with '$' by lookup(name without '$').
// Throws std::invalid_argument naming the token when lookup has no value for it.
using TokenLookup = std::function<std::optional<Json>(std::string_view token)>;
[[nodiscard]] Json resolveTokens(const Json& params, const TokenLookup& lookup);

// Things a control can do besides the bus's commands: transport, navigation, view and dialogs. These
// change no project (or run bus commands themselves), so they leave no undo step of their own.
struct ActionInfo {
    std::string name;  // noun.verb, like a command
    std::string label; // for people: "Play or pause"
    std::string group; // "Playback", "Timeline", ...
    std::string kind = "trigger"; // trigger; value and delta later, for faders and wheels
};

class ActionRegistry {
public:
    using Handler = std::function<Json(const std::string& name, const Json& params)>;

    // Throws std::invalid_argument for a duplicate or malformed name.
    void add(ActionInfo info);
    [[nodiscard]] bool has(std::string_view name) const;
    [[nodiscard]] const ActionInfo* info(std::string_view name) const;
    [[nodiscard]] const std::vector<ActionInfo>& list() const { return actions_; }

    // One handler runs every action (the app forwards them to its UI). Unset, run() throws.
    void setHandler(Handler handler) { handler_ = std::move(handler); }
    // Runs an action of this registry. Throws CommandError UnknownCommand for a name it does not have.
    Json run(const std::string& name, const Json& params = Json::object()) const;

private:
    std::vector<ActionInfo> actions_;
    Handler handler_;
};

} // namespace canawesome::core::controls
