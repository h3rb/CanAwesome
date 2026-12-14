// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
pragma Singleton
import QtQuick
import QtQuick.Controls
import QtCore

// Look-and-feel preferences shared by every page: whether buttons that suit it show an icon with its label or
// the icon alone (Preferences), and where the icons are (src/app/icons, drawn for CanAwesome).
QtObject {
    id: ui
    property Settings settings: Settings {
        category: "ui"
        property bool iconsOnly: false
        // Read before Qt starts, too: NativeSplash.cpp (Windows) and main.cpp read ui/skipSplash themselves.
        property bool skipSplash: false
        property bool deckTwoLines: false // the control deck always on two lines, not only on a narrow screen
        // The window's size on each tab, kept from one run to the next when asked (Preferences); a project's
        // own Preview size comes first.
        property bool rememberEditorSize: false
        property bool rememberRecordSize: false
        property size editorSize: Qt.size(0, 0)
        property size recordSize: Qt.size(0, 0)
    }
    readonly property bool deckTwoLines: settings.deckTwoLines

    // An audio source's name as a deck button shows it: "Microphone" said as "Mic".
    function shortAudioName(name) {
        return String(name).replace(/\bMicrophone\b/g, "Mic")
    }
    // Whether a microphone is a webcam's own: its name holds a webcam's name, or says webcam or camera.
    function isCameraMic(name, cameras) {
        const n = String(name).toLowerCase()
        if (/web ?cam|camera/.test(n)) return true
        for (let i = 0; cameras && i < cameras.length; ++i) {
            const c = String(cameras[i].label !== undefined ? cameras[i].label : cameras[i]).toLowerCase().replace(/ \(\d+\)$/, "")
            if (c.length > 2 && n.indexOf(c) >= 0) return true
        }
        return false
    }
    function setDeckTwoLines(on) { settings.deckTwoLines = on }
    readonly property bool iconsOnly: settings.iconsOnly
    function setIconsOnly(on) { settings.iconsOnly = on }
    readonly property bool skipSplash: settings.skipSplash
    function setSkipSplash(on) { settings.skipSplash = on; settings.sync() }
    // For a button that suits either: the icon alone, or the icon with its label beside it.
    readonly property int display: iconsOnly ? AbstractButton.IconOnly : AbstractButton.TextBesideIcon
    // Icons are one colour, tinted by icon.color; a "-lit" icon keeps its own colours, shown with icon.color "transparent".
    function icon(name) { return "qrc:/icons/" + name + ".svg" }
    // The icons' colours: the text's, and dimmer on a button that cannot be used now.
    readonly property color iconColor: "#e4e4e7"
    readonly property color iconDisabledColor: "#6b6b73"
    // Play, pause, stop and record keep their own colours, read at a glance on the dark buttons:
    // a green triangle, yellow bars, a red square and a red circle. Dimmed like any icon when unusable.
    readonly property color playColor: "#22c55e"
    readonly property color pauseColor: "#facc15"
    readonly property color stopColor: "#ef4444"
    readonly property color recordColor: "#ef4444"
}
