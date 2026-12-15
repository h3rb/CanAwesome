// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CanAwesome

// A clip's properties, from the timeline's right-click menu: what it is, where it sits and what it plays.
// Its start and length can be typed in; OK changes them as one undo step. Everything else about the clip
// (motion, sound, text ...) is in the bar above the timeline while it is selected.
Dialog {
    id: dlg
    objectName: "clipProperties"
    required property ProjectController project
    property string clipId: ""
    title: qsTr("Clip properties")
    modal: true
    width: 460
    standardButtons: Dialog.Ok | Dialog.Cancel

    // {clip, track} for clipId, read fresh from the project; null once the clip is gone.
    readonly property var found: {
        for (const t of project.tracks)
            for (const c of t.clips)
                if (c.id === clipId) return { clip: c, track: t }
        return null
    }
    readonly property var entry: found !== null ? found.clip : null
    onFoundChanged: if (visible && found === null) reject()

    function openFor(id) {
        clipId = id
        if (entry === null) return
        startField.text = entry.start.toFixed(3)
        lengthField.text = entry.duration.toFixed(3)
        problem.text = ""
        open()
        startField.forceActiveFocus()
        startField.selectAll()
    }

    function kindName(c) {
        const names = {
            "zoom": qsTr("Zoom"), "caption": qsTr("Caption"), "filter": qsTr("Filter"), "callout": qsTr("Callout"),
            "title": qsTr("Title"), "lower-third": qsTr("Lower third"), "step": qsTr("Step number"),
            "highlight": qsTr("Highlight"), "arrow": qsTr("Arrow"), "blur": qsTr("Blur"),
            "template": qsTr("Template"), "model": qsTr("3D model")
        }
        if (c.plugin !== "") return names[c.plugin] || c.plugin
        if (c.freeze) return qsTr("Freeze frame")
        if (c.video && c.audio) return qsTr("Video with sound")
        if (c.video) return qsTr("Video")
        return qsTr("Sound")
    }
    function seconds(t) { return qsTr("%1 s").arg(t.toFixed(3)) }

    // Typed start and length as one step: a move, then a trim of the end. A refusal undoes the part done.
    onAccepted: {
        const c = entry
        if (c === null) return
        const start = Math.max(0, Number(startField.text))
        const length = Number(lengthField.text)
        if (!isFinite(start) || !isFinite(length) || length <= 0) return
        const moved = Math.abs(start - c.start) > 1e-6
        const trimmed = Math.abs(length - c.duration) > 1e-6
        if (!moved && !trimmed) return
        const id = c.id
        // Tried as a whole: when either part is refused, nothing is left behind, not even in the history.
        project.beginTrial()
        project.beginUndoGroup(qsTr("Change clip timing"))
        let ok = true
        if (moved) ok = project.run("clip.move", { clip: id, start: start }) !== undefined
        if (ok && trimmed) ok = project.run("clip.trim", { clip: id, edge: "end", to: start + length }) !== undefined
        project.endUndoGroup()
        const why = project.error
        project.endTrial(ok)
        if (!ok) {
            problem.text = why
            open()
        }
    }

    contentItem: GridLayout {
        columns: 2
        columnSpacing: 12
        rowSpacing: 6

        Label { text: qsTr("Name"); opacity: 0.7 }
        Label {
            Layout.fillWidth: true
            elide: Text.ElideRight
            text: dlg.entry !== null ? dlg.entry.name : ""
        }
        Label { text: qsTr("Kind"); opacity: 0.7 }
        Label { text: dlg.entry !== null ? dlg.kindName(dlg.entry) : "" }
        Label { text: qsTr("Track"); opacity: 0.7 }
        Label {
            Layout.fillWidth: true
            elide: Text.ElideRight
            text: {
                if (dlg.found === null) return ""
                const t = dlg.found.track
                return t.name !== "" ? t.name : qsTr("Track %1").arg(dlg.project.tracks.findIndex(x => x.id === t.id) + 1)
            }
        }
        Label { text: qsTr("File"); opacity: 0.7; visible: fileField.visible }
        TextField {
            id: fileField
            objectName: "clipFile"
            Layout.fillWidth: true
            visible: dlg.entry !== null && (dlg.entry.path || "") !== ""
            readOnly: true
            selectByMouse: true
            text: dlg.entry !== null ? (dlg.entry.path || "") : ""
            ToolTip.visible: hovered
            ToolTip.text: text
        }
        Label { text: qsTr("Start"); opacity: 0.7 }
        RowLayout {
            TextField {
                id: startField
                objectName: "clipStart"
                Layout.preferredWidth: 110
                validator: DoubleValidator { bottom: 0; decimals: 3; notation: DoubleValidator.StandardNotation }
                onAccepted: dlg.accept()
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Where the clip starts on the timeline, in seconds")
            }
            Label { text: qsTr("seconds"); opacity: 0.7 }
        }
        Label { text: qsTr("Length"); opacity: 0.7 }
        RowLayout {
            TextField {
                id: lengthField
                objectName: "clipLength"
                Layout.preferredWidth: 110
                validator: DoubleValidator { bottom: 0.001; decimals: 3; notation: DoubleValidator.StandardNotation }
                onAccepted: dlg.accept()
                ToolTip.visible: hovered
                ToolTip.text: qsTr("How long the clip plays, in seconds. Its start stays put; a recording cannot run past the end of its file")
            }
            Label { text: qsTr("seconds"); opacity: 0.7 }
        }
        Label { text: qsTr("Ends at"); opacity: 0.7 }
        Label {
            text: {
                const s = Number(startField.text), l = Number(lengthField.text)
                return isFinite(s) && isFinite(l) ? dlg.seconds(s + l) : ""
            }
        }
        Label { text: qsTr("From the file at"); opacity: 0.7; visible: inLabel.visible }
        Label {
            id: inLabel
            visible: dlg.entry !== null && dlg.entry.plugin === ""
            text: dlg.entry !== null ? dlg.seconds(dlg.entry.in) : ""
        }
        Label { text: qsTr("Speed"); opacity: 0.7; visible: speedLabel.visible }
        Label {
            id: speedLabel
            visible: dlg.entry !== null && dlg.entry.plugin === "" && !dlg.entry.freeze
            text: dlg.entry !== null ? qsTr("%1%").arg(Math.round((dlg.entry.speed || 1) * 100)) : ""
        }
        Label { text: qsTr("Volume"); opacity: 0.7; visible: volumeLabel.visible }
        Label {
            id: volumeLabel
            visible: dlg.entry !== null && dlg.entry.audio === true
            text: dlg.entry !== null ? (dlg.entry.volume === 0 ? qsTr("Silent") : qsTr("%1%").arg(Math.round(dlg.entry.volume * 100))) : ""
        }
        Label {
            id: problem
            objectName: "clipPropertiesProblem"
            Layout.columnSpan: 2
            Layout.fillWidth: true
            visible: text !== ""
            wrapMode: Text.Wrap
            color: "#fca5a5"
        }
        Label {
            Layout.columnSpan: 2
            Layout.fillWidth: true
            Layout.topMargin: 4
            wrapMode: Text.Wrap
            opacity: 0.6
            font.pixelSize: 11
            text: qsTr("The clip's other settings (motion, sound, text and more) are in the bar above the timeline while it is selected.")
        }
    }
}
