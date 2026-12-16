// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The audio editor's effects and generators: a list to pick from (by group, or found by name), the picked
// one's settings, and Preview and Apply. Settings are kept for each effect while the window is open.
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl
import QtQuick.Layouts
import CanAwesome

ColumnLayout {
    id: panel
    required property AudioEditor editor
    spacing: 4

    property string search: ""
    property string currentId: "amplify"
    readonly property var current: {
        for (const e of editor.effects) if (e.id === currentId) return e
        return null
    }
    // Settings per effect id: {paramId: value}.
    property var values: ({})
    function valueOf(p) {
        const v = values[currentId]
        return v && v[p.id] !== undefined ? v[p.id] : p.value
    }
    function setValue(id, value) {
        const all = Object.assign({}, values)
        all[currentId] = Object.assign({}, all[currentId] || {})
        all[currentId][id] = value
        values = all
    }
    function params() {
        const out = {}
        if (!current) return out
        for (const p of current.params) out[p.id] = valueOf(p)
        return out
    }
    // Picks an effect, with some settings given (the Beats tab's tempo-synced delay).
    function choose(id, overrides) {
        currentId = id
        if (overrides) for (const k in overrides) setValue(k, overrides[k])
    }
    // A generator fills the selection: its length starts as the selection's.
    Connections {
        target: panel.editor
        function onSelectionChanged() {
            if (panel.current && panel.current.generator && panel.editor.hasSelection
                    && panel.current.params.some(p => p.id === "seconds"))
                panel.setValue("seconds", +((panel.editor.selectionEnd - panel.editor.selectionStart) / panel.editor.rate).toFixed(3))
        }
    }

    readonly property var shown: {
        const q = search.trim().toLowerCase()
        return editor.effects.filter(e => q === "" || e.name.toLowerCase().indexOf(q) >= 0 || e.tip.toLowerCase().indexOf(q) >= 0
                                          || e.group.toLowerCase().indexOf(q) >= 0)
    }

    TextField {
        objectName: "audioEffectSearch"
        Layout.fillWidth: true
        Layout.margins: 6
        Layout.bottomMargin: 0
        placeholderText: qsTr("Find an effect")
        onTextChanged: panel.search = text
    }

    ListView {
        id: list
        objectName: "audioEffectList"
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumHeight: 160
        clip: true
        model: panel.shown
        ScrollBar.vertical: ScrollBar {}
        section.property: "group"
        section.criteria: ViewSection.FullString
        section.delegate: Label {
            required property string section
            leftPadding: 8
            topPadding: 6
            bottomPadding: 2
            text: section
            color: "#8a8a90"
            font.pixelSize: 11
            font.bold: true
        }
        delegate: ItemDelegate {
            required property var modelData
            width: ListView.view.width
            height: 28
            highlighted: modelData.id === panel.currentId
            text: modelData.name
            leftPadding: 16
            onClicked: panel.currentId = modelData.id
            onDoubleClicked: { panel.currentId = modelData.id; panel.editor.applyEffect(modelData.id, panel.params()) }
            ToolTip.visible: hovered
            ToolTip.delay: 500
            ToolTip.text: modelData.tip + (modelData.source !== "built-in" ? "\n" + qsTr("From %1").arg(modelData.source) : "")
        }
    }

    Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: "#2c2c31" }

    // The picked effect: as tall as its settings need, the list takes the rest.
    ColumnLayout {
        Layout.fillWidth: true
        Layout.margins: 8
        spacing: 4
        visible: panel.current !== null
        Label { text: panel.current ? panel.current.name : ""; font.bold: true; font.pixelSize: 15 }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: "#a1a1aa"
            text: !panel.current ? "" : panel.current.tip + (panel.current.generator
                  ? (panel.editor.hasSelection ? qsTr(". Replaces the selection.") : qsTr(". Goes in at the cursor."))
                  : panel.editor.hasSelection ? qsTr(". On the selection.") : qsTr(". On the whole sound (nothing is selected)."))
        }
        Flickable {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(paramCol.implicitHeight, panel.height * 0.5)
            contentHeight: paramCol.implicitHeight
            clip: true
            ScrollBar.vertical: ScrollBar {}
            ColumnLayout {
                id: paramCol
                width: parent.width - 10
                spacing: 2
                Repeater {
                    model: panel.current ? panel.current.params : []
                    delegate: ColumnLayout {
                        id: prow
                        required property var modelData
                        readonly property real val: panel.valueOf(modelData)
                        Layout.fillWidth: true
                        spacing: 0
                        RowLayout {
                            Layout.fillWidth: true
                            Label { text: prow.modelData.name; Layout.fillWidth: true; elide: Text.ElideRight }
                            TextField {
                                visible: prow.modelData.choices.length === 0
                                Layout.preferredWidth: 70
                                horizontalAlignment: Text.AlignRight
                                text: {
                                    const v = prow.val, st = prow.modelData.step
                                    return st >= 1 ? Math.round(v).toString() : st >= 0.1 || Math.abs(v) >= 100 ? v.toFixed(1) : v.toFixed(2)
                                }
                                validator: DoubleValidator { bottom: prow.modelData.min; top: prow.modelData.max }
                                onEditingFinished: panel.setValue(prow.modelData.id, Math.max(prow.modelData.min, Math.min(prow.modelData.max, parseFloat(text) || 0)))
                            }
                            Label { visible: prow.modelData.choices.length === 0; text: prow.modelData.unit; color: "#8a8a90"; Layout.preferredWidth: 34 }
                        }
                        ComboBox {
                            visible: prow.modelData.choices.length > 0
                            Layout.fillWidth: true
                            model: prow.modelData.choices
                            currentIndex: Math.round(prow.val)
                            onActivated: index => panel.setValue(prow.modelData.id, index)
                        }
                        Slider {
                            visible: prow.modelData.choices.length === 0
                            Layout.fillWidth: true
                            // Frequencies move on a log scale, so every octave gets the same room.
                            readonly property bool logScale: prow.modelData.log && prow.modelData.min > 0
                            from: logScale ? Math.log(prow.modelData.min) : prow.modelData.min
                            to: logScale ? Math.log(prow.modelData.max) : prow.modelData.max
                            value: logScale ? Math.log(prow.val) : prow.val
                            stepSize: logScale ? 0 : prow.modelData.step
                            onMoved: {
                                let v = logScale ? Math.exp(value) : value
                                if (logScale) v = v >= 1000 ? Math.round(v / 10) * 10 : v >= 100 ? Math.round(v) : Math.round(v * 10) / 10
                                panel.setValue(prow.modelData.id, v)
                            }
                            TapHandler {
                                acceptedButtons: Qt.LeftButton
                                onDoubleTapped: panel.setValue(prow.modelData.id, prow.modelData.value)
                            }
                        }
                    }
                }
                Label {
                    visible: panel.current !== null && panel.current.params.length === 0
                    text: qsTr("No settings.")
                    color: "#8a8a90"
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Button {
                text: qsTr("Reset")
                onClicked: { const all = Object.assign({}, panel.values); delete all[panel.currentId]; panel.values = all }
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Back to the default settings")
            }
            Item { Layout.fillWidth: true }
            Button {
                objectName: "audioEffectPreview"
                text: panel.editor.playing ? qsTr("Stop") : qsTr("Preview")
                icon.source: Ui.icon(panel.editor.playing ? "stop" : "play")
                icon.color: panel.editor.playing ? Ui.stopColor : Ui.playColor
                enabled: panel.editor.canPlay && !panel.editor.recording && (panel.editor.frames > 0 || (panel.current && panel.current.generator))
                onClicked: panel.editor.playing ? panel.editor.stop() : panel.editor.previewEffect(panel.currentId, panel.params())
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Hear it on the selection (up to 15 s) without changing anything")
            }
            Button {
                objectName: "audioEffectApply"
                text: qsTr("Apply")
                highlighted: true
                enabled: !panel.editor.recording && (panel.editor.frames > 0 || (panel.current && panel.current.generator))
                onClicked: panel.editor.applyEffect(panel.currentId, panel.params())
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Apply it (Ctrl+Z undoes it)")
            }
        }
    }
}
