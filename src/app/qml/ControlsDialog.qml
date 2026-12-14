// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

// The Controls page: every app action with its keys. Pick an action and press Learn (or the + on its
// row), then press the key. A key already used elsewhere moves here and the page says where it came from.
// Changes are saved at once (ControlsController). MIDI and USB controllers will join the device list.
Dialog {
    id: page
    objectName: "controlsDialog"
    title: qsTr("Keys and controls")
    modal: true
    anchors.centerIn: parent
    width: parent !== null ? Math.min(parent.width - 48, 1500) : 1200
    height: parent !== null ? Math.min(parent.height - 48, 960) : 800
    Overlay.modal: Rectangle { color: "#99000000" }
    padding: 12

    property var controls: null
    property string selected: ""   // the action shown on the right
    property string learning: ""   // the action waiting for a key, or ""
    property string notice: ""     // what the last change did

    readonly property var selectedAction: {
        if (controls === null) return null
        return controls.actions.find(a => a.name === selected) || null
    }
    readonly property var shown: {
        if (controls === null) return []
        const q = search.text.trim().toLowerCase()
        if (q === "") return controls.actions
        return controls.actions.filter(a => a.label.toLowerCase().indexOf(q) >= 0 || a.name.indexOf(q) >= 0
                                            || a.keys.some(k => k.toLowerCase() === q))
    }

    onOpened: { notice = ""; learning = ""; search.text = ""; if (selected === "" && controls !== null && controls.actions.length > 0) selected = controls.actions[0].name; keyCatcher.forceActiveFocus() }
    onClosed: learning = ""

    function learn(name) {
        selected = name
        learning = name
        notice = qsTr("Press the key for “%1”. Escape cancels.").arg(controls.labelOf(name))
        keyCatcher.forceActiveFocus()
    }
    function take(key) {
        const from = controls.addKey(learning, key)
        notice = from !== "" ? qsTr("%1 now does “%2”. It no longer does “%3”.").arg(key).arg(controls.labelOf(learning)).arg(from)
                             : qsTr("%1 now does “%2”.").arg(key).arg(controls.labelOf(learning))
        learning = ""
    }

    // Takes key presses while learning, ahead of the window's shortcuts.
    Item {
        id: keyCatcher
        focus: true
        Keys.onShortcutOverride: event => event.accepted = page.learning !== ""
        Keys.onPressed: event => {
            if (page.learning === "") return
            event.accepted = true
            if (event.key === Qt.Key_Escape && event.modifiers === Qt.NoModifier) {
                page.learning = ""
                page.notice = qsTr("Nothing changed.")
                return
            }
            const key = page.controls.keyText(event.key, event.modifiers)
            if (key !== "") page.take(key)
        }
    }

    FileDialog {
        id: exportFile
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("CanAwesome keys (*.json)")]
        defaultSuffix: "json"
        onAccepted: page.notice = page.controls.exportTo(selectedFile) ? qsTr("Saved your keys to %1.").arg(selectedFile) : page.controls.lastError
    }
    FileDialog {
        id: importFile
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("CanAwesome keys (*.json)")]
        onAccepted: page.notice = page.controls.importFrom(selectedFile) ? qsTr("Keys loaded from %1.").arg(selectedFile) : page.controls.lastError
    }

    footer: DialogButtonBox {
        Button {
            objectName: "importKeys"
            text: qsTr("Import…")
            DialogButtonBox.buttonRole: DialogButtonBox.ActionRole
            onClicked: importFile.open()
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Use keys someone saved with Export")
        }
        Button {
            objectName: "exportKeys"
            text: qsTr("Export…")
            DialogButtonBox.buttonRole: DialogButtonBox.ActionRole
            enabled: page.controls !== null && page.controls.customized
            onClicked: exportFile.open()
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Save your changed keys to a file, to share them or use them on another computer")
        }
        Button {
            objectName: "resetAllKeys"
            text: qsTr("Reset all")
            DialogButtonBox.buttonRole: DialogButtonBox.ActionRole
            enabled: page.controls !== null && page.controls.customized
            onClicked: { page.controls.resetAll(); page.notice = qsTr("Every key is back to the built-in one.") }
        }
        Button {
            text: qsTr("Close")
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 12

        // Devices. Only the keyboard for now.
        ColumnLayout {
            Layout.preferredWidth: 240
            Layout.maximumWidth: 240
            Layout.fillHeight: true
            spacing: 6
            Label { text: qsTr("Devices"); font.bold: true }
            ItemDelegate {
                Layout.fillWidth: true
                Layout.maximumWidth: 240
                highlighted: true
                text: "●  " + qsTr("Keyboard")
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                opacity: 0.7
                text: qsTr("MIDI controllers, jog and shuttle units and other USB controls will be listed here when they are plugged in.")
            }
            Item { Layout.fillHeight: true }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                opacity: 0.7
                visible: page.controls !== null && page.controls.conflicts.length > 0
                color: "#fca5a5"
                text: page.controls === null ? "" : page.controls.conflicts.map(c => qsTr("%1 does more than one thing: %2").arg(c.key).arg(c.actions.join(", "))).join("\n")
            }
        }

        // Every action and its keys.
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 6
            TextField {
                id: search
                objectName: "searchActions"
                Layout.fillWidth: true
                placeholderText: qsTr("Find an action or a key (for example Split, or Ctrl+M)")
            }
            ListView {
                id: list
                objectName: "actionList"
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: page.shown
                ScrollBar.vertical: ScrollBar {}
                delegate: Column {
                    id: row
                    required property var modelData
                    required property int index
                    width: ListView.view.width
                    Label {
                        visible: row.index === 0 || page.shown[row.index - 1].group !== row.modelData.group
                        topPadding: row.index === 0 ? 0 : 10
                        bottomPadding: 4
                        text: row.modelData.group
                        font.bold: true
                    }
                    ItemDelegate {
                        width: row.width
                        topPadding: 6
                        bottomPadding: 6
                        highlighted: page.selected === row.modelData.name
                        onClicked: { page.selected = row.modelData.name; keyCatcher.forceActiveFocus() }
                        contentItem: RowLayout {
                            spacing: 8
                            Label {
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                                text: row.modelData.label + (row.modelData.changed ? "  •" : "")
                            }
                            Repeater {
                                model: row.modelData.keys
                                delegate: Label {
                                    required property string modelData
                                    text: modelData
                                    font.family: "Consolas"
                                    color: "#fde68a"
                                    leftPadding: 6
                                    rightPadding: 6
                                    background: Rectangle { radius: 3; color: "#33ffffff" }
                                }
                            }
                            ToolButton {
                                text: page.learning === row.modelData.name ? qsTr("Press a key…") : "+"
                                onClicked: page.learn(row.modelData.name)
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Add a key for this")
                            }
                        }
                    }
                }
            }
        }

        // The selected action.
        Pane {
            Layout.preferredWidth: 380
            Layout.maximumWidth: 380
            Layout.fillHeight: true
            padding: 12
            background: Rectangle { color: "#14ffffff"; radius: 4 }
            ColumnLayout {
                anchors.fill: parent
                spacing: 8
                visible: page.selectedAction !== null
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    font.bold: true
                    font.pixelSize: 16
                    text: page.selectedAction !== null ? page.selectedAction.label : ""
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    opacity: 0.6
                    font.family: "Consolas"
                    text: page.selectedAction !== null ? page.selectedAction.name : ""
                }
                Label { text: qsTr("Keys"); font.bold: true; Layout.topMargin: 6 }
                Label {
                    visible: page.selectedAction !== null && page.selectedAction.keys.length === 0
                    opacity: 0.7
                    text: qsTr("No key: use the button, the menu, or Learn below.")
                }
                Repeater {
                    model: page.selectedAction !== null ? page.selectedAction.keys : []
                    delegate: RowLayout {
                        required property string modelData
                        Layout.fillWidth: true
                        Label {
                            Layout.fillWidth: true
                            text: modelData
                            font.family: "Consolas"
                            color: "#fde68a"
                        }
                        ToolButton {
                            text: qsTr("Remove")
                            onClicked: page.controls.removeKey(page.selected, modelData)
                        }
                    }
                }
                Button {
                    objectName: "learnKey"
                    Layout.fillWidth: true
                    highlighted: page.learning !== ""
                    text: page.learning !== "" ? qsTr("Press a key… (Escape cancels)") : qsTr("Learn: add a key")
                    onClicked: page.learning !== "" ? (page.learning = "") : page.learn(page.selected)
                }
                Button {
                    Layout.fillWidth: true
                    enabled: page.selectedAction !== null && page.selectedAction.changed
                    text: page.selectedAction !== null && page.selectedAction.defaultKeys.length > 0
                          ? qsTr("Reset to %1").arg(page.selectedAction.defaultKeys.join(qsTr(" or "))) : qsTr("Reset to no key")
                    onClicked: page.controls.resetAction(page.selected)
                }
                Label {
                    Layout.fillWidth: true
                    Layout.topMargin: 8
                    wrapMode: Text.Wrap
                    text: page.notice
                    visible: page.notice !== ""
                    color: "#93c5fd"
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    visible: page.controls !== null && page.controls.lastError !== ""
                    color: "#fca5a5"
                    text: page.controls !== null ? page.controls.lastError : ""
                }
                Item { Layout.fillHeight: true }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    opacity: 0.6
                    text: qsTr("Scripts and agents run this with action.run, and change its keys with controls.bind.")
                }
            }
        }
    }
}
