// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "TeleprompterText.hpp"

#include <catch2/catch_test_macros.hpp>

using canawesome::app::looksLikePrompter;
using canawesome::app::scriptFromMarkdown;

TEST_CASE("a Markdown script reads as plain words", "[app][teleprompter]")
{
    const QString md = QStringLiteral("# Intro\n\nHello **everyone**, welcome to *the* demo.\n\n- First [the menu](https://x.test)\n"
                                      "2. Then `Save`\n> A quote\n\n---\nBye\n");
    CHECK(scriptFromMarkdown(md) == QStringLiteral("Intro\n\nHello everyone, welcome to the demo.\n\nFirst the menu\nThen Save\n"
                                                   "A quote\n\n\nBye\n"));
    CHECK(scriptFromMarkdown(QStringLiteral("  \n# \n")).isEmpty());
    // Multiplication and snake_case stay as they are.
    CHECK(scriptFromMarkdown(QStringLiteral("2 * 3 * 4 and file_name_here")) == QStringLiteral("2 * 3 * 4 and file_name_here\n"));
}

TEST_CASE("a prompter's own screen is told by its names", "[app][teleprompter]")
{
    CHECK(looksLikePrompter(QStringLiteral("Elgato Prompter"), QString(), QString()));
    CHECK(looksLikePrompter(QStringLiteral("\\\\.\\DISPLAY3"), QStringLiteral("Elgato"), QStringLiteral("Prompter XL")));
    CHECK(looksLikePrompter(QString(), QString(), QStringLiteral("TELEPROMPTER 15")));
    CHECK_FALSE(looksLikePrompter(QStringLiteral("DELL U2720Q"), QStringLiteral("Dell Inc."), QStringLiteral("U2720Q")));
}
