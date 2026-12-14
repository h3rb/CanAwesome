// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The teleprompter's text helpers, apart from the window code so tests need only Qt Core.
#pragma once

#include <QString>

namespace canawesome::app {

// A Markdown script as it is read aloud: heading, list and quote marks, emphasis and link targets taken out,
// rules turned into blank lines. Empty when nothing is left to read.
QString scriptFromMarkdown(const QString& text);

// Whether a display's names look like a prompter's own screen (the Elgato Prompter and Prompter XL are USB
// screens Windows lists as monitors). Glass prompters over an ordinary monitor, tablet or phone cannot be told.
bool looksLikePrompter(const QString& name, const QString& manufacturer, const QString& model);

} // namespace canawesome::app
