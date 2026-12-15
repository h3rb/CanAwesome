// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/Journal.hpp"
#include "canawesome/core/Formats.hpp"

#include <stdexcept>
#include <system_error>
#include <vector>

namespace canawesome::core {

namespace {

constexpr const char* kFormat = "canawesome-journal/0";

// The header and every complete line that parses. A line cut off by a crash is dropped, and so is
// anything after it (it cannot be trusted to follow on).
struct Parsed {
    Json header;
    std::vector<Json> changes;
};

Parsed parse(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::invalid_argument("cannot open " + path.string());
    Parsed p;
    std::string line;
    if (!std::getline(in, line)) throw std::invalid_argument(path.string() + " is empty");
    try {
        p.header = Json::parse(line);
    } catch (const Json::exception&) {
        throw std::invalid_argument(path.string() + " has no journal header");
    }
    if (!p.header.is_object() || !isJournalFormat(p.header.value("format", std::string()))) throw std::invalid_argument(path.string() + " is not a " + kFormat + " file");
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        try {
            Json change = Json::parse(line);
            if (!change.is_object() || !change.contains("kind") || !change.contains("name")) break;
            p.changes.push_back(std::move(change));
        } catch (const Json::exception&) {
            break;
        }
    }
    return p;
}

} // namespace

Journal::~Journal()
{
    if (out_.is_open()) out_.close();
}

void Journal::start(const std::filesystem::path& path, const Json& base, const Json& meta)
{
    close(false);
    out_.open(path, std::ios::binary | std::ios::trunc);
    if (!out_) throw std::runtime_error("cannot write the journal " + path.string());
    path_ = path;
    entries_ = 0;
    out_ << Json{{"format", kFormat}, {"meta", meta}, {"project", base}}.dump() << '\n';
    out_.flush();
}

void Journal::resume(const std::filesystem::path& path)
{
    const Summary s = peek(path);
    close(false);
    out_.open(path, std::ios::binary | std::ios::app);
    if (!out_) throw std::runtime_error("cannot write the journal " + path.string());
    path_ = path;
    entries_ = s.entries;
}

void Journal::append(const std::string& kind, const std::string& name, const Json& params)
{
    if (!out_.is_open()) return;
    out_ << Json{{"kind", kind}, {"name", name}, {"params", params}}.dump() << '\n';
    out_.flush();
    ++entries_;
}

void Journal::close(bool remove)
{
    if (out_.is_open()) out_.close();
    if (remove && !path_.empty()) {
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }
    if (remove) path_.clear();
    entries_ = 0;
}

Journal::Summary Journal::peek(const std::filesystem::path& path)
{
    const Parsed p = parse(path);
    return {p.header.value("meta", Json::object()), p.changes.size()};
}

Journal::Replayed Journal::replay(const std::filesystem::path& path, Project& project, CommandBus& bus)
{
    const Parsed p = parse(path);
    if (!p.header.contains("project")) throw std::invalid_argument(path.string() + " has no base project");
    project = Project::fromJson(p.header["project"]); // throws std::invalid_argument
    bus.clearHistory();
    Replayed r;
    r.meta = p.header.value("meta", Json::object());
    for (const Json& c : p.changes) {
        try {
            const std::string kind = c["kind"].get<std::string>();
            if (kind == "execute") {
                bus.execute(c["name"].get<std::string>(), c.value("params", Json::object()));
            } else if (kind == "undo") {
                bus.undo();
            } else if (kind == "redo") {
                bus.redo();
            } else if (kind == "trial") {
                bus.beginTrial();
            } else if (kind == "keep" || kind == "drop") {
                bus.endTrial(kind == "keep");
            } else if (kind == "commit") {
                (void)bus.commitUndos();
            } else {
                break;
            }
            ++r.applied;
        } catch (const std::exception&) {
            break;
        }
    }
    r.skipped = p.changes.size() - r.applied;
    return r;
}

} // namespace canawesome::core
