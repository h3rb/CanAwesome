// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl
import QtQuick.Layouts
import CanAwesome

// A timeline clip's sound effects (the audio editor's, from Modifiers): their order, on or off, and their
// settings. Every change is one clip.set-sound-fx step; a slider changes on release, so dragging it makes
// one step and the clip is rendered again once.
Popup {
    id: pop
    objectName: "soundFxEditor"
    required property ProjectController project
    property var target: null // the selected clip with sound (its soundFx, id, name)

    readonly property var chain: target !== null && target.soundFx !== undefined && target.soundFx !== null ? target.soundFx : []
    readonly property var catalog: project.soundEffects
    function info(id) { return catalog.find(e => e.id === id) || null }
    function setChain(list) {
        if (target === null) return false
        const r = project.run("clip.set-sound-fx", { clip: target.id, effects: list })
        return r !== undefined && r !== null
    }
    function copyChain() { return chain.map(e => ({ id: e.id, params: Object.assign({}, e.params || {}), off: e.off === true })) }
    function setParam(index, param, value) {
        const list = copyChain()
        list[index].params[param] = value
        setChain(list)
    }
    function move(index, by) {
        const list = copyChain()
        const to = index + by
        if (to < 0 || to >= list.length) return
        const e = list.splice(index, 1)[0]
        list.splice(to, 0, e)
        setChain(list)
    }

    width: 440
    height: Math.min(implicitHeight, (Overlay.overlay ? Overlay.overlay.height : 900) * 0.8)
    padding: 10
    margins: 8 // kept inside the window
    modal: false
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent

    contentItem: ColumnLayout {
        spacing: 6
        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                text: pop.target !== null ? qsTr("Sound effects: %1").arg(pop.target.name || pop.target.id) : ""
                font.bold: true
                elide: Text.ElideRight
            }
            ComboBox {
                id: addBox
                objectName: "soundFxAdd"
                Layout.preferredWidth: 170
                model: pop.catalog
                textRole: "name"
                displayText: qsTr("Add effect…")
                onActivated: index => {
                    if (pop.target !== null) pop.project.run("clip.add-sound-fx", { clip: pop.target.id, effect: pop.catalog[index].id })
                }
                delegate: ItemDelegate {
                    required property var modelData
                    required property int index
                    width: ListView.view ? ListView.view.width : 200
                    text: modelData.group + ": " + modelData.name
                    highlighted: addBox.highlightedIndex === index
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: modelData.tip
                }
            }
        }
        Label {
            Layout.fillWidth: true
            visible: pop.chain.length === 0
            wrapMode: Text.WordWrap
            color: "#8a8a90"
            text: qsTr("None yet. Add one here, or drag one from Modifiers (the Sound sections) onto the clip.")
        }
        Label {
            Layout.fillWidth: true
            visible: pop.chain.length > 0
            wrapMode: Text.WordWrap
            color: "#8a8a90"
            font.pixelSize: 11
            text: qsTr("They run top to bottom on the clip's whole sound, before its volume and fades. A long clip takes a moment to render the first time it plays after a change.")
        }
        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: Math.min(fxCol.implicitHeight, 560)
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                id: fxCol
                width: parent.width
                spacing: 6
                Repeater {
                    model: pop.chain
                    delegate: Frame {
                        id: fxFrame
                        required property var modelData
                        required property int index
                        readonly property var def: pop.info(modelData.id)
                        Layout.fillWidth: true
                        padding: 6
                        ColumnLayout {
                            width: parent.width
                            spacing: 2
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                CheckBox {
                                    objectName: "soundFxOn" + fxFrame.index
                                    checked: fxFrame.modelData.off !== true
                                    onToggled: {
                                        const list = pop.copyChain()
                                        list[fxFrame.index].off = !checked
                                        pop.setChain(list)
                                    }
                                    ToolTip.visible: hovered
                                    ToolTip.text: qsTr("Heard or not; turned off, it keeps its settings")
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: fxFrame.def !== null ? fxFrame.def.name : qsTr("%1 (not available)").arg(fxFrame.modelData.id)
                                    font.bold: true
                                    elide: Text.ElideRight
                                    opacity: fxFrame.modelData.off === true ? 0.5 : 1
                                }
                                ToolButton {
                                    icon.source: Ui.icon("up")
                                    icon.color: enabled ? Ui.iconColor : Ui.iconDisabledColor
                                    enabled: fxFrame.index > 0
                                    onClicked: pop.move(fxFrame.index, -1)
                                    ToolTip.visible: hovered
                                    ToolTip.text: qsTr("Earlier: runs before the one above")
                                }
                                ToolButton {
                                    icon.source: Ui.icon("down")
                                    icon.color: enabled ? Ui.iconColor : Ui.iconDisabledColor
                                    enabled: fxFrame.index < pop.chain.length - 1
                                    onClicked: pop.move(fxFrame.index, 1)
                                    ToolTip.visible: hovered
                                    ToolTip.text: qsTr("Later: runs after the one below")
                                }
                                ToolButton {
                                    objectName: "soundFxRemove" + fxFrame.index
                                    icon.source: Ui.icon("delete")
                                    icon.color: Ui.iconColor
                                    onClicked: {
                                        const list = pop.copyChain()
                                        list.splice(fxFrame.index, 1)
                                        pop.setChain(list)
                                    }
                                    ToolTip.visible: hovered
                                    ToolTip.text: qsTr("Take this effect off the clip")
                                }
                            }
                            Repeater {
                                model: fxFrame.def !== null ? fxFrame.def.params : []
                                delegate: RowLayout {
                                    id: prow
                                    required property var modelData
                                    readonly property real val: fxFrame.modelData.params !== undefined && fxFrame.modelData.params[modelData.id] !== undefined
                                                                ? fxFrame.modelData.params[modelData.id] : modelData.value
                                    readonly property bool logScale: modelData.log && modelData.min > 0
                                    Layout.fillWidth: true
                                    spacing: 4
                                    Label {
                                        text: prow.modelData.name
                                        Layout.preferredWidth: 110
                                        elide: Text.ElideRight
                                        font.pixelSize: 12
                                    }
                                    ComboBox {
                                        visible: prow.modelData.choices.length > 0
                                        Layout.fillWidth: true
                                        model: prow.modelData.choices
                                        currentIndex: Math.round(prow.val)
                                        onActivated: index => pop.setParam(fxFrame.index, prow.modelData.id, index)
                                    }
                                    Slider {
                                        id: slider
                                        visible: prow.modelData.choices.length === 0
                                        Layout.fillWidth: true
                                        from: prow.logScale ? Math.log(prow.modelData.min) : prow.modelData.min
                                        to: prow.logScale ? Math.log(prow.modelData.max) : prow.modelData.max
                                        value: prow.logScale ? Math.log(prow.val) : prow.val
                                        stepSize: prow.logScale ? 0 : prow.modelData.step
                                        readonly property real shown: {
                                            let v = prow.logScale ? Math.exp(value) : value
                                            if (prow.logScale) v = v >= 1000 ? Math.round(v / 10) * 10 : v >= 100 ? Math.round(v) : Math.round(v * 10) / 10
                                            return v
                                        }
                                        // Mouse: on release. Keys: each step.
                                        onPressedChanged: if (!pressed && Math.abs(shown - prow.val) > 1e-9) pop.setParam(fxFrame.index, prow.modelData.id, shown)
                                        onMoved: if (!pressed) pop.setParam(fxFrame.index, prow.modelData.id, shown)
                                        TapHandler {
                                            acceptedButtons: Qt.LeftButton
                                            onDoubleTapped: pop.setParam(fxFrame.index, prow.modelData.id, prow.modelData.value)
                                        }
                                        ToolTip.visible: hovered
                                        ToolTip.delay: 600
                                        ToolTip.text: qsTr("Double-click for the default")
                                    }
                                    Label {
                                        visible: prow.modelData.choices.length === 0
                                        Layout.preferredWidth: 70
                                        horizontalAlignment: Text.AlignRight
                                        font.pixelSize: 12
                                        text: {
                                            const v = slider.pressed ? slider.shown : prow.val, st = prow.modelData.step
                                            const t = st >= 1 ? Math.round(v).toString() : st >= 0.1 || Math.abs(v) >= 100 ? v.toFixed(1) : v.toFixed(2)
                                            return t + (prow.modelData.unit !== "" ? " " + prow.modelData.unit : "")
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: pop.chain.length > 0
            Button {
                objectName: "soundFxClear"
                text: qsTr("Remove all")
                flat: true
                onClicked: pop.setChain([])
            }
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("Close")
                onClicked: pop.close()
            }
        }
    }
}
