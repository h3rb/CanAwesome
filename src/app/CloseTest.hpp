// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

class QQuickWindow;

namespace canawesome::app {

// Smoke test (canawesome --close-test <which>): shows one of the windows that stand apart from the main one
// (outline, dimmer, deck, lamp, prompter or audio), closes the main window, and exits with 0 when that ended
// the app. deck records the main display for a moment into a temporary folder, and prints the file.
void startCloseTest(QQuickWindow* window, const QString& which);

} // namespace canawesome::app
