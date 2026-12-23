// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The face lamp's colour: light bulbs by their colour temperature, common full colours, or any red, green and
// blue. The lamp shows each pick at once; Cancel puts back what it had.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CanAwesome

Window {
    id: dialog
    objectName: "lampColorDialog"
    // The FaceLampWindow it sets.
    property var lamp: null

    title: qsTr("Lamp color")
    color: "#18181b"
    transientParent: lamp // above it, full screen too
    flags: Qt.Dialog | Qt.WindowTitleHint | Qt.WindowSystemMenuHint | Qt.WindowCloseButtonHint
    width: content.implicitWidth + 32
    height: content.implicitHeight + 32
    minimumWidth: width
    maximumWidth: width
    minimumHeight: height
    maximumHeight: height
    palette {
        window: "#18181b"; windowText: "#e4e4e7"; base: "#232327"; text: "#e4e4e7"; button: "#2a2a2e"; buttonText: "#e4e4e7"
        highlight: "#3b82f6"; highlightedText: "#ffffff"; mid: "#3a3a40"; dark: "#101012"; light: "#3a3a40"
    }

    readonly property var bulbs: [
        { name: qsTr("Candle"), kelvin: 1900 }, { name: qsTr("Vintage filament"), kelvin: 2200 },
        { name: qsTr("Soft white"), kelvin: 2700 }, { name: qsTr("Warm white"), kelvin: 3000 },
        { name: qsTr("Neutral white"), kelvin: 3500 }, { name: qsTr("Cool white"), kelvin: 4100 },
        { name: qsTr("Bright white"), kelvin: 5000 }, { name: qsTr("Daylight"), kelvin: 6500 }]
    readonly property var tints: [
        "#ff0000", "#ff4000", "#ff8000", "#ffbf00", "#ffff00", "#80ff00", "#00ff00", "#00ff80",
        "#00ffff", "#0080ff", "#0000ff", "#8000ff", "#ff00ff", "#ff0080", "#ff80c0", "#ffffff"]

    property var before: null
    property bool accepted: false

    function start() {
        before = { hue: lamp.hue, saturation: lamp.saturation, intensity: lamp.intensity, video: lamp.video }
        accepted = false
        show()
        raise()
        requestActivate()
    }
    function finish(ok) {
        accepted = ok
        close()
    }
    onClosing: {
        if (accepted || before === null) return
        lamp.hue = before.hue
        lamp.saturation = before.saturation
        lamp.intensity = before.intensity
        lamp.video = before.video
        before = null
    }

    function channel(name) { return Math.round(lamp ? lamp.light[name] * 255 : 0) }
    function setChannel(name, value) {
        const c = { r: channel("r"), g: channel("g"), b: channel("b") }
        c[name] = value
        lamp.setLight(Qt.rgba(c.r / 255, c.g / 255, c.b / 255, 1))
    }

    ColumnLayout {
        id: content
        anchors.centerIn: parent
        spacing: 12
        focus: true
        Keys.onEscapePressed: dialog.finish(false)

        Label { text: qsTr("Light bulbs"); font.bold: true }
        GridLayout {
            columns: 4
            columnSpacing: 8
            rowSpacing: 8
            Repeater {
                model: dialog.bulbs
                AbstractButton {
                    id: bulbButton
                    required property var modelData
                    objectName: "bulb" + modelData.kelvin
                    Layout.preferredWidth: 116
                    Layout.preferredHeight: 52
                    hoverEnabled: true
                    onClicked: dialog.lamp.setLight(dialog.lamp.colorOfKelvin(modelData.kelvin))
                    background: Rectangle {
                        radius: 6
                        color: dialog.lamp ? dialog.lamp.colorOfKelvin(bulbButton.modelData.kelvin) : "#ffffff"
                        border.width: bulbButton.hovered || bulbButton.visualFocus ? 2 : 0
                        border.color: "#3b82f6"
                    }
                    contentItem: Label {
                        text: bulbButton.modelData.name + "\n" + qsTr("%1 K").arg(bulbButton.modelData.kelvin)
                        color: "#18181b"
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        font.pixelSize: 12
                    }
                }
            }
        }

        Label { text: qsTr("Colors"); font.bold: true }
        GridLayout {
            columns: 8
            columnSpacing: 8
            rowSpacing: 8
            Repeater {
                model: dialog.tints
                AbstractButton {
                    id: tint
                    required property string modelData
                    objectName: "tint" + modelData
                    Layout.preferredWidth: 54
                    Layout.preferredHeight: 32
                    hoverEnabled: true
                    Accessible.name: modelData
                    onClicked: dialog.lamp.setLight(Qt.color(modelData))
                    background: Rectangle {
                        radius: 4
                        color: tint.modelData
                        border.width: tint.hovered || tint.visualFocus ? 2 : 0
                        border.color: "#e4e4e7"
                    }
                }
            }
        }

        Label { text: qsTr("Red, green and blue"); font.bold: true }
        Repeater {
            model: [{ key: "r", name: qsTr("Red") }, { key: "g", name: qsTr("Green") }, { key: "b", name: qsTr("Blue") }]
            RowLayout {
                id: channelRow
                required property var modelData
                readonly property int now: dialog.channel(modelData.key)
                Layout.fillWidth: true
                Label { text: channelRow.modelData.name; Layout.preferredWidth: 44 }
                Slider {
                    objectName: "lampSlider_" + channelRow.modelData.key
                    Layout.fillWidth: true
                    from: 0; to: 255; stepSize: 1
                    value: channelRow.now
                    onMoved: dialog.setChannel(channelRow.modelData.key, value)
                }
                SpinBox {
                    from: 0; to: 255
                    editable: true
                    value: channelRow.now
                    onValueModified: dialog.setChannel(channelRow.modelData.key, value)
                    implicitWidth: 90
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Rectangle {
                implicitWidth: 44; implicitHeight: 28
                radius: 4
                border.color: "#3f3f46"
                color: dialog.lamp ? dialog.lamp.light : "#000000"
            }
            TextField {
                objectName: "lampHex"
                implicitWidth: 100
                text: dialog.lamp ? String(dialog.lamp.light) : ""
                validator: RegularExpressionValidator { regularExpression: /#?[0-9a-fA-F]{6}/ }
                onTextEdited: if (acceptableInput) dialog.lamp.setLight(Qt.color(text.startsWith("#") ? text : "#" + text))
            }
            Item { Layout.fillWidth: true }
            Button { objectName: "lampColorCancel"; text: qsTr("Cancel"); onClicked: dialog.finish(false) }
            Button { objectName: "lampColorOk"; text: qsTr("OK"); highlighted: true; onClicked: dialog.finish(true) }
        }
    }
}
