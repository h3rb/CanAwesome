// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The audio editor: a window of its own for recording, cutting and processing sound on a waveform, then saving
// it to the project's media or to a file. One sound at a time, in memory; every change can be undone.
//
// Mouse: click to place the cursor, drag to select, Shift+click to stretch the selection, double-click to select
// a beat (or everything, before beats are found). Wheel scrolls; Ctrl+wheel zooms at the pointer; Alt+wheel
// makes the waveform taller or shorter.
import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl
import QtQuick.Layouts
import QtQuick.Dialogs
import CanAwesome

Window {
    id: win
    objectName: "audioEditorWindow"
    required property ProjectController project

    title: (editor.modified ? "* " : "") + editor.name + " - " + qsTr("Audio editor")
    color: "#121214"
    // Fits a 1920x1080 screen with a taskbar; smaller screens get what they have.
    width: Math.min(1600, Screen.desktopAvailableWidth - 40)
    height: Math.min(900, Screen.desktopAvailableHeight - 60)
    minimumWidth: 1000
    minimumHeight: 560

    palette {
        window: "#18181b"
        windowText: "#e4e4e7"
        base: "#232327"
        alternateBase: "#2a2a2e"
        text: "#e4e4e7"
        button: "#2a2a2e"
        buttonText: "#e4e4e7"
        highlight: "#3b82f6"
        highlightedText: "#ffffff"
        placeholderText: "#8a8a90"
        mid: "#3a3a40"
        dark: "#101012"
        light: "#3a3a40"
    }

    AudioEditor {
        id: editor
        objectName: "audioEditor"
        onReveal: frame => win.reveal(frame)
        onPlayheadChanged: win.follow(playhead)
    }

    Settings {
        id: prefs
        category: "audioEditor"
        property string format: "flac"
        property int bits: 24
        property int kbps: 0
        property int sidePanel: 0 // Sources, Effects, Beats
        property real sensitivity: 0.5
        property int minBpm: 60
        property int maxBpm: 200
        property int barBeats: 4
        property string recordSources: ""
        property string recordMode: "insert"
    }

    // ---- View: frames a pixel and the first frame shown ----
    property real fpp: 256
    property real viewStart: 0
    readonly property real viewFrames: wave.width * fpp
    readonly property real minFpp: 0.02
    readonly property real maxFpp: Math.max(1, editor.frames / Math.max(1, wave.width))

    function clampView() {
        fpp = Math.max(minFpp, Math.min(maxFpp * 1.25, fpp))
        viewStart = Math.max(0, Math.min(viewStart, editor.frames - viewFrames * 0.5))
    }
    function zoomAt(factor, x) {
        const f = wave.frameAt(x)
        fpp = fpp * factor
        clampView()
        viewStart = f - x * fpp
        clampView()
    }
    function zoomFit() {
        fpp = Math.max(minFpp, editor.frames / Math.max(1, wave.width))
        viewStart = 0
    }
    function zoomSelection() {
        if (!editor.hasSelection) return
        const len = editor.selectionEnd - editor.selectionStart
        fpp = Math.max(minFpp, len * 1.1 / Math.max(1, wave.width))
        viewStart = Math.max(0, editor.selectionStart - len * 0.05)
    }
    function reveal(frame) {
        if (frame < viewStart || frame > viewStart + viewFrames) {
            viewStart = Math.max(0, frame - viewFrames * 0.2)
            clampView()
        }
    }
    // While playing or recording, the view turns the page when the playhead reaches its right edge.
    function follow(frame) {
        if (frame > viewStart + viewFrames * 0.95 || frame < viewStart) viewStart = Math.max(0, frame - viewFrames * 0.05)
    }

    // ---- Files ----
    function openFile(path) {
        if (editor.recording) return
        if (editor.open(path)) {
            raiseEditor()
            Qt.callLater(zoomFit)
        }
    }
    function openUrl(url) {
        if (editor.recording) return
        if (editor.openUrl(url)) Qt.callLater(zoomFit)
    }
    function raiseEditor() {
        show()
        raise()
        requestActivate()
    }
    function formatOf(id) {
        for (const f of editor.formats) if (f.id === id) return f
        return editor.formats[0]
    }
    // Saves with the remembered format to the media folder and brings the file into the project.
    function saveToMedia(selectionOnly) {
        const f = formatOf(prefs.format)
        const path = editor.saveToMedia(f.available ? f.id : "wav", prefs.bits, prefs.kbps, selectionOnly)
        if (path === "") return
        const ids = win.project.stageFiles([path])
        if (ids.length > 0) note = qsTr("Added %1 to the project's media").arg(path.split(/[\\/]/).pop())
    }
    // A line for the status bar from the window itself; the editor's next news replaces it.
    property string note: ""
    Connections { target: editor; function onStatusChanged() { win.note = "" } }
    property bool closeConfirmed: false
    onClosing: close => {
        if (editor.recording) editor.stopRecording()
        editor.stop()
        if (editor.modified && !closeConfirmed && editor.frames > 0) {
            close.accepted = false
            unsavedDialog.open()
        }
        closeConfirmed = false
    }

    DropArea {
        anchors.fill: parent
        keys: ["text/uri-list"]
        onDropped: drop => {
            if (!drop.hasUrls) return
            drop.acceptProposedAction()
            win.openUrl(drop.urls[0])
        }
    }

    // ---- Keys ----
    Shortcut { sequence: "Space"; onActivated: editor.recording ? editor.stopRecording() : editor.togglePlay() }
    Shortcut { sequence: "R"; onActivated: recordPanel.toggle() }
    Shortcut { sequences: [StandardKey.Cut]; onActivated: editor.cut() }
    Shortcut { sequences: [StandardKey.Copy]; onActivated: editor.copy() }
    Shortcut { sequences: [StandardKey.Paste]; onActivated: editor.paste() }
    Shortcut { sequence: "Ctrl+Shift+V"; onActivated: editor.mixPaste() }
    Shortcut { sequences: [StandardKey.Delete, "Backspace"]; onActivated: editor.deleteSelection() }
    Shortcut { sequences: [StandardKey.SelectAll]; onActivated: editor.selectAll() }
    Shortcut { sequences: [StandardKey.Undo]; onActivated: editor.undo() }
    Shortcut { sequences: [StandardKey.Redo, "Ctrl+Y"]; onActivated: editor.redo() }
    Shortcut { sequence: "Ctrl+T"; onActivated: editor.crop() }
    Shortcut { sequence: "Ctrl+L"; onActivated: editor.silence() }
    Shortcut { sequence: "Ctrl+D"; onActivated: editor.duplicate() }
    Shortcut { sequences: ["Ctrl+=", "Ctrl++", StandardKey.ZoomIn]; onActivated: win.zoomAt(0.5, wave.width / 2) }
    Shortcut { sequences: ["Ctrl+-", StandardKey.ZoomOut]; onActivated: win.zoomAt(2, wave.width / 2) }
    Shortcut { sequence: "Ctrl+F"; onActivated: win.zoomFit() }
    Shortcut { sequence: "Ctrl+E"; onActivated: win.zoomSelection() }
    Shortcut { sequence: "Home"; onActivated: { editor.cursor = 0; win.reveal(0) } }
    Shortcut { sequence: "End"; onActivated: { editor.cursor = editor.frames; win.reveal(editor.frames) } }
    Shortcut { sequence: "Ctrl+S"; onActivated: win.saveToMedia(false) }
    Shortcut { sequence: "Ctrl+Shift+S"; onActivated: exportDialog.open() }
    Shortcut { sequences: [StandardKey.Open]; onActivated: openDialog.open() }
    Shortcut { sequences: [StandardKey.New]; onActivated: newDialog.open() }
    Shortcut { sequence: "B"; onActivated: beatsPanel.find() }
    Shortcut { sequence: "L"; onActivated: editor.loop = !editor.loop }
    Shortcut { sequence: "Escape"; onActivated: editor.playing ? editor.stop() : editor.selectNone() }

    FileDialog {
        id: openDialog
        title: qsTr("Open sound")
        nameFilters: [qsTr("Sound and video (*.wav *.flac *.mp3 *.ogg *.oga *.opus *.m4a *.aac *.aif *.aiff *.wma *.mkv *.mp4 *.mov *.webm)"), qsTr("All files (*)")]
        onAccepted: win.openUrl(selectedFile)
    }
    FileDialog {
        id: saveDialog
        property bool selectionOnly: false
        title: qsTr("Save sound as")
        fileMode: FileDialog.SaveFile
        defaultSuffix: win.formatOf(prefs.format).extension
        nameFilters: [win.formatOf(prefs.format).name + " (*." + win.formatOf(prefs.format).extension + ")"]
        onAccepted: editor.saveUrl(selectedFile, prefs.format, prefs.bits, prefs.kbps, selectionOnly)
    }

    // New: a rate and mono or stereo.
    Dialog {
        id: newDialog
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        title: qsTr("New sound")
        standardButtons: Dialog.Ok | Dialog.Cancel
        GridLayout {
            columns: 2
            Label { text: qsTr("Sample rate") }
            ComboBox { id: newRate; model: ["44100", "48000", "96000"]; currentIndex: 1 }
            Label { text: qsTr("Channels") }
            ComboBox { id: newChannels; model: [qsTr("Stereo"), qsTr("Mono")] }
        }
        onAccepted: { editor.newSound(parseInt(newRate.currentText), newChannels.currentIndex === 0 ? 2 : 1); win.zoomFit() }
    }

    Dialog {
        id: unsavedDialog
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        title: qsTr("Keep this sound?")
        Label { text: qsTr("%1 has changes that are not saved.").arg(editor.name) }
        footer: DialogButtonBox {
            Button { text: qsTr("Add to project media"); DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole; onClicked: { win.saveToMedia(false); win.closeConfirmed = true; unsavedDialog.close(); win.close() } }
            Button { text: qsTr("Close without saving"); DialogButtonBox.buttonRole: DialogButtonBox.DestructiveRole; onClicked: { win.closeConfirmed = true; unsavedDialog.close(); win.close() } }
            Button { text: qsTr("Cancel"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole; onClicked: unsavedDialog.close() }
        }
    }

    // Export: the format and its quality, then where to.
    Dialog {
        id: exportDialog
        objectName: "audioExportDialog"
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        title: qsTr("Save sound")
        width: 460
        readonly property var fmt: win.formatOf(prefs.format)
        ColumnLayout {
            anchors.fill: parent
            spacing: 8
            GridLayout {
                columns: 2
                columnSpacing: 10
                Label { text: qsTr("Format") }
                ComboBox {
                    id: formatBox
                    objectName: "audioFormat"
                    Layout.fillWidth: true
                    model: editor.formats
                    textRole: "name"
                    currentIndex: Math.max(0, editor.formats.findIndex(f => f.id === prefs.format))
                    onActivated: index => {
                        const f = editor.formats[index]
                        prefs.format = f.id
                        if (f.bits.length > 0 && f.bits.indexOf(prefs.bits) < 0) prefs.bits = f.bits[Math.min(1, f.bits.length - 1)]
                        if (f.bitrates.length > 0) prefs.kbps = f.defaultBitrate
                    }
                    delegate: ItemDelegate {
                        required property var modelData
                        required property int index
                        width: ListView.view.width
                        text: modelData.name + (modelData.available ? "" : qsTr(" (not in this build)"))
                        enabled: modelData.available
                    }
                }
                Label { text: exportDialog.fmt.lossless ? qsTr("Bit depth") : qsTr("Quality"); visible: depthBox.visible || rateBox.visible }
                ComboBox {
                    id: depthBox
                    visible: exportDialog.fmt.bits.length > 0
                    Layout.fillWidth: true
                    model: exportDialog.fmt.bits.map(b => b === 32 ? qsTr("32-bit float") : qsTr("%1-bit").arg(b))
                    currentIndex: Math.max(0, exportDialog.fmt.bits.indexOf(prefs.bits))
                    onActivated: index => prefs.bits = exportDialog.fmt.bits[index]
                }
                ComboBox {
                    id: rateBox
                    visible: exportDialog.fmt.bitrates.length > 0
                    Layout.fillWidth: true
                    model: exportDialog.fmt.bitrates.map(r => qsTr("%1 kbit/s").arg(r) + (r === exportDialog.fmt.defaultBitrate ? qsTr(" (recommended)") : ""))
                    currentIndex: Math.max(0, exportDialog.fmt.bitrates.indexOf(prefs.kbps > 0 ? prefs.kbps : exportDialog.fmt.defaultBitrate))
                    onActivated: index => prefs.kbps = exportDialog.fmt.bitrates[index]
                }
            }
            CheckBox {
                id: selectionOnlyBox
                text: qsTr("Only the selection")
                enabled: editor.hasSelection
                checked: false
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: "#8a8a90"
                text: qsTr("Project media files go to %1. The original file you opened is never overwritten.").arg(editor.mediaFolder)
            }
        }
        footer: DialogButtonBox {
            Button {
                objectName: "audioAddToMedia"
                text: qsTr("Add to project media")
                highlighted: true
                DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
                onClicked: { exportDialog.close(); win.saveToMedia(selectionOnlyBox.checked && editor.hasSelection) }
            }
            Button {
                text: qsTr("Save as file…")
                DialogButtonBox.buttonRole: DialogButtonBox.ApplyRole
                onClicked: { exportDialog.close(); saveDialog.selectionOnly = selectionOnlyBox.checked && editor.hasSelection; saveDialog.open() }
            }
            Button { text: qsTr("Cancel"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole; onClicked: exportDialog.close() }
        }
    }

    component Tool: ToolButton {
        property string iconName
        property string tip
        icon.source: Ui.icon(iconName)
        icon.color: enabled ? Ui.iconColor : Ui.iconDisabledColor
        display: AbstractButton.IconOnly
        focusPolicy: Qt.NoFocus
        ToolTip.visible: hovered
        ToolTip.delay: 400
        ToolTip.text: tip
    }
    component Divider: Rectangle { implicitWidth: 1; implicitHeight: 24; color: "#2c2c31" }
    component TimeBox: ColumnLayout {
        property string caption
        property string value
        spacing: 0
        Label { text: caption; font.pixelSize: 10; color: "#8a8a90" }
        Label { text: value; font.pixelSize: 15; font.family: "Consolas, monospace"; color: "#e4e4e7" }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // ---- Toolbar ----
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 40
                color: "#18181b"
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    spacing: 2
                    Tool { iconName: "new"; tip: qsTr("New sound (Ctrl+N)"); onClicked: newDialog.open(); enabled: !editor.recording }
                    Tool { iconName: "open"; tip: qsTr("Open a sound or video file (Ctrl+O), or drop one on this window"); onClicked: openDialog.open(); enabled: !editor.recording }
                    Tool {
                        objectName: "audioSaveToMedia"
                        iconName: "add-media"
                        tip: qsTr("Add to the project's media as %1 (Ctrl+S)").arg(win.formatOf(prefs.format).name)
                        enabled: editor.frames > 0 && !editor.recording
                        onClicked: win.saveToMedia(false)
                    }
                    Tool { iconName: "save-as"; tip: qsTr("Save: pick the format, then the project's media or a file (Ctrl+Shift+S)"); enabled: editor.frames > 0 && !editor.recording; onClicked: exportDialog.open() }
                    Divider {}
                    Tool { iconName: "undo"; tip: editor.canUndo ? qsTr("Undo %1 (Ctrl+Z)").arg(editor.undoText) : qsTr("Nothing to undo"); enabled: editor.canUndo; onClicked: editor.undo() }
                    Tool { iconName: "redo"; tip: editor.canRedo ? qsTr("Redo %1 (Ctrl+Y)").arg(editor.redoText) : qsTr("Nothing to redo"); enabled: editor.canRedo; onClicked: editor.redo() }
                    Divider {}
                    Tool { iconName: "cut"; tip: qsTr("Cut (Ctrl+X)"); enabled: editor.hasSelection && !editor.recording; onClicked: editor.cut() }
                    Tool { iconName: "copy"; tip: qsTr("Copy (Ctrl+C)"); enabled: editor.hasSelection; onClicked: editor.copy() }
                    Tool { iconName: "paste"; tip: qsTr("Paste over the selection or at the cursor (Ctrl+V)"); enabled: editor.hasClipboard && !editor.recording; onClicked: editor.paste() }
                    Tool { iconName: "mix-paste"; tip: qsTr("Mix paste: lay the clipboard over the sound at the cursor (Ctrl+Shift+V)"); enabled: editor.hasClipboard && !editor.recording; onClicked: editor.mixPaste() }
                    Tool { iconName: "delete"; tip: qsTr("Delete the selection; the two sides join with a %1 ms crossfade (Delete)").arg(editor.spliceFadeMs); enabled: editor.hasSelection && !editor.recording; onClicked: editor.deleteSelection() }
                    Tool { iconName: "crop"; tip: qsTr("Crop: keep only the selection (Ctrl+T)"); enabled: editor.hasSelection && !editor.recording; onClicked: editor.crop() }
                    Tool { iconName: "sound-off"; tip: qsTr("Silence the selection (Ctrl+L)"); enabled: editor.hasSelection && !editor.recording; onClicked: editor.silence() }
                    Tool { iconName: "duplicate"; tip: qsTr("Duplicate: the selection again right after it, for loops (Ctrl+D)"); enabled: editor.hasSelection && !editor.recording; onClicked: editor.duplicate() }
                    Divider {}
                    Tool { iconName: "zoom-in"; tip: qsTr("Zoom in (Ctrl+=, or Ctrl+wheel)"); onClicked: win.zoomAt(0.5, wave.width / 2) }
                    Tool { iconName: "zoom-out"; tip: qsTr("Zoom out (Ctrl+-)"); onClicked: win.zoomAt(2, wave.width / 2) }
                    Tool { iconName: "fit"; tip: qsTr("Show it all (Ctrl+F)"); onClicked: win.zoomFit() }
                    Tool { iconName: "zoom"; tip: qsTr("Zoom to the selection (Ctrl+E)"); enabled: editor.hasSelection; onClicked: win.zoomSelection() }
                    Tool { iconName: "taller"; tip: qsTr("Taller waveform, for quiet sound (Alt+wheel)"); onClicked: wave.gain = wave.gain * 2 }
                    Tool { iconName: "shorter"; tip: qsTr("Shorter waveform"); enabled: wave.gain > 1; onClicked: wave.gain = Math.max(1, wave.gain / 2) }
                    Item { Layout.fillWidth: true }
                    Tool {
                        iconName: "settings"
                        tip: qsTr("Editing options")
                        onClicked: optionsMenu.popup()
                        Menu {
                            id: optionsMenu
                            MenuItem {
                                text: qsTr("Crossfade cuts (%1 ms)").arg(editor.spliceFadeMs)
                                checkable: true
                                checked: editor.spliceFadeMs > 0
                                onToggled: editor.spliceFadeMs = checked ? 5 : 0
                            }
                            MenuItem { text: qsTr("Snap to beats"); checkable: true; checked: editor.snapToBeats; onToggled: editor.snapToBeats = checked }
                            MenuSeparator {}
                            Menu {
                                title: qsTr("Sample rate (%1 Hz)").arg(editor.rate)
                                Repeater {
                                    model: [22050, 32000, 44100, 48000, 88200, 96000]
                                    delegate: MenuItem {
                                        required property int modelData
                                        text: qsTr("%1 Hz").arg(modelData)
                                        checkable: true
                                        checked: editor.rate === modelData
                                        onTriggered: editor.setFormat(modelData, editor.channels)
                                    }
                                }
                            }
                            MenuItem { text: qsTr("Stereo"); checkable: true; checked: editor.channels === 2; onTriggered: editor.setFormat(editor.rate, 2) }
                            MenuItem { text: qsTr("Mono"); checkable: true; checked: editor.channels === 1; onTriggered: editor.setFormat(editor.rate, 1) }
                        }
                    }
                }
            }

            // ---- Transport and times ----
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 50
                color: "#141417"
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 10
                    spacing: 6
                    RoundButton {
                        objectName: "audioRecordButton"
                        implicitWidth: 40
                        implicitHeight: 40
                        icon.source: Ui.icon(editor.recording ? "stop" : "record")
                        icon.color: Ui.recordColor
                        focusPolicy: Qt.NoFocus
                        onClicked: recordPanel.toggle()
                        ToolTip.visible: hovered
                        ToolTip.text: editor.recording ? qsTr("Stop recording (R)") : qsTr("Record from the sources ticked on the Record tab, into the sound at the cursor (R)")
                    }
                    RoundButton {
                        objectName: "audioPlayButton"
                        implicitWidth: 40
                        implicitHeight: 40
                        enabled: editor.canPlay && editor.frames > 0 && !editor.recording
                        icon.source: Ui.icon(editor.playing ? "stop" : "play")
                        icon.color: !enabled ? Ui.iconDisabledColor : editor.playing ? Ui.stopColor : Ui.playColor
                        focusPolicy: Qt.NoFocus
                        onClicked: editor.togglePlay()
                        ToolTip.visible: hovered
                        ToolTip.text: !editor.canPlay ? qsTr("Playback is not available on this system yet")
                                    : editor.playing ? qsTr("Stop (Space)") : qsTr("Play the selection, or from the cursor (Space)")
                    }
                    Tool {
                        iconName: "loop"
                        tip: qsTr("Loop the selection (L)")
                        checkable: true
                        checked: editor.loop
                        onToggled: editor.loop = checked
                        icon.color: checked ? "#38bdf8" : Ui.iconColor
                    }
                    Divider {}
                    TimeBox { caption: editor.playing ? qsTr("Playing") : editor.recording ? qsTr("Recording") : qsTr("Cursor"); value: editor.timeText(editor.playing ? editor.playhead : editor.cursor) }
                    TimeBox { caption: qsTr("Selection"); value: editor.hasSelection ? editor.timeText(editor.selectionStart) + " – " + editor.timeText(editor.selectionEnd) : "–"; Layout.leftMargin: 10 }
                    TimeBox { caption: qsTr("Length"); value: editor.hasSelection ? editor.timeText(editor.selectionEnd - editor.selectionStart) : editor.timeText(editor.frames); Layout.leftMargin: 10 }
                    Item { Layout.fillWidth: true }
                    Label {
                        visible: editor.bpm > 0
                        text: qsTr("%1 BPM").arg(editor.bpm.toFixed(1))
                        color: "#f59e0b"
                        font.pixelSize: 15
                        font.bold: true
                    }
                    Label {
                        text: qsTr("%1 Hz · %2").arg(editor.rate).arg(editor.channels === 1 ? qsTr("Mono") : qsTr("Stereo"))
                        color: "#8a8a90"
                        Layout.leftMargin: 10
                    }
                }
            }

            // ---- Overview: the whole sound; drag to move the view ----
            WaveformView {
                id: overview
                objectName: "audioOverview"
                Layout.fillWidth: true
                implicitHeight: 44
                editor: editor
                overview: true
                windowStart: win.viewStart
                windowEnd: win.viewStart + win.viewFrames
                MouseArea {
                    anchors.fill: parent
                    function moveTo(x) { win.viewStart = overview.frameAt(x) - win.viewFrames / 2; win.clampView() }
                    onPressed: mouse => moveTo(mouse.x)
                    onPositionChanged: mouse => { if (pressed) moveTo(mouse.x) }
                }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: "#2c2c31" }

            // ---- The waveform ----
            WaveformView {
                id: wave
                objectName: "audioWaveform"
                Layout.fillWidth: true
                Layout.fillHeight: true
                editor: editor
                viewStart: win.viewStart
                framesPerPixel: win.fpp
                onWidthChanged: if (editor.frames > 0 && win.fpp * width > editor.frames * 1.25) win.zoomFit()

                Label {
                    anchors.centerIn: parent
                    visible: editor.frames === 0 && !editor.recording
                    horizontalAlignment: Text.AlignHCenter
                    color: "#8a8a90"
                    text: qsTr("Press R to record, open a file (Ctrl+O), drop one here,\nor make a tone or a click track from Generate on the Effects tab.")
                }

                MouseArea {
                    id: waveMouse
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    hoverEnabled: true
                    cursorShape: Qt.IBeamCursor
                    property real anchor: 0
                    property bool dragging: false
                    readonly property real slack: 6 * win.fpp
                    function at(x) { return Math.max(0, Math.min(editor.frames, editor.snap(wave.frameAt(x), slack))) }
                    onPressed: mouse => {
                        if (mouse.button === Qt.RightButton) { editMenu.popup(); return }
                        wave.forceActiveFocus()
                        const f = at(mouse.x)
                        if (mouse.modifiers & Qt.ShiftModifier) {
                            const a = editor.hasSelection ? (Math.abs(f - editor.selectionStart) < Math.abs(f - editor.selectionEnd) ? editor.selectionEnd : editor.selectionStart) : editor.cursor
                            anchor = a
                            editor.select(a, f)
                        } else {
                            anchor = f
                            editor.cursor = f
                        }
                        dragging = true
                    }
                    onPositionChanged: mouse => {
                        if (!dragging || !pressed) return
                        // Scroll when dragging past an edge.
                        if (mouse.x > width - 8) win.viewStart += win.fpp * 20
                        else if (mouse.x < 8) win.viewStart = Math.max(0, win.viewStart - win.fpp * 20)
                        editor.select(anchor, at(mouse.x))
                    }
                    onReleased: {
                        dragging = false
                        if (editor.playing && !editor.hasSelection) editor.playFrom(editor.cursor)
                    }
                    onDoubleClicked: mouse => {
                        if (editor.beats.length > 0) editor.selectBeat(wave.frameAt(mouse.x), beatsPanel.barMode ? prefs.barBeats : 1)
                        else editor.selectAll()
                    }
                    onWheel: wheel => {
                        if (wheel.modifiers & Qt.ControlModifier) {
                            win.zoomAt(wheel.angleDelta.y > 0 ? 0.8 : 1.25, wheel.x)
                        } else if (wheel.modifiers & Qt.AltModifier) {
                            const d = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.angleDelta.x
                            wave.gain = Math.max(1, wave.gain * (d > 0 ? 1.25 : 0.8))
                        } else {
                            const d = wheel.angleDelta.x !== 0 ? wheel.angleDelta.x : wheel.angleDelta.y
                            win.viewStart = Math.max(0, win.viewStart - d / 120 * win.viewFrames * 0.1)
                            win.clampView()
                        }
                    }
                }
                Menu {
                    id: editMenu
                    MenuItem { text: qsTr("Cut"); enabled: editor.hasSelection; onTriggered: editor.cut() }
                    MenuItem { text: qsTr("Copy"); enabled: editor.hasSelection; onTriggered: editor.copy() }
                    MenuItem { text: qsTr("Paste"); enabled: editor.hasClipboard; onTriggered: editor.paste() }
                    MenuItem { text: qsTr("Mix paste"); enabled: editor.hasClipboard; onTriggered: editor.mixPaste() }
                    MenuItem { text: qsTr("Delete"); enabled: editor.hasSelection; onTriggered: editor.deleteSelection() }
                    MenuItem { text: qsTr("Crop to selection"); enabled: editor.hasSelection; onTriggered: editor.crop() }
                    MenuItem { text: qsTr("Silence"); enabled: editor.hasSelection; onTriggered: editor.silence() }
                    MenuItem { text: qsTr("Duplicate"); enabled: editor.hasSelection; onTriggered: editor.duplicate() }
                    MenuSeparator {}
                    MenuItem { text: qsTr("Select all"); onTriggered: editor.selectAll() }
                    MenuItem { text: qsTr("Add selection to project media"); enabled: editor.hasSelection; onTriggered: win.saveToMedia(true) }
                }
            }
            ScrollBar {
                id: hbar
                Layout.fillWidth: true
                orientation: Qt.Horizontal
                policy: ScrollBar.AlwaysOn
                size: editor.frames > 0 ? Math.min(1, win.viewFrames / editor.frames) : 1
                position: editor.frames > 0 ? win.viewStart / editor.frames : 0
                onPositionChanged: if (pressed) { win.viewStart = position * editor.frames; win.clampView() }
            }

            // ---- Status ----
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 24
                color: "#18181b"
                Label {
                    objectName: "audioStatus"
                    anchors.verticalCenter: parent.verticalCenter
                    x: 8
                    width: parent.width - 16
                    elide: Text.ElideRight
                    // An error first, then the last thing done here, then the editor's own news.
                    text: editor.error !== "" ? editor.error : win.note !== "" ? win.note : editor.status
                    color: editor.error !== "" ? "#f87171" : "#a1a1aa"
                }
            }
        }

        Rectangle { Layout.fillHeight: true; implicitWidth: 1; color: "#2c2c31" }

        // ---- Side panel: sources (recording), effects, beats ----
        ColumnLayout {
            Layout.fillHeight: true
            Layout.preferredWidth: 340
            Layout.maximumWidth: 340
            spacing: 0
            TabBar {
                id: panelTabs
                objectName: "audioPanelTabs"
                Layout.fillWidth: true
                currentIndex: prefs.sidePanel
                onCurrentIndexChanged: prefs.sidePanel = currentIndex
                TabButton { text: qsTr("Sources"); icon.source: Ui.icon("mic"); icon.color: Ui.iconColor }
                TabButton { text: qsTr("Effects"); icon.source: Ui.icon("effects"); icon.color: Ui.iconColor }
                TabButton { text: qsTr("Beats"); icon.source: Ui.icon("beat"); icon.color: Ui.iconColor }
            }
            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: panelTabs.currentIndex

                // ---- Sources: what to record from ----
                ColumnLayout {
                    id: recordPanel
                    spacing: 6
                    // Ticked sources, by id, "|" between; kept between runs.
                    property var picked: prefs.recordSources === "" ? [] : prefs.recordSources.split("|")
                    property var gains: ({})
                    property var pans: ({})
                    function toggle() {
                        if (editor.recording) { editor.stopRecording(); return }
                        let ids = picked.filter(id => editor.sources.some(s => s.id === id))
                        if (ids.length === 0) {
                            const mic = editor.sources.find(s => !s.system && s.isDefault) || editor.sources.find(s => !s.system)
                            if (mic) ids = [mic.id]
                        }
                        if (editor.startRecording(ids, prefs.recordMode, gains, pans)) panelTabs.currentIndex = 0
                    }
                    Component.onCompleted: editor.refreshSources()

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.margins: 8
                        Label { text: qsTr("Record from"); font.bold: true; Layout.fillWidth: true }
                        Tool { iconName: "refresh"; tip: qsTr("Look for sources again (a microphone just plugged in)"); enabled: !editor.recording; onClicked: editor.refreshSources() }
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.leftMargin: 8
                        Layout.rightMargin: 8
                        wrapMode: Text.WordWrap
                        color: "#8a8a90"
                        font.pixelSize: 11
                        text: qsTr("Tick one or more: they record together, mixed into one take. Pan two microphones apart for a stereo pair.")
                    }
                    ListView {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: editor.sources
                        spacing: 2
                        ScrollBar.vertical: ScrollBar {}
                        // Grouped: speakers and mixes, other inputs, microphones, webcams.
                        section.property: "kind"
                        section.delegate: Label {
                            required property string section
                            width: ListView.view.width
                            leftPadding: 8
                            topPadding: 6
                            bottomPadding: 2
                            font.pixelSize: 11
                            font.bold: true
                            color: "#a1a1aa"
                            text: ({ speakers: qsTr("Speakers"), mix: qsTr("Mixes"), input: qsTr("Other inputs"),
                                     mic: qsTr("Microphones"), webcam: qsTr("Webcams") })[section] || section
                        }
                        delegate: Rectangle {
                            id: srcRow
                            required property var modelData
                            readonly property bool on: recordPanel.picked.indexOf(modelData.id) >= 0
                            readonly property real level: {
                                for (const l of editor.levels) if (l.id === modelData.id) return l.level
                                return 0
                            }
                            width: ListView.view.width
                            height: srcCol.implicitHeight + 10
                            color: on ? "#1f2a33" : "transparent"
                            radius: 4
                            ColumnLayout {
                                id: srcCol
                                x: 6
                                y: 5
                                width: parent.width - 12
                                spacing: 2
                                CheckBox {
                                    Layout.fillWidth: true
                                    text: srcRow.modelData.name + (srcRow.modelData.system ? qsTr(" (computer sound)") : "")
                                    checked: srcRow.on
                                    enabled: !editor.recording
                                    onToggled: {
                                        const p = recordPanel.picked.filter(id => id !== srcRow.modelData.id)
                                        if (checked) p.push(srcRow.modelData.id)
                                        prefs.recordSources = p.join("|")
                                    }
                                }
                                // Level: green, amber over -12 dB, red near clipping.
                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: 6
                                    radius: 3
                                    color: "#27272a"
                                    visible: srcRow.on
                                    Rectangle {
                                        readonly property real db: srcRow.level > 0 ? 20 * Math.log10(srcRow.level) : -60
                                        width: parent.width * Math.max(0, Math.min(1, (db + 60) / 60))
                                        height: parent.height
                                        radius: 3
                                        color: db > -1 ? "#ef4444" : db > -12 ? "#f59e0b" : "#22c55e"
                                    }
                                }
                                RowLayout {
                                    visible: srcRow.on
                                    Layout.fillWidth: true
                                    Label { text: qsTr("Level"); color: "#a1a1aa"; font.pixelSize: 11 }
                                    Slider {
                                        Layout.fillWidth: true
                                        from: -24; to: 24; stepSize: 0.5
                                        value: recordPanel.gains[srcRow.modelData.id] || 0
                                        enabled: !editor.recording
                                        onMoved: { const g = Object.assign({}, recordPanel.gains); g[srcRow.modelData.id] = value; recordPanel.gains = g }
                                        ToolTip.visible: hovered || pressed
                                        ToolTip.text: qsTr("%1 dB").arg(value.toFixed(1))
                                    }
                                    Label { text: editor.channels === 2 ? qsTr("Pan") : ""; color: "#a1a1aa"; font.pixelSize: 11 }
                                    Slider {
                                        visible: editor.channels === 2
                                        Layout.preferredWidth: 80
                                        from: -1; to: 1; stepSize: 0.05
                                        value: recordPanel.pans[srcRow.modelData.id] || 0
                                        enabled: !editor.recording
                                        onMoved: { const p = Object.assign({}, recordPanel.pans); p[srcRow.modelData.id] = value; recordPanel.pans = p }
                                        ToolTip.visible: hovered || pressed
                                        ToolTip.text: value === 0 ? qsTr("Centre") : value < 0 ? qsTr("%1% left").arg(Math.round(-value * 100)) : qsTr("%1% right").arg(Math.round(value * 100))
                                    }
                                }
                            }
                        }
                    }
                    Label {
                        visible: editor.sources.length === 0
                        Layout.fillWidth: true
                        Layout.margins: 8
                        wrapMode: Text.WordWrap
                        color: "#8a8a90"
                        text: qsTr("No sound sources found.")
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.margins: 8
                        spacing: 2
                        RadioButton { text: qsTr("Insert at the cursor (pushes the rest later)"); checked: prefs.recordMode === "insert"; enabled: !editor.recording; onToggled: if (checked) prefs.recordMode = "insert" }
                        RadioButton { text: qsTr("Record over (punch in from the cursor)"); checked: prefs.recordMode === "replace"; enabled: !editor.recording; onToggled: if (checked) prefs.recordMode = "replace" }
                    }
                    Button {
                        objectName: "audioRecordPanelButton"
                        Layout.fillWidth: true
                        Layout.margins: 8
                        text: editor.recording ? qsTr("Stop recording (R)") : qsTr("Record (R)")
                        icon.source: Ui.icon(editor.recording ? "stop" : "record")
                        icon.color: Ui.recordColor
                        onClicked: recordPanel.toggle()
                    }
                }

                AudioEffectsPanel {
                    id: effectsPanel
                    editor: editor
                }

                // ---- Beats ----
                ColumnLayout {
                    id: beatsPanel
                    spacing: 6
                    property bool barMode: false
                    function find() { editor.detectBeats(prefs.sensitivity, prefs.minBpm, prefs.maxBpm) }
                    Label {
                        Layout.fillWidth: true
                        Layout.margins: 8
                        wrapMode: Text.WordWrap
                        color: "#8a8a90"
                        font.pixelSize: 11
                        text: qsTr("Finds the tempo and every beat (in the selection, or all of it). Then double-click to select a beat, snap edits to beats, and slice loops for a game.")
                    }
                    GridLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 8
                        Layout.rightMargin: 8
                        columns: 3
                        Label { text: qsTr("Sensitivity") }
                        Slider { Layout.fillWidth: true; from: 0; to: 1; value: prefs.sensitivity; onMoved: prefs.sensitivity = value }
                        Label { text: Math.round(prefs.sensitivity * 100) + "%"; Layout.preferredWidth: 40 }
                        Label { text: qsTr("Tempo from") }
                        SpinBox { from: 30; to: 250; value: prefs.minBpm; editable: true; onValueModified: prefs.minBpm = value }
                        Label { text: qsTr("BPM") }
                        Label { text: qsTr("to") }
                        SpinBox { from: 60; to: 400; value: prefs.maxBpm; editable: true; onValueModified: prefs.maxBpm = value }
                        Label { text: qsTr("BPM") }
                    }
                    Button {
                        objectName: "audioFindBeats"
                        Layout.fillWidth: true
                        Layout.leftMargin: 8
                        Layout.rightMargin: 8
                        text: qsTr("Find beats (B)")
                        icon.source: Ui.icon("beat")
                        icon.color: "#f59e0b"
                        enabled: editor.frames > 0 && !editor.recording
                        onClicked: beatsPanel.find()
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.leftMargin: 8
                        visible: editor.beats.length > 0 || editor.onsets.length > 0
                        text: editor.bpm > 0 ? qsTr("%1 BPM · %2 beats · %3 hits").arg(editor.bpm.toFixed(1)).arg(editor.beats.length).arg(editor.onsets.length)
                                             : qsTr("No steady beat · %1 hits").arg(editor.onsets.length)
                        color: "#f59e0b"
                    }
                    CheckBox { Layout.leftMargin: 8; text: qsTr("Snap the cursor and selection to beats"); checked: editor.snapToBeats; onToggled: editor.snapToBeats = checked }
                    RowLayout {
                        Layout.leftMargin: 8
                        Layout.rightMargin: 8
                        CheckBox { id: barBox; text: qsTr("Double-click selects a bar of"); checked: beatsPanel.barMode; onToggled: beatsPanel.barMode = checked }
                        SpinBox { from: 1; to: 32; value: prefs.barBeats; enabled: barBox.checked; onValueModified: prefs.barBeats = value }
                    }
                    Button {
                        Layout.fillWidth: true
                        Layout.leftMargin: 8
                        Layout.rightMargin: 8
                        text: qsTr("Select the beat at the cursor")
                        enabled: editor.beats.length > 0
                        onClicked: editor.selectBeat(editor.cursor, beatsPanel.barMode ? prefs.barBeats : 1)
                    }
                    Button {
                        Layout.fillWidth: true
                        Layout.leftMargin: 8
                        Layout.rightMargin: 8
                        text: qsTr("Delay in time with the beat")
                        enabled: editor.bpm > 0
                        onClicked: { effectsPanel.choose("delay", { bpm: Math.round(editor.bpm) }); panelTabs.currentIndex = 1 }
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Opens the Delay effect set to this tempo")
                    }
                    Button {
                        objectName: "audioSaveSlices"
                        Layout.fillWidth: true
                        Layout.leftMargin: 8
                        Layout.rightMargin: 8
                        text: qsTr("Slice at beats into project media")
                        enabled: editor.beats.length > 0
                        onClicked: {
                            const f = win.formatOf(prefs.format)
                            const paths = editor.saveSlices(f.available ? f.id : "wav", prefs.bits, prefs.kbps)
                            if (paths.length > 0) win.project.stageFiles(paths)
                        }
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("One file for each beat of the selection (or of it all), added to the Media palette: loops and one-shots")
                    }
                    Button {
                        Layout.fillWidth: true
                        Layout.leftMargin: 8
                        Layout.rightMargin: 8
                        text: qsTr("Clear beats")
                        enabled: editor.beats.length > 0 || editor.onsets.length > 0
                        onClicked: editor.clearBeats()
                    }
                    Item { Layout.fillHeight: true }
                }
            }
        }
    }
    onVisibleChanged: if (visible && editor.frames > 0) Qt.callLater(zoomFit)
}
