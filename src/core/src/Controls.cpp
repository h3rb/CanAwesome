// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/Controls.hpp"

#include <algorithm>
#include <stdexcept>
#include <tuple>

namespace canawesome::core::controls {

namespace {

const std::vector<std::string> kGestures{"press", "release", "hold", "double", "turn", "move"};

std::string text(const Json& json, const char* key, const std::string& fallback = {})
{
    if (!json.contains(key)) return fallback;
    if (!json[key].is_string()) throw std::invalid_argument(std::string(key) + " must be text");
    return json[key].get<std::string>();
}

bool validName(std::string_view name)
{
    const auto dot = name.find('.');
    if (dot == std::string_view::npos || name.find('.', dot + 1) != std::string_view::npos) return false;
    auto part = [](std::string_view p) {
        if (p.empty() || p.front() < 'a' || p.front() > 'z') return false;
        return std::all_of(p.begin(), p.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
    };
    return part(name.substr(0, dot)) && part(name.substr(dot + 1));
}

} // namespace

Json toJson(const Binding& b)
{
    Json j{{"control", b.control}, {"action", b.action}};
    if (b.gesture != "press") j["gesture"] = b.gesture;
    if (b.context != "everywhere") j["context"] = b.context;
    if (!b.layer.empty()) j["layer"] = b.layer;
    if (!b.params.empty()) j["params"] = b.params;
    return j;
}

Binding bindingFromJson(const Json& j)
{
    if (!j.is_object()) throw std::invalid_argument("a binding must be an object");
    Binding b;
    b.control = text(j, "control");
    b.action = text(j, "action");
    b.gesture = text(j, "gesture", "press");
    b.context = text(j, "context", "everywhere");
    b.layer = text(j, "layer");
    if (b.control.empty()) throw std::invalid_argument("a binding needs a control");
    if (!validName(b.action)) throw std::invalid_argument("not an action name: " + b.action);
    if (std::find(kGestures.begin(), kGestures.end(), b.gesture) == kGestures.end())
        throw std::invalid_argument("unknown gesture: " + b.gesture);
    if (j.contains("params")) {
        if (!j["params"].is_object()) throw std::invalid_argument("params must be an object");
        b.params = j["params"];
    }
    return b;
}

Json toJson(const Profile& p)
{
    Json list = Json::array();
    for (const auto& b : p.bindings) list.push_back(toJson(b));
    return Json{{"format", kFormat}, {"id", p.id}, {"name", p.name}, {"device", p.device}, {"bindings", list}};
}

Profile profileFromJson(const Json& j)
{
    if (!j.is_object()) throw std::invalid_argument("a profile must be an object");
    if (text(j, "format") != kFormat) throw std::invalid_argument(std::string("not a ") + kFormat + " file");
    Profile p;
    p.id = text(j, "id");
    p.name = text(j, "name");
    p.device = text(j, "device");
    if (j.contains("bindings")) {
        if (!j["bindings"].is_array()) throw std::invalid_argument("bindings must be a list");
        for (const auto& b : j["bindings"]) p.bindings.push_back(bindingFromJson(b));
    }
    return p;
}

Json overridesToJson(const std::string& device, const Overrides& overrides)
{
    Json map = Json::object();
    for (const auto& [action, list] : overrides) {
        Json items = Json::array();
        for (const auto& b : list) items.push_back(toJson(b));
        map[action] = items;
    }
    return Json{{"format", kFormat}, {"device", device}, {"overrides", map}};
}

Overrides overridesFromJson(const Json& j, const std::string& device)
{
    if (!j.is_object() || text(j, "format") != kFormat) throw std::invalid_argument(std::string("not a ") + kFormat + " file");
    if (text(j, "device") != device) throw std::invalid_argument("these controls are for " + text(j, "device") + ", not " + device);
    Overrides out;
    if (!j.contains("overrides")) return out;
    if (!j["overrides"].is_object()) throw std::invalid_argument("overrides must be an object");
    for (const auto& [action, list] : j["overrides"].items()) {
        if (!validName(action)) throw std::invalid_argument("not an action name: " + action);
        if (!list.is_array()) throw std::invalid_argument("overrides of " + action + " must be a list");
        auto& bindings = out[action];
        for (const auto& b : list) {
            Binding binding = bindingFromJson(b);
            if (binding.action != action) throw std::invalid_argument("a binding under " + action + " runs " + binding.action);
            bindings.push_back(std::move(binding));
        }
    }
    return out;
}

Profile applyOverrides(const Profile& base, const Overrides& overrides)
{
    Profile p = base;
    p.bindings.clear();
    for (const auto& b : base.bindings)
        if (!overrides.contains(b.action)) p.bindings.push_back(b);
    for (const auto& [action, list] : overrides) p.bindings.insert(p.bindings.end(), list.begin(), list.end());
    return p;
}

const Binding* find(const Profile& profile, std::string_view control, std::string_view gesture,
                    const std::vector<std::string>& contexts, std::string_view layer)
{
    // Rank: a layer match beats the base layer; then the earlier context; "everywhere" last.
    const Binding* best = nullptr;
    std::tuple<int, std::size_t> bestRank{2, 0};
    for (const auto& b : profile.bindings) {
        if (b.control != control || b.gesture != gesture) continue;
        int layerRank = 2;
        if (!layer.empty() && b.layer == layer) layerRank = 0;
        else if (b.layer.empty()) layerRank = 1;
        else continue;
        std::size_t contextRank = contexts.size();
        if (b.context != "everywhere") {
            const auto it = std::find(contexts.begin(), contexts.end(), b.context);
            if (it == contexts.end()) continue;
            contextRank = static_cast<std::size_t>(it - contexts.begin());
        }
        const std::tuple<int, std::size_t> rank{layerRank, contextRank};
        if (best == nullptr || rank < bestRank) {
            best = &b;
            bestRank = rank;
        }
    }
    return best;
}

std::vector<std::string> controlsFor(const Profile& profile, std::string_view action)
{
    std::vector<std::string> out;
    for (const auto& b : profile.bindings)
        if (b.action == action && std::find(out.begin(), out.end(), b.control) == out.end()) out.push_back(b.control);
    return out;
}

std::vector<Conflict> conflicts(const Profile& profile)
{
    std::vector<Conflict> out;
    for (const auto& b : profile.bindings) {
        auto it = std::find_if(out.begin(), out.end(), [&](const Conflict& c) {
            return c.control == b.control && c.gesture == b.gesture && c.context == b.context && c.layer == b.layer;
        });
        if (it == out.end()) {
            out.push_back({b.control, b.gesture, b.context, b.layer, {b.action}});
        } else if (std::find(it->actions.begin(), it->actions.end(), b.action) == it->actions.end()) {
            it->actions.push_back(b.action);
        }
    }
    std::erase_if(out, [](const Conflict& c) { return c.actions.size() < 2; });
    return out;
}

Json resolveTokens(const Json& params, const TokenLookup& lookup)
{
    if (params.is_string()) {
        const auto& s = params.get_ref<const std::string&>();
        if (s.size() < 2 || s.front() != '$') return params;
        auto value = lookup ? lookup(std::string_view(s).substr(1)) : std::nullopt;
        if (!value) throw std::invalid_argument("nothing for " + s + " right now");
        return *value;
    }
    if (params.is_array()) {
        Json out = Json::array();
        for (const auto& v : params) out.push_back(resolveTokens(v, lookup));
        return out;
    }
    if (params.is_object()) {
        Json out = Json::object();
        for (const auto& [k, v] : params.items()) out[k] = resolveTokens(v, lookup);
        return out;
    }
    return params;
}

void ActionRegistry::add(ActionInfo info)
{
    if (!validName(info.name)) throw std::invalid_argument("not an action name: " + info.name);
    if (has(info.name)) throw std::invalid_argument("action already added: " + info.name);
    actions_.push_back(std::move(info));
}

bool ActionRegistry::has(std::string_view name) const
{
    return info(name) != nullptr;
}

const ActionInfo* ActionRegistry::info(std::string_view name) const
{
    const auto it = std::find_if(actions_.begin(), actions_.end(), [&](const ActionInfo& a) { return a.name == name; });
    return it == actions_.end() ? nullptr : &*it;
}

Json ActionRegistry::run(const std::string& name, const Json& params) const
{
    if (!has(name)) throw CommandError(CommandError::Code::UnknownCommand, "no action " + name);
    if (!handler_) throw CommandError(CommandError::Code::Failed, "actions cannot run here");
    return handler_(name, params.is_null() ? Json::object() : params);
}

} // namespace canawesome::core::controls
