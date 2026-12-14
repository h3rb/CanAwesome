// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The control deck: a small window that stands in for the main one while recording. It shows every source
// being recorded, each switched off or on again with one click, and either Record/Pause and Stop and edit, or
// in instant replay the clapperboard that saves the last stretch. Drag it anywhere; it stays on top and out
// of the recording.
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl
import QtQuick.Layouts
import QtQuick.Window
import QtCore
import CanAwesome

Window {
    id: deck
    objectName: "controlDeck"
    title: qsTr("CanAwesome control deck")
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
    color: "transparent"
    // Its own top-level window: one owned by the main window would hide when that is minimized.
    transientParent: null
    width: body.implicitWidth
    height: body.implicitHeight

    required property RecorderController recorder
    // How the screen source is named on its button: the display, the window or the region recorded.
    property string screenLabel: qsTr("Screen")
    // The replay hotkey could be held, so it can fire from any app.
    property bool replayHotkeyReady: false

    // Two lines when one would not fit across the screen the deck is on.
    readonly property real oneLineWidth: clockGroup.implicitWidth + sourcesGroup.implicitWidth + controlsGroup.implicitWidth + 2 * 8 + 16
    // The room across the screen the deck is on (a test can set it to try a small screen).
    property real roomAcross: Screen.desktopAvailableWidth
    readonly property bool twoLines: Ui.deckTwoLines || oneLineWidth > roomAcross - 32

    signal stopAndEditRequested()
    signal stopRequested()
    signal showMainRequested()

    // Where it was left last time; the top middle of the main screen at first.
    Settings {
        id: place
        category: "controlDeck"
        property int x: -1
        property int y: -1
    }

    function placeOnScreen() {
        const free = Qt.application.screens
        let inside = false
        for (let i = 0; i < free.length; ++i) {
            const g = free[i]
            if (place.x >= g.virtualX && place.y >= g.virtualY && place.x < g.virtualX + g.width - 40 && place.y < g.virtualY + g.height - 20)
                inside = true
        }
        if (place.x >= 0 && inside) {
            deck.x = place.x
            deck.y = place.y
        } else {
            const p = Qt.application.screens.length > 0 ? Qt.application.screens[0] : null
            deck.x = p ? p.virtualX + (p.width - deck.width) / 2 : 100
            deck.y = p ? p.virtualY + 24 : 24
        }
    }

    onVisibleChanged: {
        if (!visible) return
        placeOnScreen()
        ScreenMarks.place(deck, null) // keeps it out of the recording
    }
    onXChanged: if (visible) place.x = x
    onYChanged: if (visible) place.y = y

    function clock(seconds) {
        const s = Math.max(0, Math.floor(seconds))
        const h = Math.floor(s / 3600), m = Math.floor(s / 60) % 60
        return (h > 0 ? h + ":" : "") + String(m).padStart(2, "0") + ":" + String(s % 60).padStart(2, "0")
    }

    // Seconds since the last replay was saved, ticking while the deck shows.
    property real now: Date.now()
    Timer { interval: 1000; repeat: true; running: deck.visible && deck.recorder.replay; onTriggered: deck.now = Date.now() }
    // Seconds until Delay next lets the clapperboard save again; 0 when it can.
    readonly property int replayWait: deck.recorder.replay ? Math.max(0, Math.ceil((deck.recorder.replayReadyAt - deck.now) / 1000)) : 0
    Connections {
        target: deck.recorder
        function onReplaySavingChanged() { deck.now = Date.now() }
    }
    readonly property real sinceSave: deck.recorder.lastReplayAt > 0 ? Math.max(0, (deck.now - deck.recorder.lastReplayAt) / 1000) : -1

    function ago(seconds) {
        if (seconds < 60) return qsTr("%1 s ago").arg(Math.floor(seconds))
        if (seconds < 3600) return qsTr("%1 min %2 s ago").arg(Math.floor(seconds / 60)).arg(Math.floor(seconds % 60))
        return qsTr("%1 h %2 min ago").arg(Math.floor(seconds / 3600)).arg(Math.floor(seconds / 60) % 60)
    }

    function triggerName(t) {
        return t === "stop" ? qsTr("on Stop") : t === "hotkey" ? qsTr("by Ctrl+Shift+F9") : t === "command" ? qsTr("by an agent or script")
             : t === "deck" ? qsTr("from this deck") : qsTr("by the Save Replay button")
    }

    function kindIcon(kind) {
        return kind === "screen" ? "monitor" : kind === "webcam" ? "webcam" : kind === "system" ? "sound-on" : "mic"
    }

    Rectangle {
        id: body
        anchors.fill: parent
        implicitWidth: row.implicitWidth + 16
        implicitHeight: row.implicitHeight + 16
        radius: 10
        color: "#f01c1c20"
        border.color: deck.recorder.paused ? "#f5b942" : deck.recorder.recording ? "#7a2a2a" : "#3f3f46"
        border.width: 1

        // Drag from anywhere that is not a button.
        DragHandler {
            target: null
            onActiveChanged: if (active) deck.startSystemMove()
        }

        // One line when the screen is wide enough; otherwise the source buttons go on a second line under
        // the clock and the controls.
        GridLayout {
            id: row
            anchors.centerIn: parent
            columns: 3
            columnSpacing: 8
            rowSpacing: 8

            RowLayout {
                id: clockGroup
                Layout.row: 0
                Layout.column: 0
                Layout.fillHeight: true
                spacing: 8
                // The grip, and the clock.
                Column {
                    spacing: 3
                    Layout.alignment: Qt.AlignVCenter
                    Repeater {
                        model: 3
                        Row {
                            spacing: 3
                            Repeater { model: 2; Rectangle { width: 3; height: 3; radius: 1.5; color: "#71717a" } }
                        }
                    }
                }
                ColumnLayout {
                    spacing: 0
                    Layout.minimumWidth: 74
                    RowLayout {
                        spacing: 6
                        Rectangle {
                            width: 10; height: 10; radius: 5
                            color: deck.recorder.paused ? "#f5b942" : deck.recorder.replay ? "#60a5fa" : "#ef4444"
                            SequentialAnimation on opacity {
                                running: deck.recorder.recording && !deck.recorder.paused
                                loops: Animation.Infinite
                                NumberAnimation { to: 0.25; duration: 600 }
                                NumberAnimation { to: 1; duration: 600 }
                            }
                        }
                        Label {
                            objectName: "deckClock"
                            text: deck.clock(deck.recorder.seconds)
                            font.pixelSize: 18
                            font.family: "monospace"
                            color: deck.recorder.paused ? "#f5b942" : "#f4f4f5"
                        }
                    }
                    Label {
                        text: deck.recorder.saving ? qsTr("Saving…") : deck.recorder.paused ? qsTr("Paused")
                            : deck.recorder.replay ? qsTr("Instant replay") : qsTr("Recording")
                        font.pixelSize: 11
                        color: "#a1a1aa"
                    }
                }
                Rectangle { opacity: deck.twoLines ? 0 : 1; width: 1; Layout.fillHeight: true; Layout.topMargin: 4; Layout.bottomMargin: 4; color: "#3f3f46" }
            }

            RowLayout {
                id: sourcesGroup
                Layout.row: deck.twoLines ? 1 : 0
                Layout.column: deck.twoLines ? 0 : 1
                Layout.columnSpan: deck.twoLines ? 2 : 1
                Layout.alignment: deck.twoLines ? Qt.AlignHCenter : Qt.AlignVCenter
                Layout.fillHeight: true
                spacing: 8
                // One button for each source being recorded: lit when it records, struck through when off.
                Repeater {
                    id: sources
                    // By count, so the buttons stay put while the status ticks.
                    model: deck.recorder.tracks.length
                    delegate: AbstractButton {
                        id: source
                        required property int index
                        readonly property var modelData: deck.recorder.tracks[index] ?? ({})
                        objectName: "deckSource_" + index
                        readonly property bool on: modelData.on !== false
                        readonly property string name: modelData.kind === "screen" ? deck.screenLabel
                                                      : modelData.kind === "system" ? qsTr("Computer audio") : modelData.title
                        enabled: deck.recorder.recording && !deck.recorder.saving
                        readonly property bool audio: modelData.kind === "mic" || modelData.kind === "system"
                        implicitWidth: Math.min(150, Math.max(audio ? 120 : 72, label.implicitWidth + 16))
                        implicitHeight: audio ? 72 : 52
                        hoverEnabled: true
                        ToolTip.visible: hovered
                        ToolTip.delay: 400
                        ToolTip.text: (on ? qsTr("%1 is recording. Click to switch it off") : qsTr("%1 is off. Click to switch it on again")).arg(name)
                                      + "\n" + (modelData.kind === "screen" || modelData.kind === "webcam"
                                                ? qsTr("Off, it records black, so the track keeps time")
                                                : qsTr("Off, it records silence, so the track keeps time"))
                        Accessible.name: name
                        Accessible.checkable: true
                        Accessible.checked: on
                        onClicked: deck.recorder.setTrackOn(index, !on)

                        background: Rectangle {
                            radius: 7
                            color: !source.on ? (source.hovered ? "#2a2a30" : "#202024")
                                              : source.hovered ? "#1f4f3a" : "#173d2d"
                            border.color: source.on ? "#2f8f62" : "#3f3f46"
                            // A webcam's own microphone: a small camera in the top right corner.
                            IconLabel {
                                visible: source.modelData.kind === "mic" && Ui.isCameraMic(source.modelData.title, deck.recorder.cameras)
                                anchors.top: parent.top
                                anchors.right: parent.right
                                anchors.margins: 4
                                icon.source: Ui.icon("camera")
                                icon.color: source.on ? "#86efac" : "#71717a"
                                icon.width: 12
                                icon.height: 12
                                display: AbstractButton.IconOnly
                            }
                        }
                        contentItem: ColumnLayout {
                            spacing: 2
                            Item {
                                Layout.alignment: Qt.AlignHCenter
                                implicitWidth: 22; implicitHeight: 22
                                IconLabel {
                                    anchors.centerIn: parent
                                    icon.source: Ui.icon(deck.kindIcon(source.modelData.kind))
                                    icon.color: source.on ? "#86efac" : "#71717a"
                                    icon.width: 22
                                    icon.height: 22
                                    display: AbstractButton.IconOnly
                                }
                                // Struck through while off.
                                Rectangle {
                                    visible: !source.on
                                    anchors.centerIn: parent
                                    width: 28; height: 2; radius: 1
                                    rotation: -40
                                    color: "#ef4444"
                                }
                            }
                            Label {
                                id: label
                                Layout.alignment: Qt.AlignHCenter
                                Layout.maximumWidth: 134
                                text: source.modelData.kind === "mic" ? Ui.shortAudioName(source.name) : source.name
                                // Cut in the middle, so the start and end of a long name both show.
                                elide: Text.ElideMiddle
                                font.pixelSize: 11
                                color: source.on ? "#e4e4e7" : "#71717a"
                            }
                            // Its volume, from silent to twice as loud; the middle is as captured.
                            Slider {
                                id: volume
                                objectName: "deckVolume_" + source.index
                                visible: source.audio
                                Layout.fillWidth: true
                                Layout.preferredHeight: 18
                                Layout.leftMargin: 8
                                Layout.rightMargin: 8
                                Layout.bottomMargin: 6
                                from: 0
                                to: 2
                                stepSize: 0.05
                                value: source.modelData.volume ?? 1
                                enabled: source.on && source.enabled
                                onMoved: deck.recorder.setTrackVolume(source.index, value)
                                background: Rectangle {
                                    x: volume.leftPadding
                                    y: volume.topPadding + volume.availableHeight / 2 - height / 2
                                    width: volume.availableWidth
                                    height: 4
                                    radius: 2
                                    color: "#3f3f46"
                                    Rectangle {
                                        width: volume.visualPosition * parent.width
                                        height: parent.height
                                        radius: 2
                                        color: volume.value > 1.001 ? "#f5b942" : "#4ade80"
                                    }
                                    // As captured.
                                    Rectangle { x: parent.width / 2 - 1; y: -2; width: 2; height: 8; color: "#71717a" }
                                }
                                handle: Rectangle {
                                    x: volume.leftPadding + volume.visualPosition * (volume.availableWidth - width)
                                    y: volume.topPadding + volume.availableHeight / 2 - height / 2
                                    width: 12
                                    height: 12
                                    radius: 6
                                    color: volume.pressed ? "#ffffff" : "#e4e4e7"
                                }
                                ToolTip.visible: hovered || pressed
                                ToolTip.delay: 300
                                ToolTip.text: qsTr("%1 volume: %2 %. Double-click to set it back to 100 %").arg(source.name).arg(Math.round(value * 100))
                                Accessible.name: qsTr("%1 volume").arg(source.name)
                                TapHandler {
                                    onDoubleTapped: { volume.value = 1; deck.recorder.setTrackVolume(source.index, 1) }
                                }
                            }
                        }
                    }
                }
                Rectangle { opacity: deck.twoLines ? 0 : 1; width: 1; Layout.fillHeight: true; Layout.topMargin: 4; Layout.bottomMargin: 4; color: "#3f3f46" }
            }

            RowLayout {
                id: controlsGroup
                Layout.row: 0
                Layout.column: deck.twoLines ? 1 : 2
                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                spacing: 8
                // Recording: Record/Pause, and Stop and edit.
                DeckButton {
                    objectName: "deckPause"
                    visible: !deck.recorder.replay
                    iconName: deck.recorder.paused ? "record" : "pause"
                    iconTint: deck.recorder.paused ? "#ef4444" : "#e4e4e7"
                    text: deck.recorder.paused ? qsTr("Record") : qsTr("Pause")
                    enabled: deck.recorder.recording && !deck.recorder.saving
                    tip: deck.recorder.paused ? qsTr("Go on recording") : qsTr("Hold the recording still; the file plays straight through the pause")
                    onClicked: deck.recorder.paused ? deck.recorder.resume() : deck.recorder.pause()
                }
                DeckButton {
                    objectName: "deckStopEdit"
                    visible: !deck.recorder.replay
                    iconName: "stop-edit"
                    iconTint: "#ef4444"
                    text: qsTr("Stop and edit")
                    enabled: deck.recorder.recording && !deck.recorder.saving
                    tip: qsTr("Stop recording and open it on the Preview tab to edit")
                    onClicked: deck.stopAndEditRequested()
                }

                // Instant replay: the clapperboard, when the last one was saved, and what can save one.
                DeckButton {
                    objectName: "deckSaveReplay"
                    visible: deck.recorder.replay
                    iconName: "clapperboard"
                    iconTint: "#60a5fa"
                    text: deck.recorder.savingReplay ? qsTr("Saving…") : deck.replayWait > 0 ? qsTr("Next in %1 s").arg(deck.replayWait) : qsTr("Save Replay")
                    enabled: deck.recorder.replay && !deck.recorder.savingReplay && !deck.recorder.saving && deck.replayWait === 0
                    tip: qsTr("Save the last %1 s as a recording of its own and put it on the timeline. Recording goes on").arg(Math.round(deck.recorder.replayLength))
                    onClicked: deck.recorder.saveReplay("deck")
                }
                ColumnLayout {
                    visible: deck.recorder.replay
                    spacing: 2
                    Layout.minimumWidth: 190
                    Label {
                        objectName: "deckLastSave"
                        text: deck.recorder.savingReplay ? qsTr("Saving the replay…")
                            : deck.sinceSave < 0 ? qsTr("Nothing saved yet")
                            : qsTr("Saved %1").arg(deck.ago(deck.sinceSave))
                        font.pixelSize: 12
                        color: deck.sinceSave >= 0 && deck.sinceSave < 5 ? "#86efac" : "#e4e4e7"
                    }
                    Label {
                        text: deck.sinceSave < 0 ? qsTr("Keeping %1 of %2 s").arg(Math.floor(Math.min(deck.recorder.seconds, deck.recorder.replayLength))).arg(Math.round(deck.recorder.replayLength))
                            : qsTr("%1 · %2 saved").arg(deck.triggerName(deck.recorder.lastReplayTrigger)).arg(deck.recorder.replaysSaved)
                        font.pixelSize: 11
                        color: "#a1a1aa"
                    }
                    // What can save a replay: lit while it is ready, flashing when it was what saved the last one.
                    RowLayout {
                        spacing: 4
                        Repeater {
                            model: [
                                { key: "deck", text: qsTr("Click"), ready: true,
                                  tip: qsTr("The clapperboard on this deck, or Save Replay on the Record tab") },
                                { key: "hotkey", text: "Ctrl+Shift+F9", ready: deck.replayHotkeyReady,
                                  tip: deck.replayHotkeyReady ? qsTr("Ctrl+Shift+F9 saves the replay from any app")
                                                              : qsTr("Another app holds Ctrl+Shift+F9, so it works only while CanAwesome has focus") },
                                { key: "command", text: qsTr("Agent"), ready: true,
                                  tip: qsTr("An agent or script can save it with the record.save-replay command") }
                            ]
                            delegate: Rectangle {
                                required property var modelData
                                readonly property bool last: deck.recorder.lastReplayTrigger === modelData.key
                                                             || (modelData.key === "deck" && deck.recorder.lastReplayTrigger === "button")
                                readonly property bool fresh: last && deck.sinceSave >= 0 && deck.sinceSave < 5
                                implicitWidth: chip.implicitWidth + 12
                                implicitHeight: 18
                                radius: 9
                                color: fresh ? "#166534" : "transparent"
                                border.color: modelData.ready ? (last ? "#4ade80" : "#52525b") : "#3f3f46"
                                Label {
                                    id: chip
                                    anchors.centerIn: parent
                                    text: (parent.modelData.ready ? "● " : "○ ") + parent.modelData.text
                                    font.pixelSize: 10
                                    color: parent.modelData.ready ? (parent.last ? "#bbf7d0" : "#d4d4d8") : "#71717a"
                                }
                                HoverHandler { id: chipHover }
                                ToolTip.visible: chipHover.hovered
                                ToolTip.text: modelData.tip
                            }
                        }
                        Label {
                            text: "?"
                            font.pixelSize: 11
                            color: "#71717a"
                            HoverHandler { id: autoHover }
                            ToolTip.visible: autoHover.hovered
                            ToolTip.text: qsTr("Nothing saves a replay by itself yet: one of these has to. Saving on its own when something good happens (a goal, a kill, a big moment) is still to come.")
                        }
                    }
                }
                DeckButton {
                    objectName: "deckStop"
                    visible: deck.recorder.replay
                    iconName: "stop"
                    iconTint: "#ef4444"
                    text: qsTr("Stop")
                    enabled: deck.recorder.recording && !deck.recorder.saving
                    tip: qsTr("Stop keeping the replay. If none was saved yet, the last stretch is kept as one; the rest is gone")
                    onClicked: deck.stopRequested()
                }

                // Back to the full window.
                ToolButton {
                    objectName: "deckShowMain"
                    icon.source: Ui.icon("show-window")
                    icon.color: Ui.iconColor
                    implicitWidth: 30
                    implicitHeight: 30
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Show the CanAwesome window")
                    onClicked: deck.showMainRequested()
                }
            }
        }
    }

    component DeckButton: AbstractButton {
        id: button
        property string iconName
        property color iconTint: Ui.iconColor
        property string tip
        implicitWidth: Math.max(64, caption.implicitWidth + 16)
        implicitHeight: 52
        hoverEnabled: true
        ToolTip.visible: hovered
        ToolTip.delay: 400
        ToolTip.text: tip
        Accessible.name: text
        background: Rectangle {
            radius: 7
            color: !button.enabled ? "#1c1c20" : button.pressed ? "#3f3f46" : button.hovered ? "#323238" : "#27272a"
            border.color: "#3f3f46"
        }
        contentItem: ColumnLayout {
            spacing: 2
            IconLabel {
                Layout.alignment: Qt.AlignHCenter
                icon.source: Ui.icon(button.iconName)
                icon.color: button.enabled ? button.iconTint : Ui.iconDisabledColor
                icon.width: 22
                icon.height: 22
                display: AbstractButton.IconOnly
            }
            Label {
                id: caption
                Layout.alignment: Qt.AlignHCenter
                text: button.text
                font.pixelSize: 11
                color: button.enabled ? "#e4e4e7" : "#71717a"
            }
        }
    }
}
