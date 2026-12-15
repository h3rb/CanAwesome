// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

class QQuickWindow;

namespace canawesome::app {

// Smoke test for linked clips (canawesome --links-test FOLDER recording.mkv other.mp4): a recording with a
// speakers track comes in linked to it; the timeline is scrolled and zoomed, the linked clips dragged, media
// and modifiers dragged onto the timeline and the picture, and after each step every clip must be where the
// project says, on screen too (none left drawn somewhere else). Then the link graphic, the Media list keeping
// the take together, pins on the timeline and the canvas, and Fit / Stretch / Original size on the canvas.
// Prints each step, saves pictures of the window in FOLDER and exits with 0 when every step did what it should.
void startLinksTest(QQuickWindow* window, const QString& grabFolder);

} // namespace canawesome::app
