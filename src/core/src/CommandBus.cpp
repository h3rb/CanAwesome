// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/CommandBus.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <utility>

namespace canawesome::core {

const char* CommandError::codeName() const
{
    switch (code_) {
    case Code::UnknownCommand: return "unknown_command";
    case Code::InvalidParams: return "invalid_params";
    case Code::Failed: return "failed";
    case Code::NothingToUndo: return "nothing_to_undo";
    case Code::NothingToRedo: return "nothing_to_redo";
    }
    return "failed";
}

namespace {

bool validName(const std::string& name)
{
    // noun.verb with optional further parts: lowercase letters, digits and '-', at least one dot.
    if (name.empty() || name.front() == '.' || name.back() == '.' || name.find('.') == std::string::npos) return false;
    char prev = 0;
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
        if (!ok || (c == '.' && prev == '.')) return false;
        prev = c;
    }
    return true;
}

bool hasType(const Json& value, const std::string& type)
{
    if (type == "object") return value.is_object();
    if (type == "array") return value.is_array();
    if (type == "string") return value.is_string();
    if (type == "boolean") return value.is_boolean();
    if (type == "null") return value.is_null();
    if (type == "number") return value.is_number();
    if (type == "integer") {
        if (value.is_number_integer()) return true;
        if (!value.is_number_float()) return false;
        const double v = value.get<double>();
        return std::isfinite(v) && std::floor(v) == v;
    }
    return false;
}

// One step of history: a single command or a group of them.
struct Step {
    std::string label;
    std::vector<std::function<void()>> undos; // in execution order; undone in reverse
    std::vector<std::function<void()>> redos;
    std::vector<std::pair<std::string, Json>> commands; // for the observer
    std::int64_t at = 0;  // when it was recorded: ms since 1970, UTC
    std::string source;   // "" the person, "agent" the agent socket
};

std::int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

Json describeStep(const Step& s, bool done)
{
    return {{"label", s.label}, {"at", s.at}, {"agent", s.source == "agent"}, {"done", done}};
}

} // namespace

std::optional<std::string> validate(const Json& schema, Json& value, const std::string& path)
{
    if (!schema.is_object()) return std::nullopt;
    if (const auto t = schema.find("type"); t != schema.end()) {
        bool ok = false;
        if (t->is_string()) ok = hasType(value, t->get<std::string>());
        else if (t->is_array())
            ok = std::any_of(t->begin(), t->end(), [&](const Json& one) { return one.is_string() && hasType(value, one.get<std::string>()); });
        if (!ok) return path + ": expected " + t->dump() + ", got " + value.type_name();
        // An integral float (3.0) passed as integer becomes an integer, so handlers can get<int>().
        if (t->is_string() && *t == "integer" && value.is_number_float()) value = static_cast<std::int64_t>(value.get<double>());
    }
    if (const auto e = schema.find("enum"); e != schema.end() && e->is_array()) {
        if (std::find(e->begin(), e->end(), value) == e->end()) return path + ": must be one of " + e->dump();
    }
    if (value.is_number()) {
        const double v = value.get<double>();
        if (const auto m = schema.find("minimum"); m != schema.end() && m->is_number() && v < m->get<double>())
            return path + ": must be at least " + m->dump();
        if (const auto m = schema.find("maximum"); m != schema.end() && m->is_number() && v > m->get<double>())
            return path + ": must be at most " + m->dump();
    }
    if (value.is_string()) {
        if (const auto m = schema.find("minLength"); m != schema.end() && m->is_number_unsigned() &&
                                                     value.get_ref<const std::string&>().size() < m->get<std::size_t>())
            return path + ": must be at least " + m->dump() + " characters";
    }
    if (value.is_object()) {
        const auto props = schema.find("properties");
        if (props != schema.end() && props->is_object()) {
            for (const auto& [key, sub] : props->items()) {
                if (!value.contains(key) && sub.is_object() && sub.contains("default")) value[key] = sub["default"];
            }
        }
        if (const auto req = schema.find("required"); req != schema.end() && req->is_array()) {
            for (const auto& key : *req) {
                if (key.is_string() && !value.contains(key.get<std::string>())) return path + "." + key.get<std::string>() + ": required";
            }
        }
        const auto extra = schema.find("additionalProperties");
        const bool closed = extra != schema.end() && extra->is_boolean() && !extra->get<bool>();
        for (auto it = value.begin(); it != value.end(); ++it) {
            const bool known = props != schema.end() && props->is_object() && props->contains(it.key());
            if (!known) {
                if (closed) return path + "." + it.key() + ": not a parameter of this command";
                continue;
            }
            if (auto problem = validate((*props)[it.key()], it.value(), path + "." + it.key())) return problem;
        }
    }
    if (value.is_array()) {
        if (const auto items = schema.find("items"); items != schema.end()) {
            for (std::size_t i = 0; i < value.size(); ++i) {
                if (auto problem = validate(*items, value[i], path + "[" + std::to_string(i) + "]")) return problem;
            }
        }
    }
    return std::nullopt;
}

struct CommandBus::Impl {
    struct Entry {
        CommandSpec spec;
        CommandHandler handler;
    };
    std::map<std::string, Entry> commands;
    std::vector<Step> undo;
    std::vector<Step> redo;
    std::optional<Step> group;
    int groupDepth = 0;
    Observer observer;
    StepObserver stepObserver;
    std::string source;
    // An open trial: steps at undo[trialBase] and on are provisional; the redo stack the first of them
    // cleared waits in `stash` until the trial ends.
    bool trial = false;
    std::size_t trialBase = 0;
    std::optional<std::vector<Step>> stash;

    void notify(const char* kind, const std::string& name, const Json& params) const
    {
        if (observer) observer(kind, name, params);
    }

    void record(Step step)
    {
        if (step.undos.empty()) return;
        step.at = nowMs();
        step.source = source;
        const std::string label = step.label;
        undo.push_back(std::move(step));
        if (trial) {
            if (!stash) stash = std::move(redo);
            redo.clear();
            return; // reported when the trial is kept
        }
        redo.clear();
        if (stepObserver) stepObserver("do", label);
    }

    void undoOne()
    {
        Step step = std::move(undo.back());
        undo.pop_back();
        for (auto it = step.undos.rbegin(); it != step.undos.rend(); ++it) (*it)();
        for (auto it = step.commands.rbegin(); it != step.commands.rend(); ++it) notify("undo", it->first, it->second);
        const std::string label = step.label;
        redo.push_back(std::move(step));
        if (stepObserver) stepObserver("undo", label);
    }

    void redoOne()
    {
        Step step = std::move(redo.back());
        redo.pop_back();
        for (auto& r : step.redos) r();
        for (const auto& [name, params] : step.commands) notify("redo", name, params);
        const std::string label = step.label;
        undo.push_back(std::move(step));
        if (stepObserver) stepObserver("redo", label);
    }
};

CommandBus::CommandBus() : d_(std::make_unique<Impl>()) {}
CommandBus::~CommandBus() = default;

void CommandBus::add(CommandSpec spec, CommandHandler handler)
{
    if (!validName(spec.name)) throw std::invalid_argument("command name must be lowercase noun.verb: " + spec.name);
    if (!handler) throw std::invalid_argument("command " + spec.name + " has no handler");
    if (d_->commands.count(spec.name) != 0) throw std::invalid_argument("command already registered: " + spec.name);
    if (!spec.params.is_object()) throw std::invalid_argument("command " + spec.name + ": params schema must be an object");
    std::string name = spec.name;
    d_->commands.emplace(std::move(name), Impl::Entry{std::move(spec), std::move(handler)});
}

bool CommandBus::has(const std::string& name) const
{
    return d_->commands.count(name) != 0;
}

bool CommandBus::undoable(const std::string& name) const
{
    const auto it = d_->commands.find(name);
    return it != d_->commands.end() && it->second.spec.undoable;
}

Json CommandBus::describe() const
{
    Json out = Json::array();
    for (const auto& [name, e] : d_->commands) { // std::map: sorted by name
        out.push_back({{"name", name}, {"summary", e.spec.summary}, {"params", e.spec.params}, {"undoable", e.spec.undoable}});
    }
    return out;
}

Json CommandBus::execute(const std::string& name, const Json& params)
{
    const auto it = d_->commands.find(name);
    if (it == d_->commands.end()) throw CommandError(CommandError::Code::UnknownCommand, "no command " + name);
    const auto& entry = it->second;
    Json checked = params.is_null() ? Json::object() : params;
    if (auto problem = validate(entry.spec.params, checked)) throw CommandError(CommandError::Code::InvalidParams, *problem);

    CommandResult result;
    try {
        result = entry.handler(checked);
    } catch (const CommandError&) {
        throw;
    } catch (const std::exception& e) {
        throw CommandError(CommandError::Code::Failed, name + ": " + e.what());
    }

    if (entry.spec.undoable && result.undo) {
        auto redo = result.redo;
        if (!redo) {
            // Replaying the handler is the redo; its own new undo replaces nothing because the step keeps the first.
            const CommandHandler handler = entry.handler;
            redo = [handler, checked] { (void)handler(checked); };
        }
        const std::string label = !result.label.empty() ? result.label : entry.spec.summary;
        if (d_->group) {
            d_->group->undos.push_back(std::move(result.undo));
            d_->group->redos.push_back(std::move(redo));
            d_->group->commands.emplace_back(name, checked);
        } else {
            Step step;
            step.label = label;
            step.undos.push_back(std::move(result.undo));
            step.redos.push_back(std::move(redo));
            step.commands.emplace_back(name, checked);
            d_->record(std::move(step));
        }
    }
    d_->notify("execute", name, checked);
    return result.value;
}

void CommandBus::beginGroup(const std::string& label)
{
    if (d_->groupDepth++ == 0) {
        d_->group = Step{};
        d_->group->label = label;
    }
}

void CommandBus::endGroup()
{
    if (d_->groupDepth == 0) return;
    if (--d_->groupDepth > 0) return;
    Step step = std::move(*d_->group);
    d_->group.reset();
    d_->record(std::move(step));
}

bool CommandBus::canUndo() const
{
    return !d_->undo.empty();
}

bool CommandBus::canRedo() const
{
    return !d_->redo.empty();
}

std::size_t CommandBus::undoCount() const
{
    return d_->undo.size();
}

std::string CommandBus::undoLabel() const
{
    return d_->undo.empty() ? std::string() : d_->undo.back().label;
}

std::string CommandBus::redoLabel() const
{
    return d_->redo.empty() ? std::string() : d_->redo.back().label;
}

void CommandBus::undo()
{
    if (d_->undo.empty()) throw CommandError(CommandError::Code::NothingToUndo, "nothing to undo");
    d_->undoOne();
}

void CommandBus::redo()
{
    if (d_->redo.empty()) throw CommandError(CommandError::Code::NothingToRedo, "nothing to redo");
    d_->redoOne();
}

void CommandBus::clearHistory()
{
    d_->undo.clear();
    d_->redo.clear();
    d_->trial = false;
    d_->stash.reset();
}

Json CommandBus::steps() const
{
    Json out = Json::array();
    const std::size_t done = d_->trial ? std::min(d_->trialBase, d_->undo.size()) : d_->undo.size();
    for (std::size_t i = 0; i < done; ++i) out.push_back(describeStep(d_->undo[i], true));
    const std::vector<Step>& undone = d_->trial && d_->stash ? *d_->stash : d_->redo;
    for (auto it = undone.rbegin(); it != undone.rend(); ++it) out.push_back(describeStep(*it, false));
    return out;
}

void CommandBus::jumpTo(std::size_t kept)
{
    if (d_->trial) throw CommandError(CommandError::Code::Failed, "a change is being tried; finish it first");
    if (kept > d_->undo.size() + d_->redo.size())
        throw CommandError(CommandError::Code::InvalidParams,
                           "kept: there are only " + std::to_string(d_->undo.size() + d_->redo.size()) + " steps");
    while (d_->undo.size() > kept) d_->undoOne();
    while (d_->undo.size() < kept) d_->redoOne();
}

std::size_t CommandBus::commitUndos()
{
    if (d_->trial) throw CommandError(CommandError::Code::Failed, "a change is being tried; finish it first");
    const std::size_t n = d_->redo.size();
    if (n == 0) return 0;
    d_->redo.clear();
    d_->notify("commit", std::string(), Json::object());
    if (d_->stepObserver) d_->stepObserver("commit", std::to_string(n));
    return n;
}

void CommandBus::beginTrial()
{
    if (d_->trial) return;
    d_->trial = true;
    d_->trialBase = d_->undo.size();
    d_->stash.reset();
    d_->notify("trial", std::string(), Json::object());
}

void CommandBus::endTrial(bool keep)
{
    if (!d_->trial) return;
    d_->trial = false;
    // An undo during the trial (there should be none) may have taken back steps from before it.
    const std::size_t base = std::min(d_->trialBase, d_->undo.size());
    if (keep) {
        d_->stash.reset();
        d_->notify("keep", std::string(), Json::object());
        if (d_->stepObserver)
            for (std::size_t i = base; i < d_->undo.size(); ++i) d_->stepObserver("do", d_->undo[i].label);
        return;
    }
    while (d_->undo.size() > base) {
        Step step = std::move(d_->undo.back());
        d_->undo.pop_back();
        for (auto it = step.undos.rbegin(); it != step.undos.rend(); ++it) (*it)();
    }
    if (d_->stash) d_->redo = std::move(*d_->stash);
    d_->stash.reset();
    d_->notify("drop", std::string(), Json::object());
}

bool CommandBus::inTrial() const
{
    return d_->trial;
}

void CommandBus::setSource(std::string source)
{
    d_->source = std::move(source);
}

const std::string& CommandBus::source() const
{
    return d_->source;
}

void CommandBus::setStepObserver(StepObserver observer)
{
    d_->stepObserver = std::move(observer);
}

void CommandBus::setObserver(Observer observer)
{
    d_->observer = std::move(observer);
}

} // namespace canawesome::core
