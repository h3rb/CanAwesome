// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The keyboard shortcuts, grouped: the keys come from the Controls page (controls.actions), so this list
// always shows the keys in use. The recording keys and the mouse are fixed and listed here by hand.
Dialog {
    id: shortcuts
    objectName: "shortcutsDialog"
    title: qsTr("Keyboard shortcuts")
    modal: true
    width: Math.min(720, parent !== null ? parent.width - 80 : 720)
    height: Math.min(760, parent !== null ? parent.height - 80 : 760)
    anchors.centerIn: parent
    Overlay.modal: Rectangle { color: "#99000000" }

    property var controls: null
    signal customize()

    footer: DialogButtonBox {
        Button {
            objectName: "customizeKeys"
            text: qsTr("Change keys…")
            DialogButtonBox.buttonRole: DialogButtonBox.ActionRole
            onClicked: { shortcuts.close(); shortcuts.customize() }
        }
        Button {
            text: qsTr("Close")
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
        }
    }

    readonly property var fixed: [
        { name: qsTr("Recording"), keys: [
            [qsTr("Ctrl+Shift+R"), qsTr("Start or stop recording (works even when CanAwesome is in the background)")],
            [qsTr("Ctrl+Shift+F8"), qsTr("Add a marker while recording")],
            [qsTr("Ctrl+Shift+F9"), qsTr("Save an instant replay")]
        ] },
        { name: qsTr("Mouse"), keys: [
            [qsTr("Right-click a clip"), qsTr("Cut, copy, paste, delete, split, properties and more")],
            [qsTr("Mouse wheel over the picture"), qsTr("Zoom the canvas view in or out")],
            [qsTr("Middle-drag, or drag off the frame"), qsTr("Move the canvas view")]
        ] }
    ]
    readonly property var groups: {
        const out = []
        const list = controls !== null ? controls.actions : []
        for (const a of list) {
            let g = out.find(x => x.name === qsTr(a.group))
            if (g === undefined) {
                g = { name: qsTr(a.group), keys: [] }
                out.push(g)
            }
            g.keys.push([a.keys.length > 0 ? a.keys.join(qsTr(" or ")) : "—", a.label])
        }
        return out.concat(fixed)
    }
    readonly property int count: {
        let n = 0
        for (const g of groups) n += g.keys.length
        return n
    }

    ScrollView {
        anchors.fill: parent
        clip: true
        contentWidth: availableWidth

        ColumnLayout {
            width: shortcuts.availableWidth - 16
            spacing: 14

            Repeater {
                model: shortcuts.groups
                delegate: ColumnLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 4

                    Label {
                        text: modelData.name
                        font.bold: true
                    }
                    Repeater {
                        model: modelData.keys
                        delegate: RowLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: 16
                            Label {
                                Layout.preferredWidth: 200
                                Layout.alignment: Qt.AlignTop
                                text: modelData[0]
                                wrapMode: Text.Wrap
                                font.family: "Consolas"
                                color: "#fde68a"
                            }
                            Label {
                                Layout.fillWidth: true
                                Layout.maximumWidth: shortcuts.availableWidth - 16 - 200 - 16
                                wrapMode: Text.WordWrap
                                text: modelData[1]
                            }
                        }
                    }
                }
            }
        }
    }
}
