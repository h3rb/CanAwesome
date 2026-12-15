// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <string_view>

namespace canawesome::core {

struct BuildInfo {
    std::string_view version;   // SemVer, e.g. "0.1.0" or "0.2.0-beta.1"
    std::string_view channel;   // dev, github, winget, steam, msstore, epic, gog, itch
    std::string_view copyright;
    bool selfUpdate;            // true only where the app may update itself
    // Stamped by every build (cmake/BuildStamp.cmake). Any of them may be empty.
    std::string_view pr;        // the pull request built: "202", or "202+1a2b3c4" for commits after it
    std::string_view commit;    // short commit, e.g. "1a2b3c4"
    std::string_view buildDate; // UTC day, e.g. "2026-12-15"
};

const BuildInfo& buildInfo() noexcept;

// One line for the About dialog and the splash, in UTF-8: "Version 0.1.0 · PR 202 · Built 2026-12-15".
// Leaves out what the build does not know; with no PR, the commit stands in for it.
std::string buildSummary();

} // namespace canawesome::core
