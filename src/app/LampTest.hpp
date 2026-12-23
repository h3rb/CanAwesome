// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

class QQuickWindow;

namespace canawesome::app {

// Smoke test for the face lamp (canawesome --lamp-test <folder>): prints each step, saves pictures of the lamp
// in the folder, and exits with 0 when every step did what it should. It records the main display for a moment.
void startLampTest(QQuickWindow* window, const QString& folder);

} // namespace canawesome::app
