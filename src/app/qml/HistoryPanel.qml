// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl
import QtQuick.Layouts
import CanAwesome

// The undo history, on the far left of the picture (History in the toolbar, Ctrl+H). This session's steps,
// oldest at the top. Clicking a step makes it the last kept one: the project goes back (or forward) to just
// after it, and the steps below it are dimmed: undone, but still there to come back to, until "Commit"
// forgets them (a new change commits them too, as an undo always did). Steps an agent made carry a robot.
Rectangle {
    id: panel
    required property ProjectController project
    signal closeRequested()
    signal fullLogRequested()

    implicitWidth: 300
    color: "#18181b"

    readonly property var steps: project.steps
    readonly property int kept: {
        let n = 0
        for (const s of steps) if (s.done) ++n
        return n
    }
    readonly property int undone: steps.length - kept

    // "Today", "Yesterday", or a short date; the time with seconds.
    function dayOf(ms) {
        const d = new Date(ms)
        const today = new Date()
        today.setHours(0, 0, 0, 0)
        const day = new Date(d)
        day.setHours(0, 0, 0, 0)
        const diff = Math.round((today.getTime() - day.getTime()) / 86400000)
        if (diff === 0) return qsTr("Today")
        if (diff === 1) return qsTr("Yesterday")
        return d.toLocaleDateString(Qt.locale(), "MMM d")
    }
    readonly property string timeFormat: {
        const f = Qt.locale().timeFormat(Locale.ShortFormat)
        return f.indexOf("ss") >= 0 ? f : f.replace(/mm/, "mm:ss")
    }
    function timeOf(ms) {
        return new Date(ms).toLocaleTimeString(Qt.locale(), timeFormat)
    }
    // The date column is as wide as its widest entry, no wider.
    FontMetrics { id: metrics }
    readonly property real dayWidth: {
        let w = 0
        for (const s of steps) w = Math.max(w, metrics.advanceWidth(dayOf(s.at)))
        return Math.ceil(w)
    }
    readonly property real timeWidth: Math.ceil(metrics.advanceWidth(timeOf(Date.UTC(2026, 11, 31, 22, 58, 58)))) + 2

    Rectangle {
        anchors.right: parent.right
        width: 1
        height: parent.height
        color: "#2c2c31"
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.rightMargin: 1
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 10
            Layout.rightMargin: 2
            spacing: 4
            IconImage {
                source: Ui.icon("history")
                color: Ui.iconColor
                Layout.preferredWidth: 16
                Layout.preferredHeight: 16
            }
            Label {
                text: qsTr("History")
                font.bold: true
                Layout.fillWidth: true
            }
            ToolButton {
                objectName: "historyFullLog"
                text: qsTr("Full log")
                font.pixelSize: 12
                onClicked: panel.fullLogRequested()
                ToolTip.visible: hovered
                ToolTip.text: qsTr("The full log saved with the project, earlier sessions included")
            }
            ToolButton {
                objectName: "historyClose"
                icon.source: Ui.icon("close")
                icon.color: Ui.iconColor
                display: AbstractButton.IconOnly
                onClicked: panel.closeRequested()
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Close the history (Ctrl+H)")
            }
        }

        // Undone steps waiting: how many, and the button that forgets them.
        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.bottomMargin: 6
            visible: panel.undone > 0
            implicitHeight: undoneColumn.implicitHeight + 12
            radius: 4
            color: "#27272a"
            border.color: "#3f3f46"
            ColumnLayout {
                id: undoneColumn
                anchors.fill: parent
                anchors.margins: 6
                spacing: 4
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    font.pixelSize: 12
                    opacity: 0.85
                    text: (panel.undone === 1 ? qsTr("1 step undone.") : qsTr("%1 steps undone.").arg(panel.undone))
                          + " " + qsTr("Click any step to go back or forward; a new change commits them.")
                }
                Button {
                    objectName: "historyCommit"
                    Layout.fillWidth: true
                    icon.source: Ui.icon("check")
                    icon.color: Ui.iconColor
                    text: panel.undone === 1 ? qsTr("Commit 1 Undo") : qsTr("Commit %1 Undos").arg(panel.undone)
                    onClicked: panel.project.commitUndos()
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Forget the dimmed steps for good: they can no longer be redone")
                }
            }
        }

        Label {
            Layout.fillWidth: true
            Layout.margins: 10
            visible: panel.steps.length === 0
            wrapMode: Text.Wrap
            opacity: 0.7
            text: qsTr("Nothing done yet in this session. Every change, yours or an agent's, is listed here as you make it.")
        }

        ListView {
            id: list
            objectName: "historySteps"
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: panel.steps.length > 0
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            // Row 0 is the session's start: clicking it undoes everything.
            model: panel.steps.length + 1
            // Keep the last kept step in view as steps come in or the person jumps.
            currentIndex: panel.kept
            highlightFollowsCurrentItem: false
            onCountChanged: Qt.callLater(() => list.positionViewAtIndex(panel.kept, ListView.Contain))
            Connections {
                target: panel
                function onKeptChanged() { Qt.callLater(() => list.positionViewAtIndex(panel.kept, ListView.Contain)) }
            }

            delegate: ItemDelegate {
                id: row
                required property int index
                readonly property var step: index > 0 ? panel.steps[index - 1] : null
                readonly property bool isLastKept: index === panel.kept
                readonly property bool isUndone: index > panel.kept
                width: ListView.view.width
                height: 26
                padding: 0
                leftPadding: 10
                rightPadding: 8
                highlighted: isLastKept
                opacity: isUndone ? 0.4 : 1
                onClicked: if (!isLastKept) panel.project.jumpTo(index)
                ToolTip.visible: hovered && step !== null && step.label.length > 28
                ToolTip.text: step !== null ? step.label : ""
                ToolTip.delay: 600
                background: Rectangle {
                    color: row.isLastKept ? "#1e3a5f" : row.hovered ? "#27272a" : "transparent"
                    Rectangle {
                        visible: row.isLastKept
                        width: 3
                        height: parent.height
                        color: "#60a5fa"
                    }
                }
                contentItem: RowLayout {
                    spacing: 8
                    Label {
                        visible: row.step !== null
                        text: row.step !== null ? panel.dayOf(row.step.at) : ""
                        font.pixelSize: 12
                        opacity: 0.6
                        Layout.preferredWidth: panel.dayWidth
                    }
                    Label {
                        visible: row.step !== null
                        text: row.step !== null ? panel.timeOf(row.step.at) : ""
                        font.pixelSize: 12
                        font.features: { "tnum": 1 }
                        opacity: 0.6
                        Layout.preferredWidth: panel.timeWidth
                    }
                    IconImage {
                        // The robot: an agent made this step.
                        objectName: "historyAgentMark"
                        source: Ui.icon("agents")
                        color: "#a78bfa"
                        // Its place is kept on every row, so the labels line up.
                        visible: row.step !== null
                        opacity: row.step !== null && row.step.agent ? 1 : 0
                        Layout.preferredWidth: 14
                        Layout.preferredHeight: 14
                    }
                    Label {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        font.italic: row.step === null
                        text: row.step !== null ? row.step.label : qsTr("Start of this session")
                        opacity: row.step === null ? 0.7 : 1
                    }
                }
            }
        }
    }
}
