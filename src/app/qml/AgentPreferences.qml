// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Preferences > Agents: whether agents may connect at all, and Network Security: the real-time socket on a
// TCP port (MCP at /mcp, JSON-RPC lines and /rpc), who may use it, and its access token. The settings live
// in Main.qml's agentSettings; AgentServer follows them.
ColumnLayout {
    id: root
    required property var server
    required property var settings
    property bool agentSocketForced: false // --agent: on for this run whatever the setting
    property bool showToken: false
    readonly property int textWidth: 460
    spacing: 6

    Label { text: qsTr("Agents"); font.bold: true; Layout.topMargin: 8 }
    CheckBox {
        objectName: "agentsAllowed"
        text: qsTr("Let AI agents and scripts edit, see and hear this project")
        checked: root.server.enabled
        enabled: !root.agentSocketForced
        onToggled: root.settings.enabled = checked
        ToolTip.visible: hovered
        ToolTip.text: qsTr("The same switch as Agents in the Preview toolbar. Agents get every command, can take back their own edits, and " +
                           "can ask for frames, sound and short videos of the timeline. Their edits are marked as theirs in the undo history. " +
                           "The local socket (canawesome-cli call and mcp) only lets in programs running as you on this computer")
    }
    Label {
        text: root.server.status
        opacity: 0.7
        font.pixelSize: 11
        Layout.leftMargin: 28
    }

    Label { text: qsTr("Network Security"); font.bold: true; Layout.topMargin: 6 }
    RowLayout {
        spacing: 8
        CheckBox {
            objectName: "agentNetwork"
            text: qsTr("Real-time socket for agents (MCP) on port")
            checked: root.settings.network
            onToggled: root.settings.network = checked
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Agents connect straight to CanAwesome, with no helper program to start: an MCP server at %1, JSON-RPC " +
                               "at /rpc, and the same JSON-RPC lines as the local socket. It answers only the addresses allowed below").arg(root.server.mcpUrl)
        }
        SpinBox {
            objectName: "agentPort"
            from: 1024
            to: 65535
            editable: true
            value: root.settings.port
            textFromValue: (v, locale) => String(v) // no thousands separator in a port
            valueFromText: (text, locale) => parseInt(text) || root.settings.port
            onValueModified: root.settings.port = value
        }
    }
    CheckBox {
        objectName: "agentAllowLocal"
        text: qsTr("Allow this computer (localhost)")
        checked: root.settings.allowLocal
        onToggled: root.settings.allowLocal = checked
        Layout.leftMargin: 28
        ToolTip.visible: hovered
        ToolTip.text: qsTr("Programs on this computer may connect at 127.0.0.1. Web pages in a browser are always turned away unless they have the token")
    }
    CheckBox {
        objectName: "agentTokenLocal"
        text: qsTr("Ask this computer for the access token too")
        checked: root.settings.tokenLocal
        onToggled: root.settings.tokenLocal = checked
        Layout.leftMargin: 28
        ToolTip.visible: hovered
        ToolTip.text: qsTr("Other computers always need the token. Tick this on a computer that other people sign in to, so their programs cannot connect")
    }
    Label {
        text: qsTr("Other computers allowed, one address or subnet a line (192.168.1.20, 192.168.1.0/24; WSL is usually 172.16.0.0/12). They always need the access token, and the connection is not encrypted, so only use networks you trust.")
        wrapMode: Text.WordWrap
        Layout.preferredWidth: root.textWidth
        Layout.leftMargin: 28
        font.pixelSize: 12
    }
    TextArea {
        id: allowedText
        objectName: "agentAllowed"
        text: root.settings.allowed
        placeholderText: qsTr("No other computers")
        wrapMode: TextEdit.NoWrap
        Layout.preferredWidth: root.textWidth - 28
        Layout.preferredHeight: 64
        Layout.leftMargin: 28
        background: Rectangle { color: "#14ffffff"; radius: 4; border.color: allowedText.activeFocus ? "#60a5fa" : "#33ffffff" }
        onEditingFinished: root.settings.allowed = text
        ToolTip.visible: hovered && !activeFocus
        ToolTip.text: qsTr("Applied when you leave the box. # starts a note")
    }
    Label {
        visible: root.server.allowedProblems.length > 0
        text: qsTr("Not an address or subnet, left out: %1").arg(root.server.allowedProblems.join(", "))
        color: "#fca5a5"
        wrapMode: Text.WordWrap
        Layout.preferredWidth: root.textWidth - 28
        Layout.leftMargin: 28
    }
    RowLayout {
        Layout.leftMargin: 28
        spacing: 6
        Label { text: qsTr("Access token") }
        TextField {
            objectName: "agentToken"
            readOnly: true
            text: root.server.token !== "" ? root.server.token : qsTr("(made when the socket first starts)")
            echoMode: root.showToken || root.server.token === "" ? TextInput.Normal : TextInput.Password
            selectByMouse: true
            Layout.preferredWidth: 190
        }
        ToolButton {
            text: root.showToken ? qsTr("Hide") : qsTr("Show")
            onClicked: root.showToken = !root.showToken
        }
        ToolButton {
            text: qsTr("Copy")
            enabled: root.server.token !== ""
            onClicked: root.server.copyText(root.server.token)
        }
        ToolButton {
            objectName: "agentNewToken"
            text: qsTr("New")
            onClicked: root.settings.token = root.server.newToken()
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Make a new token: programs using the old one have to be given the new one")
        }
    }
    RowLayout {
        Layout.leftMargin: 28
        spacing: 6
        Button {
            text: qsTr("Copy MCP address")
            onClicked: root.server.copyText(root.server.mcpUrl)
            ToolTip.visible: hovered
            ToolTip.text: root.server.mcpUrl
        }
        Button {
            text: qsTr("Copy Claude Code command")
            onClicked: root.server.copyText(root.server.claudeCommand())
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Adds CanAwesome to Claude Code as an MCP server (paste it in a terminal):\n%1").arg(root.server.claudeCommand())
        }
    }
    Label {
        text: root.server.networkStatus
        opacity: 0.7
        font.pixelSize: 11
        Layout.leftMargin: 28
    }
    Label {
        visible: root.server.lastRefused !== ""
        text: qsTr("Last turned away: %1").arg(root.server.lastRefused)
        color: "#fde68a"
        font.pixelSize: 11
        wrapMode: Text.WordWrap
        Layout.preferredWidth: root.textWidth - 28
        Layout.leftMargin: 28
    }
}
