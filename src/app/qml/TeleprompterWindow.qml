// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The virtual teleprompter: the script scrolling past a reading line, in a window of its own that stays on top
// and out of recordings. F11 or the button by its close button makes it full screen on the display it is on
// (a prompter's own screen), and Mirror and Flip on its bar turn the words for a prompter's glass.
//
// Keys (and the remotes and foot pedals that send them): Space or B plays and pauses; Up and Down change the
// speed; Page Up and Page Down jump a screen; Home goes back to the top; Ctrl and + or - change the text size;
// F11 goes full screen and back; Escape leaves full screen, else pauses. The wheel scrolls by hand.
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl
import QtQuick.Layouts
import CanAwesome

Window {
    id: prompter
    objectName: "teleprompterWindow"

    // What to show and how; the Record tab keeps these.
    property string script: ""
    property real speed: 4          // 1 (slow) to 10 (fast); see pxPerSecond
    property int fontSize: 56
    property bool mirror: false     // left to right, for a beam-splitter glass
    property bool flip: false       // upside down, for a glass that reflects from below the lens
    // Full screen on the display it is on. startFullScreen: as it was saved (applied when shown).
    property bool startFullScreen: false
    readonly property bool fullScreen: visibility === Window.FullScreen

    // Where the reading is: the scroll position, and whether it moves on its own.
    property bool playing: false
    readonly property real pxPerSecond: speed * lineHeight * 0.08
    readonly property real lineHeight: fontSize * 1.35
    // The end: the last line has passed the reading line.
    readonly property real maxScroll: Math.max(0, textItem.height)
    readonly property bool atEnd: view.contentY >= maxScroll - 1
    // A rehearsal: how long the read has taken so far, seconds; and the time of the last full read.
    property real elapsed: 0
    property real lastRun: -1
    property bool rehearsing: false
    // Counting down before a rehearsal (or before a recording): the number shown over the script.
    property int count: 0
    // False when the system cannot keep this window out of recordings.
    property bool excluded: true

    signal placeChanged()
    // A setting changed from the window itself (mirror, flip, fullScreen): the page keeps it.
    signal settingChanged(string key, var value)
    signal rehearsalFinished(real seconds)

    title: qsTr("Teleprompter")
    color: "#000000"
    flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
    minimumWidth: 320
    minimumHeight: 180
    width: 900
    height: 420

    onXChanged: placeTimer.restart()
    onYChanged: placeTimer.restart()
    onWidthChanged: placeTimer.restart()
    onHeightChanged: placeTimer.restart()
    Timer { id: placeTimer; interval: 400; onTriggered: if (!prompter.fullScreen && prompter.visibility !== Window.Hidden) { prompter.windowed = Qt.rect(prompter.x, prompter.y, prompter.width, prompter.height); prompter.placeChanged() } }
    // Where it sits when not full screen, kept while it is.
    property rect windowed
    function windowedPlace() { return fullScreen ? windowed : Qt.rect(x, y, width, height) }

    onVisibleChanged: {
        if (visible) {
            excluded = Teleprompter.excludeFromCapture(prompter)
            if (startFullScreen && !fullScreen) {
                windowed = Qt.rect(x, y, width, height)
                Qt.callLater(() => prompter.showFullScreen())
            }
        } else {
            playing = false
        }
    }

    // Full screen on the display the window is on, and back to where it was.
    function toggleFullScreen() {
        const going = !fullScreen
        if (fullScreen) {
            showNormal()
            x = windowed.x
            y = windowed.y
            width = windowed.width
            height = windowed.height
        } else {
            windowed = Qt.rect(x, y, width, height)
            showFullScreen()
        }
        settingChanged("fullScreen", going)
    }
    function setMirror(on) { settingChanged("mirror", on) }
    function setFlip(on) { settingChanged("flip", on) }

    function top() { view.contentY = 0; elapsed = 0 }
    function play() { if (!atEnd) playing = true }
    function pause() { playing = false }
    function toggle() { if (playing) pause(); else play() }
    function faster() { speed = Math.min(10, Math.round((speed + 0.5) * 2) / 2) }
    function slower() { speed = Math.max(1, Math.round((speed - 0.5) * 2) / 2) }
    function page(by) { view.contentY = Math.max(0, Math.min(maxScroll, view.contentY + by * view.height * 0.8)) }
    function bigger() { fontSize = Math.min(160, fontSize + 4) }
    function smaller() { fontSize = Math.max(20, fontSize - 4) }

    // A practice read: from the top, after a count of `seconds` (0: none), timed.
    function rehearse(seconds) {
        show()
        raise()
        requestActivate()
        top()
        rehearsing = true
        count = Math.max(0, seconds)
        if (count > 0) countTimer.start()
        else play()
    }
    function stopRehearsal() {
        countTimer.stop()
        count = 0
        rehearsing = false
        pause()
    }
    // The number of a count running elsewhere (the recording's), shown over the script; 0 hides it.
    function showCount(n) { count = n }

    Timer {
        id: countTimer
        interval: 1000
        repeat: true
        onTriggered: {
            prompter.count -= 1
            if (prompter.count > 0) return
            stop()
            prompter.play()
        }
    }

    // Moves the script up by the speed, each frame.
    FrameAnimation {
        running: prompter.playing && prompter.visible
        onTriggered: {
            view.contentY = Math.min(prompter.maxScroll, view.contentY + prompter.pxPerSecond * frameTime)
            if (prompter.rehearsing) prompter.elapsed += frameTime
            if (prompter.atEnd) {
                prompter.playing = false
                if (prompter.rehearsing) {
                    prompter.rehearsing = false
                    prompter.lastRun = prompter.elapsed
                    prompter.rehearsalFinished(prompter.elapsed)
                }
            }
        }
    }

    Item {
        id: stage
        anchors.fill: parent
        focus: true
        Keys.onPressed: event => {
            const ctrl = (event.modifiers & Qt.ControlModifier) !== 0
            if (event.key === Qt.Key_Space || event.key === Qt.Key_B || event.key === Qt.Key_MediaPlay || event.key === Qt.Key_MediaTogglePlayPause) prompter.toggle()
            else if (event.key === Qt.Key_F11) prompter.toggleFullScreen()
            else if (event.key === Qt.Key_Escape) { if (prompter.fullScreen) prompter.toggleFullScreen(); else prompter.pause() }
            else if (event.key === Qt.Key_Up) prompter.faster()
            else if (event.key === Qt.Key_Down) prompter.slower()
            else if (event.key === Qt.Key_PageDown || event.key === Qt.Key_Right) prompter.page(1)
            else if (event.key === Qt.Key_PageUp || event.key === Qt.Key_Left) prompter.page(-1)
            else if (event.key === Qt.Key_Home) prompter.top()
            else if (ctrl && (event.key === Qt.Key_Plus || event.key === Qt.Key_Equal)) prompter.bigger()
            else if (ctrl && event.key === Qt.Key_Minus) prompter.smaller()
            else return
            event.accepted = true
        }

        // The script, mirrored or flipped for the glass as asked.
        Flickable {
            id: view
            anchors.fill: parent
            anchors.leftMargin: Math.max(24, parent.width * 0.08)
            anchors.rightMargin: anchors.leftMargin
            contentHeight: textItem.height + height
            contentWidth: width
            interactive: !prompter.playing
            boundsBehavior: Flickable.StopAtBounds
            clip: true
            transform: Scale {
                origin.x: view.width / 2
                origin.y: view.height / 2
                xScale: prompter.mirror ? -1 : 1
                yScale: prompter.flip ? -1 : 1
            }
            Text {
                id: textItem
                // Starts at the reading line, so the first words are read from there.
                y: view.height * 0.33
                width: view.width
                text: prompter.script !== "" ? prompter.script : qsTr("Load a script on the Record tab, under Teleprompter.")
                color: prompter.script !== "" ? "#ffffff" : "#71717a"
                font.pixelSize: prompter.fontSize
                lineHeight: 1.35
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                textFormat: Text.PlainText
            }
            WheelHandler {
                onWheel: event => {
                    view.contentY = Math.max(0, Math.min(prompter.maxScroll, view.contentY - event.angleDelta.y / 120 * prompter.lineHeight))
                }
            }
        }

        // The reading line: read what passes between the marks.
        Rectangle {
            y: parent.height * 0.33 - 6
            width: parent.width
            height: prompter.lineHeight + 12
            color: "#14ffffff"
            Canvas {
                width: 14; height: 20
                anchors.verticalCenter: parent.verticalCenter
                x: 6
                onPaint: { const c = getContext("2d"); c.fillStyle = "#ef4444"; c.beginPath(); c.moveTo(0, 0); c.lineTo(14, 10); c.lineTo(0, 20); c.fill() }
            }
            Canvas {
                width: 14; height: 20
                anchors.verticalCenter: parent.verticalCenter
                anchors.right: parent.right
                anchors.rightMargin: 6
                onPaint: { const c = getContext("2d"); c.fillStyle = "#ef4444"; c.beginPath(); c.moveTo(14, 0); c.lineTo(0, 10); c.lineTo(14, 20); c.fill() }
            }
        }

        // The count before a rehearsal or a recording.
        Label {
            anchors.centerIn: parent
            visible: prompter.count > 0
            text: prompter.count
            color: "#ff6b6b"
            font.pixelSize: Math.min(parent.height * 0.5, 200)
            font.bold: true
        }

        // Drag the window anywhere by its script; grips in the corners resize it.
        DragHandler {
            target: null
            enabled: !prompter.fullScreen
            onActiveChanged: if (active) prompter.startSystemMove()
        }
        Repeater {
            model: [{ edges: Qt.TopEdge | Qt.LeftEdge, l: true, t: true }, { edges: Qt.TopEdge | Qt.RightEdge, l: false, t: true },
                    { edges: Qt.BottomEdge | Qt.LeftEdge, l: true, t: false }, { edges: Qt.BottomEdge | Qt.RightEdge, l: false, t: false }]
            Item {
                required property var modelData
                visible: !prompter.fullScreen
                width: 16; height: 16
                x: modelData.l ? 0 : stage.width - width
                y: modelData.t ? 0 : stage.height - height
                HoverHandler { cursorShape: modelData.l === modelData.t ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor }
                DragHandler {
                    target: null
                    onActiveChanged: if (active) prompter.startSystemResize(modelData.edges)
                }
            }
        }

        // The controls, when the pointer is over the window.
        HoverHandler { id: hover }
        Rectangle {
            id: bar
            objectName: "teleprompterBar"
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 10
            width: barRow.implicitWidth + 20
            height: barRow.implicitHeight + 10
            radius: 8
            color: "#e618181b"
            border.color: "#3f3f46"
            opacity: hover.hovered || !prompter.playing ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: 150 } }
            RowLayout {
                id: barRow
                anchors.centerIn: parent
                spacing: 6
                ToolButton {
                    icon.source: Ui.icon(prompter.playing ? "pause" : "play")
                    icon.color: Ui.iconColor
                    onClicked: prompter.toggle()
                    ToolTip.visible: hovered; ToolTip.text: prompter.playing ? qsTr("Pause (Space)") : qsTr("Scroll (Space)")
                }
                ToolButton {
                    icon.source: Ui.icon("frame-back")
                    icon.color: Ui.iconColor
                    onClicked: prompter.top()
                    ToolTip.visible: hovered; ToolTip.text: qsTr("Back to the top (Home)")
                }
                Label { text: qsTr("Speed"); color: "#a1a1aa" }
                Slider {
                    from: 1; to: 10; stepSize: 0.5
                    value: prompter.speed
                    implicitWidth: 120
                    onMoved: prompter.speed = value
                    ToolTip.visible: hovered; ToolTip.text: qsTr("How fast the script scrolls (Up and Down keys)")
                }
                Label { text: prompter.speed.toFixed(1); color: "#e4e4e7"; Layout.minimumWidth: 26 }
                ToolButton { text: "A−"; onClicked: prompter.smaller(); ToolTip.visible: hovered; ToolTip.text: qsTr("Smaller text (Ctrl+−)") }
                ToolButton { text: "A+"; onClicked: prompter.bigger(); ToolTip.visible: hovered; ToolTip.text: qsTr("Bigger text (Ctrl++)") }
                Label {
                    color: "#a1a1aa"
                    text: prompter.rehearsing ? qsTr("Rehearsal %1").arg(prompter.clock(prompter.elapsed))
                        : prompter.lastRun >= 0 ? qsTr("Last read %1").arg(prompter.clock(prompter.lastRun))
                        : qsTr("About %1 left").arg(prompter.clock((prompter.maxScroll - view.contentY) / Math.max(1, prompter.pxPerSecond)))
                }
                ToolButton {
                    objectName: "prompterMirror"
                    text: qsTr("Mirror")
                    checkable: true
                    checked: prompter.mirror
                    onToggled: prompter.setMirror(checked)
                    ToolTip.visible: hovered; ToolTip.text: qsTr("Left to right, so the words read the right way round in a prompter's glass")
                }
                ToolButton {
                    objectName: "prompterFlip"
                    text: qsTr("Flip")
                    checkable: true
                    checked: prompter.flip
                    onToggled: prompter.setFlip(checked)
                    ToolTip.visible: hovered; ToolTip.text: qsTr("Upside down, for a glass that reflects a screen lying below it")
                }
            }
        }

        // Full screen and close, in the top right corner when the pointer is over the window.
        Row {
            id: corner
            objectName: "teleprompterCorner"
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.margins: 6
            spacing: 2
            opacity: hover.hovered || !prompter.playing ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: 150 } }
            ToolButton {
                objectName: "prompterFullScreen"
                icon.source: Ui.icon(prompter.fullScreen ? "fullscreen-exit" : "fullscreen")
                icon.color: Ui.iconColor
                onClicked: prompter.toggleFullScreen()
                background: Rectangle { radius: 4; color: parent.hovered ? "#3f3f46" : "#cc18181b" }
                ToolTip.visible: hovered
                ToolTip.text: prompter.fullScreen ? qsTr("Back to a window (F11)") : qsTr("Full screen on this display (F11)")
            }
            ToolButton {
                objectName: "prompterClose"
                icon.source: Ui.icon("close")
                icon.color: Ui.iconColor
                onClicked: { prompter.stopRehearsal(); if (prompter.fullScreen) prompter.showNormal(); prompter.hide() }
                background: Rectangle { radius: 4; color: parent.hovered ? "#b91c1c" : "#cc18181b" }
                ToolTip.visible: hovered; ToolTip.text: qsTr("Hide the teleprompter")
            }
        }

        Label {
            anchors.top: corner.bottom
            anchors.right: parent.right
            anchors.margins: 8
            visible: !prompter.excluded && hover.hovered
            text: qsTr("This system cannot keep the teleprompter out of recordings")
            color: "#ffb35c"
        }
    }

    function clock(seconds) {
        const s = Math.max(0, Math.round(seconds))
        return Math.floor(s / 60) + ":" + String(s % 60).padStart(2, "0")
    }
}
