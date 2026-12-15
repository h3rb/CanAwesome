// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

class QQuickWindow;

namespace canawesome::app {

// Smoke test for the audio editor (canawesome --audio-test <folder>): opens its window, makes a click track,
// finds its beats, selects, cuts and undoes, runs effects, zooms, saves to the project's media and checks the
// file reached the Media palette. Saves pictures of the window in <folder> and exits with 0 when every step
// did what it should. Media files go to a temporary folder; the Record tab's folder setting is put back.
void startAudioTest(QQuickWindow* window, const QString& folder);

} // namespace canawesome::app
