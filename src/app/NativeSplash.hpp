// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The startup splash on Windows, drawn with plain Win32 and WIC so it can go up as the first thing main() does,
// before Qt sets anything up. It runs on its own thread, so it keeps painting while the main thread is busy
// loading. Under the picture it names each library as Windows loads it and shows a progress bar.
//
// Uses no Qt, so call it before QApplication exists. Every function is safe to call when start() was never
// called or failed.
namespace canawesome::app::splash {

// True when the command line is a plain start (files, --hw and --agent at most): the only start that shows a
// splash. Tests, benches, grabs, exports, --help and --version do not.
bool isPlainStart(int argc, char* argv[]);

// True when Preferences says to skip the splash (ui/skipSplash). Reads the setting where QSettings keeps it,
// without Qt: data\settings\CanAwesome\CanAwesome.ini in a portable copy, else the registry.
bool skippedInPreferences();

// Puts the splash up on its own thread and returns at once.
void start();

// The line under the picture when no library is loading, and the share of the bar to fill: the bar moves
// from `from` towards `to` (0 to 100) as libraries load.
void stage(const wchar_t* text, int from, int to);

// Takes the splash down and waits for its thread.
void finish();

} // namespace canawesome::app::splash
