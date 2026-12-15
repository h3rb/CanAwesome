// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/core/BuildInfo.hpp"

#include "canawesome/core/BuildInfo.h"
#include "canawesome/core/BuildStamp.h"

namespace canawesome::core {

const BuildInfo& buildInfo() noexcept
{
    static constexpr BuildInfo info{
        CANAWESOME_VERSION,
        CANAWESOME_CHANNEL,
        CANAWESOME_COPYRIGHT,
        CANAWESOME_SELF_UPDATE != 0,
        CANAWESOME_BUILD_PR,
        CANAWESOME_BUILD_COMMIT,
        CANAWESOME_BUILD_DATE,
    };
    return info;
}

std::string buildSummary()
{
    const BuildInfo& info = buildInfo();
    constexpr std::string_view dot = " \xC2\xB7 "; // a middle dot
    std::string line = "Version ";
    line += info.version;
    if (!info.pr.empty()) {
        line += dot;
        line += "PR ";
        line += info.pr;
    } else if (!info.commit.empty()) {
        line += dot;
        line += "Commit ";
        line += info.commit;
    }
    if (!info.buildDate.empty()) {
        line += dot;
        line += "Built ";
        line += info.buildDate;
    }
    return line;
}

} // namespace canawesome::core
