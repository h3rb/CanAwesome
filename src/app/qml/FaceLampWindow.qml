// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The face lamp: a window of plain light (or a looping video) that lights the person at the webcam. It keeps
// where it is, its size, whether it is full screen, its light and its shape from one run to the next, and
// stays out of recordings.
//
// Dragging over the light changes its colour as the right-click menu says. F11 goes full screen and back;
// Escape leaves full screen. The buttons at the top right show when the pointer is over the window; full
// screen, when it is at the top right, or when the top of the screen is touched.
import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import CanAwesome

Window {
    id: lamp
    objectName: "faceLampWindow"

    // The light: hue, saturation and intensity, each 0 to 1. Kept apart from the colour, which forgets the hue
    // of white and of black.
    property real hue: defaults.hue
    property real saturation: defaults.saturation
    property real intensity: defaults.intensity
    readonly property color light: Qt.hsva(hue, saturation, intensity, 1)
    property string shape: "square"              // "circle", "ring" or "square"
    property string dragMode: "hue-intensity"    // "hue-saturation", "hue-intensity" or "intensity"
    property url video: ""                       // played in a loop in place of the plain light
    property bool keepOpen: true                 // stay open after recording has ended
    property bool startFullScreen: false         // full screen when it was last showing

    readonly property bool fullScreen: visibility === Window.FullScreen
    readonly property real dimmest: 0.05         // dragging stops here, so the lamp can still be found

    // 2200 K at full brightness.
    readonly property var defaults: hsvOf(colorOfKelvin(2200))

    title: qsTr("Lamp for Webcam")
    color: "#000000"
    // Of its own, not above the main window: it stays when that one is minimized or gives way to the control deck.
    transientParent: null
    // No maximize button: full screen is the large size.
    flags: Qt.Window | Qt.WindowTitleHint | Qt.WindowSystemMenuHint | Qt.WindowMinimizeButtonHint | Qt.WindowCloseButtonHint
    minimumWidth: 160
    minimumHeight: 120
    width: 480
    height: 480

    Settings {
        id: saved
        category: "faceLamp"
        property alias hue: lamp.hue
        property alias saturation: lamp.saturation
        property alias intensity: lamp.intensity
        property alias shape: lamp.shape
        property alias dragMode: lamp.dragMode
        property alias video: lamp.video
        property alias keepOpen: lamp.keepOpen
        property alias fullScreen: lamp.startFullScreen
        property rect place                      // when not full screen; empty until it first shows
    }

    // The colour of a light bulb by its colour temperature, 1000 K to 6600 K (the usual fit to black-body light).
    function colorOfKelvin(kelvin) {
        const t = kelvin / 100
        const part = v => Math.max(0, Math.min(255, v)) / 255
        return Qt.rgba(1, part(99.4708025861 * Math.log(t) - 161.1195681661),
                       t <= 19 ? 0 : part(138.5177312231 * Math.log(t - 10) - 305.0447927307), 1)
    }
    function hsvOf(c) {
        return { hue: Math.max(0, c.hsvHue), saturation: c.hsvSaturation, intensity: c.hsvValue }
    }
    // Picking a colour goes back to plain light. White keeps the hue, and black the hue and saturation, for dragging.
    function setLight(c) {
        const next = hsvOf(c)
        lamp.video = ""
        if (next.intensity > 0) {
            if (next.saturation > 0) lamp.hue = next.hue
            lamp.saturation = next.saturation
        }
        lamp.intensity = next.intensity
    }
    function resetToDefault() {
        setLight(colorOfKelvin(2200))
        lamp.dragMode = "hue-intensity"
    }

    // Shows the lamp as it was left. `activate`: give it the keyboard (Configure), or leave that where it is
    // (Record, which may be pressed from inside another app).
    function open(activate) {
        if (visible) {
            if (visibility === Window.Minimized) { if (startFullScreen) showFullScreen(); else showNormal() }
            if (activate) { raise(); requestActivate() }
            return
        }
        let place = saved.place
        if (place.width < minimumWidth || place.height < minimumHeight || !FaceLamp.reachable(place)) {
            const s = Qt.application.screens[0]
            place = Qt.rect(Math.round(s.virtualX + (s.width - 480) / 2), Math.round(s.virtualY + (s.height - 480) / 2), 480, 480)
        }
        saved.place = place
        FaceLamp.prepare(lamp, place, activate)
        if (startFullScreen) showFullScreen()
        else showNormal()
        if (activate) { raise(); requestActivate() }
    }
    function toggleFullScreen() {
        if (fullScreen) {
            startFullScreen = false
            showNormal()
            const p = saved.place
            x = p.x; y = p.y; width = p.width; height = p.height
        } else {
            keepPlace()
            startFullScreen = true
            showFullScreen()
        }
    }

    function keepPlace() {
        placeTimer.stop()
        if (visible && visibility === Window.Windowed) saved.place = Qt.rect(x, y, width, height)
    }
    onXChanged: placeTimer.restart()
    onYChanged: placeTimer.restart()
    onWidthChanged: placeTimer.restart()
    onHeightChanged: placeTimer.restart()
    Timer { id: placeTimer; interval: 300; onTriggered: lamp.keepPlace() }
    // Moved to another display while full screen (Win+Shift+arrow): that display is the one to come back to.
    onScreenChanged: {
        if (!visible || !fullScreen || !screen) return
        const p = saved.place, s = screen
        const inside = p.x + p.width / 2 >= s.virtualX && p.x + p.width / 2 < s.virtualX + s.width
                       && p.y + p.height / 2 >= s.virtualY && p.y + p.height / 2 < s.virtualY + s.height
        if (!inside) saved.place = Qt.rect(Math.round(s.virtualX + (s.width - p.width) / 2), Math.round(s.virtualY + (s.height - p.height) / 2), p.width, p.height)
    }
    onClosing: {
        keepPlace()
        colorDialog.close()
        menu.close()
    }
    onVisibleChanged: {
        if (!visible) return
        // The same as the teleprompter and the control deck: a recording of its display does not show it.
        Teleprompter.excludeFromCapture(lamp)
        buttons.reveal()
    }

    Item {
        id: stage
        anchors.fill: parent
        focus: true
        Keys.onPressed: event => {
            if (event.key === Qt.Key_F11) lamp.toggleFullScreen()
            else if (event.key === Qt.Key_Escape && lamp.fullScreen) lamp.toggleFullScreen()
            else return
            event.accepted = true
        }

        // The light: the whole window, or the largest circle that fits.
        Item {
            id: bulb
            objectName: "lampBulb"
            readonly property bool round: lamp.shape !== "square"
            anchors.centerIn: parent
            width: round ? Math.min(stage.width, stage.height) : stage.width
            height: round ? width : stage.height
            clip: true

            Rectangle { anchors.fill: parent; color: lamp.light; visible: !player.ready }
            LampVideo {
                id: player
                objectName: "lampVideo"
                anchors.fill: parent
                visible: ready
                source: lamp.video
                playing: lamp.visible && lamp.visibility !== Window.Minimized
            }
            // A video keeps its own colours; the intensity dims it.
            Rectangle { anchors.fill: parent; color: "#000000"; opacity: 1 - lamp.intensity; visible: player.ready }

            // Black over what is outside the circle (a thick round border), and in the middle of the ring.
            Rectangle {
                visible: bulb.round
                anchors.centerIn: parent
                width: bulb.width * 1.5
                height: width
                radius: width / 2
                color: "transparent"
                border.color: "#000000"
                border.width: bulb.width * 0.25
            }
            Rectangle {
                visible: lamp.shape === "ring"
                anchors.centerIn: parent
                width: bulb.width * 0.64
                height: width
                radius: width / 2
                color: "#000000"
            }
        }

        Label {
            objectName: "lampError"
            anchors.centerIn: parent
            width: parent.width - 24
            visible: player.error !== ""
            text: player.error
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            color: "#f5d78e"
            padding: 8
            background: Rectangle { color: "#e618181b"; radius: 6 }
        }

        // Dragging: across for the hue, up and down for the saturation or the intensity (up is more).
        DragHandler {
            target: null
            // Never takes a press from one of the buttons.
            grabPermissions: PointerHandler.ApprovesTakeOverByAnything
            property real hue0
            property real saturation0
            property real intensity0
            onActiveChanged: {
                if (!active) return
                hue0 = lamp.hue
                saturation0 = lamp.saturation
                intensity0 = lamp.intensity
            }
            onActiveTranslationChanged: if (active) lamp.dragBy(activeTranslation.x / stage.width, -activeTranslation.y / stage.height, hue0, saturation0, intensity0)
        }
        TapHandler {
            acceptedButtons: Qt.RightButton
            onTapped: eventPoint => lamp.showMenu(eventPoint.position)
        }
        // A finger has no right button: hold it still.
        TapHandler {
            acceptedDevices: PointerDevice.TouchScreen
            onLongPressed: lamp.showMenu(point.position)
        }
        // The top of the screen touched: the first touch brings the buttons, a second one presses.
        PointHandler {
            acceptedDevices: PointerDevice.TouchScreen
            onActiveChanged: {
                if (!active || (lamp.fullScreen && point.position.y > Math.max(80, stage.height * 0.1))) return
                buttons.reveal()
            }
        }
        HoverHandler {
            id: hover
            onPointChanged: if (hovered && (!lamp.fullScreen || lamp.nearCorner(point.position.x, point.position.y))) buttons.reveal()
        }

        Row {
            id: buttons
            objectName: "lampButtons"
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.margins: lamp.fullScreen ? 16 : 6
            spacing: 6
            property bool shown: false
            // Pressable a moment after they appear, so the touch that brought them does not press one too.
            property bool armed: false
            opacity: shown ? 1 : 0
            visible: opacity > 0
            enabled: armed
            Behavior on opacity { NumberAnimation { duration: 150 } }
            function reveal() {
                if (!shown) armTimer.restart()
                shown = true
                hideTimer.restart()
            }
            Timer { id: armTimer; interval: 200; onTriggered: buttons.armed = true }
            Timer {
                id: hideTimer
                interval: 2500
                onTriggered: {
                    if (overButtons.hovered) { restart(); return }
                    buttons.shown = false
                    buttons.armed = false
                }
            }
            HoverHandler { id: overButtons }

            ToolButton {
                objectName: "lampFullScreen"
                focusPolicy: Qt.NoFocus
                icon.source: Ui.icon(lamp.fullScreen ? "fullscreen-exit" : "fullscreen")
                icon.color: Ui.iconColor
                display: AbstractButton.IconOnly
                text: lamp.fullScreen ? qsTr("To Window") : qsTr("Fullscreen")
                onClicked: lamp.toggleFullScreen()
                background: Rectangle { radius: 4; color: parent.hovered ? "#3f3f46" : "#cc18181b" }
                ToolTip.visible: hovered
                ToolTip.text: text + " (F11)"
            }
            // A window has the X of its title bar.
            ToolButton {
                objectName: "lampClose"
                focusPolicy: Qt.NoFocus
                visible: lamp.fullScreen
                icon.source: Ui.icon("close")
                icon.color: Ui.iconColor
                display: AbstractButton.IconOnly
                text: qsTr("Close Lamp")
                onClicked: lamp.close()
                background: Rectangle { radius: 4; color: parent.hovered ? "#b91c1c" : "#cc18181b" }
                ToolTip.visible: hovered
                ToolTip.text: text
            }
        }
    }

    // Whether a point is where the pointer brings the buttons when full screen.
    function nearCorner(px, py) {
        return px > stage.width - Math.max(200, stage.width * 0.15) && py < Math.max(120, stage.height * 0.15)
    }
    // A drag of `across` and `up`, as parts of the window, from the light it started at.
    function dragBy(across, up, hue0, saturation0, intensity0) {
        const within = (v, least) => Math.max(least, Math.min(1, v))
        if (dragMode !== "intensity") hue = ((hue0 + across) % 1 + 1) % 1
        if (dragMode === "hue-saturation") saturation = within(saturation0 + up, 0)
        else intensity = within(intensity0 + up, dimmest)
    }
    function showMenu(at) { menu.popup(stage, at) }

    Menu {
        id: menu
        objectName: "lampMenu"
        // In windows of their own: the lamp can be smaller than its menu.
        popupType: Popup.Window
        MenuItem { objectName: "lampChangeColor"; text: qsTr("Change color..."); onTriggered: colorDialog.start() }
        Menu {
            objectName: "lampDragMenu"
            title: qsTr("Allow XY Dragging to Change")
            popupType: Popup.Window
            Choice { text: qsTr("Hue and Saturation"); on: lamp.dragMode === "hue-saturation"; onPicked: lamp.dragMode = "hue-saturation" }
            Choice { text: qsTr("Hue and Intensity"); on: lamp.dragMode === "hue-intensity"; onPicked: lamp.dragMode = "hue-intensity" }
            Choice { text: qsTr("Intensity"); on: lamp.dragMode === "intensity"; onPicked: lamp.dragMode = "intensity" }
        }
        Menu {
            objectName: "lampShapeMenu"
            title: qsTr("Shape")
            popupType: Popup.Window
            Choice { text: qsTr("Circle"); on: lamp.shape === "circle"; onPicked: lamp.shape = "circle" }
            Choice { text: qsTr("Ring"); on: lamp.shape === "ring"; onPicked: lamp.shape = "ring" }
            Choice { text: qsTr("Square"); on: lamp.shape === "square"; onPicked: lamp.shape = "square" }
        }
        MenuItem { text: qsTr("Play looping..."); onTriggered: videoDialog.open() }
        MenuItem { text: qsTr("Reset to Default"); onTriggered: lamp.resetToDefault() }
        MenuSeparator {}
        Choice { objectName: "lampKeepOpen"; text: qsTr("Keep Open"); on: lamp.keepOpen; onPicked: lamp.keepOpen = !lamp.keepOpen }
        MenuItem { text: qsTr("Close Lamp"); onTriggered: lamp.close() }
    }
    // A menu item with a check mark while `on`. Clicking one flips `checked` by itself, so it is set back.
    component Choice: MenuItem {
        property bool on: false
        signal picked()
        checkable: true
        checked: on
        onTriggered: { picked(); checked = Qt.binding(() => on) }
    }

    LampColorDialog {
        id: colorDialog
        lamp: lamp
    }
    FileDialog {
        id: videoDialog
        title: qsTr("Play looping")
        nameFilters: [qsTr("Videos and animated pictures (*.gif *.mp4 *.mkv *.mov *.webm *.avi *.m4v *.wmv)"), qsTr("All files (*)")]
        onAccepted: lamp.video = selectedFile
    }
}
