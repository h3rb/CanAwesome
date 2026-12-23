// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The recorder: pick what to record, record, and get the file. One recording at a time.
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl
import QtQuick.Layouts
import QtCore
import QtQuick.Dialogs
import CanAwesome

Pane {
    id: page
    signal openInEditor(string path)
    // Where finished recordings go, and whose command bus gets record.start / record.stop.
    property ProjectController project: null
    // The playhead on the Editor tab, in seconds: where "Insert at the cursor frame" puts a recording.
    property real cursorSeconds: 0
    // Only the Record strip shows, and the window shrinks to it (the toggle at the strip's top right).
    property bool collapsed: false

    padding: collapsed ? 0 : 16
    background: Rectangle { color: "#18181b" }

    RecorderController {
        id: rec
        objectName: "recorder"
        project: page.project
        replayDelay: replayDelayBox.value
        onRecordingFinished: path => {
            // Stop in instant replay with no replay saved kept the last stretch: it goes on the timeline (even
            // when Save Replay will says Collected Media) and opens on the Editor tab, as a recording would.
            // A replay saved while recording goes on is placed as Save Replay will says, and the tab stays.
            const keptOnStop = rec.lastReplayTrigger === "stop" && path === rec.lastFile
            const where = keptOnStop && whenStoppedBox.currentValue === "media" ? "end" : whenStoppedBox.currentValue
            if (page.project !== null && !page.project.hasMedia(path))
                page.project.placeRecording(path, where, page.cursorSeconds)
            if (keptOnStop) {
                page.editAfterStop = false
                page.showWindow()
                page.openInEditor(path)
            } else if (page.editAfterStop && !rec.replay) {
                page.editAfterStop = false
                page.showWindow()
                page.openInEditor(path)
            }
        }
        onRecordingChanged: if (!recording && !saving) Qt.callLater(() => { page.editAfterStop = false })
    }

    function clock(seconds) {
        const s = Math.max(0, Math.floor(seconds))
        const h = Math.floor(s / 3600), m = Math.floor(s / 60) % 60
        return (h > 0 ? h + ":" : "") + String(m).padStart(2, "0") + ":" + String(s % 60).padStart(2, "0")
    }

    // The region picked, [x, y, width, height] in physical virtual-desktop pixels (on any display, or across
    // several), or [] when none is picked yet.
    property var region: []
    property bool startAfterPick: false

    // The Qt screen showing a display. Qt names screens by monitor model and capture by device, so they are
    // matched by where they are (identical monitors share a model name).
    function screenFor(display) {
        const screens = Qt.application.screens
        const i = display ? ScreenMarks.screenAt(display.x + 1, display.y + 1) : -1
        return i >= 0 ? screens[i] : screens.length > 0 ? screens[0] : null
    }

    // Opens the region picker over every active display, its hint on the one chosen in the Display box.
    function chooseRegion() {
        regionPicker.open()
    }

    function regionTouches(i) {
        const d = rec.displays[i], r = page.region
        return d !== undefined && r.length === 4 && r[0] < d.x + d.width && d.x < r[0] + r[2] && r[1] < d.y + d.height && d.y < r[1] + r[3]
    }

    // The index in rec.displays of the display holding most of a region, or -1.
    function displayForRegion(r) {
        let best = -1, bestArea = 0
        for (let i = 0; i < rec.displays.length; ++i) {
            const d = rec.displays[i]
            const w = Math.min(r[0] + r[2], d.x + d.width) - Math.max(r[0], d.x)
            const h = Math.min(r[1] + r[3], d.y + d.height) - Math.max(r[1], d.y)
            if (w > 0 && h > 0 && w * h > bestArea) {
                best = i
                bestArea = w * h
            }
        }
        return best
    }

    function selectedMics() {
        const ids = []
        for (let i = 0; i < micRepeater.count; ++i) {
            const box = micRepeater.itemAt(i)
            if (box.checked) ids.push(box.deviceId)
        }
        return ids
    }

    function selectedCameras() {
        const ids = []
        for (let i = 0; i < cameraRepeater.count; ++i) {
            const box = cameraRepeater.itemAt(i)
            if (box.checked) ids.push(box.deviceId)
        }
        return ids
    }

    // Whether a webcam was ticked last time: by id; before several could be picked, the one chosen was kept by name.
    function cameraWasChosen(camera) {
        if (saved.cameras !== "") {
            try { return JSON.parse(saved.cameras).indexOf(camera.id) >= 0 } catch (e) { return false }
        }
        return saved.camera !== "" && camera.label === saved.camera
    }

    // Before-recording preferences, kept between runs.
    Settings {
        id: saved
        category: "recorder"
        property alias countdown: countdownBox.checked
        property alias countdownSeconds: countdownSeconds.value
        property alias collapsed: page.collapsed
        property bool minimize: false        // before the control deck: minimize while recording (read once)
        property string whileRecording: "unset" // "open", "deck" or "minimize"
        property string startOff: "{}" // the sources to start switched off, as a JSON object of keys
        property string startVolume: "{}" // the audio sources' volumes to start at, by key (1 when missing)
        property bool addToTimeline: true   // before "When I stop" was a choice (read once)
        property int whenStopped: -1        // the index in whenStoppedBox; -1 until picked
        property alias fps: fpsBox.currentIndex
        property alias systemAudio: systemAudio.checked
        property alias format: formatBox.currentIndex
        property alias replay: replayBox.checked
        property alias replayLength: replayLength.currentIndex
        property alias replayDelay: replayDelayBox.value
        property string source: "display"
        // Microphone ids, comma-separated; empty until the first recording, when the default microphone is used.
        property string microphones: ""
        property string camera: ""   // the one webcam chosen, by name, before several could be (read once)
        property string cameras: ""  // webcam ids as a JSON array; empty until the first recording
        property alias dimRegion: dimBox.checked
        property alias outlineWindow: outlineBox.checked
        property bool showFaceLamp: false
    }

    // What to record, as the radio buttons show it.
    function sourceKind() {
        return sourceRegion.checked ? "region" : sourceWindow.checked ? "window" : sourceNone.checked ? "none" : "display"
    }

    // Remembers the choices that are not plain properties: the source, which microphones, which webcams.
    function remember() {
        saved.source = sourceKind()
        saved.microphones = selectedMics().join(",")
        saved.cameras = JSON.stringify(selectedCameras())
    }

    // The settings and the peripherals side by side, when the window is wide enough for both.
    readonly property bool wideForm: formScroll.availableWidth >= settingsGrid.implicitWidth + peripheralsColumn.implicitWidth + 40

    // How many webcams are ticked, for the bandwidth note.
    property int selectedCameraCount: 0
    function countCameras() { selectedCameraCount = selectedCameras().length }

    // The refresh rate of the display being recorded, or 0 when it is not a display.
    readonly property real displayHz: (sourceDisplay.checked || sourceRegion.checked) && displayBox.currentIndex >= 0
                                      && displayBox.currentIndex < rec.displays.length
                                      ? rec.displays[displayBox.currentIndex].refreshHz : 0

    // What happens to this window while recording: "open" leaves it be (the Record strip has the controls),
    // "deck" puts the control deck in its place, "minimize" minimizes it. Always one of the three.
    property string whileRecording: saved.whileRecording === "deck" || saved.whileRecording === "minimize" ? saved.whileRecording
                                    : saved.whileRecording === "unset" && saved.minimize ? "minimize" : "open"
    function pickWhileRecording(mode) {
        page.whileRecording = mode
        saved.whileRecording = mode
    }

    // The sources to start switched off, by key ("screen", "system", "mic:<id>", "webcam:<id>").
    property var startOff: { try { return JSON.parse(saved.startOff) } catch (e) { return {} } }
    function setStartOff(key, off) {
        const next = Object.assign({}, page.startOff)
        if (off) next[key] = true
        else delete next[key]
        page.startOff = next
        saved.startOff = JSON.stringify(next)
    }
    // The volume each microphone and computer audio starts at, by the same keys, set on the strip before recording.
    property var startVolume: { try { return JSON.parse(saved.startVolume) } catch (e) { return {} } }
    function setStartVolume(key, v) {
        const next = Object.assign({}, page.startVolume)
        if (Math.abs(v - 1) < 0.001) delete next[key]
        else next[key] = v
        page.startVolume = next
        saved.startVolume = JSON.stringify(next)
    }

    // What the Record strip shows before recording: the screen source, the ticked webcams and microphones,
    // and computer audio. Ticking a box bumps sourcesRev, so this follows the form.
    property int sourcesRev: 0
    readonly property var plannedSources: {
        page.sourcesRev
        const list = []
        if (!sourceNone.checked) {
            // Read here so the name follows them.
            void [sourceDisplay.checked, sourceRegion.checked, sourceWindow.checked, displayBox.currentIndex, windowBox.currentIndex, page.region]
            list.push({ key: "screen", kind: "screen", name: page.screenLabel() })
        }
        for (let i = 0; i < cameraRepeater.count; ++i) {
            const box = cameraRepeater.itemAt(i)
            if (box && box.checked) list.push({ key: "webcam:" + box.deviceId, kind: "webcam", name: box.text })
        }
        for (let i = 0; i < micRepeater.count; ++i) {
            const box = micRepeater.itemAt(i)
            if (box && box.checked) list.push({ key: "mic:" + box.deviceId, kind: "mic", name: box.text })
        }
        if (systemAudio.checked) list.push({ key: "system", kind: "system", name: qsTr("Computer audio") })
        return list
    }
    // Before recording, the strip's meters hear the microphones and computer audio that start on. The devices are
    // held only while this tab is showing, and let go after ten minutes with nobody at it: an open microphone
    // shows as in use, and can keep the computer from going to sleep.
    readonly property bool metersShowing: visible && !rec.recording && Window.window !== null && Window.window.visible
                                          && Window.window.visibility !== Window.Minimized
    property bool metersRested: false
    function wakeMeters() {
        page.metersRested = false
        metersRest.restart()
    }
    onMetersShowingChanged: page.wakeMeters()
    onPlannedSourcesChanged: page.wakeMeters()
    Timer { id: metersRest; interval: 600000; running: true; onTriggered: page.metersRested = true }
    HoverHandler { onPointChanged: page.wakeMeters() }
    Connections {
        target: page.Window.window
        function onActiveChanged() { page.wakeMeters() }
    }
    // The capture device behind a planned source.
    function audioDevice(plan) {
        return plan.kind === "system" ? "default-system" : plan.kind === "mic" ? plan.key.substring(4) : ""
    }
    SourceLevels {
        id: sourceLevels
        objectName: "sourceLevels"
        sources: page.metersShowing && !page.metersRested
                 ? page.plannedSources.filter(p => page.audioDevice(p) !== "" && page.startOff[p.key] !== true).map(p => page.audioDevice(p)) : []
    }
    // A planned source's level at the volume it starts at, as the recording would have it.
    function plannedLevel(plan) {
        const db = sourceLevels.levels[page.audioDevice(plan)]
        const v = page.startVolume[plan.key] !== undefined ? page.startVolume[plan.key] : 1
        return db === undefined || v <= 0 ? -120 : Math.min(0, db + 20 * Math.log10(v))
    }

    // The screen's name while recording, fixed when Record is pressed.
    property string recordingScreenLabel: qsTr("Screen")

    // Switches off the sources picked to start off, once the recording has its tracks (in the session's
    // order: screen, the webcams that started, microphones, computer audio).
    function applyStartOff(plan) {
        const tracks = rec.tracks
        let cam = 0, mic = 0
        const cams = plan.filter(p => p.kind === "webcam"), mics = plan.filter(p => p.kind === "mic")
        for (let i = 0; i < tracks.length; ++i) {
            const t = tracks[i]
            let key = ""
            if (t.kind === "screen") key = "screen"
            else if (t.kind === "system") key = "system"
            else if (t.kind === "mic") key = mic < mics.length ? mics[mic++].key : ""
            else if (t.kind === "webcam") {
                // A webcam that would not start has no track: skip to the one this track is named after.
                while (cam < cams.length && cams[cam].name !== t.title && cams[cam].name.indexOf(t.title + " (") !== 0) ++cam
                key = cam < cams.length ? cams[cam++].key : ""
            }
            if (key !== "" && page.startOff[key] === true) rec.setTrackOn(i, false)
            if (key !== "" && page.startVolume[key] !== undefined) rec.setTrackVolume(i, page.startVolume[key])
        }
    }

    // Brings the window back once the file is closed, if it was minimized or reduced to the deck for it.
    property bool minimizedForRecording: false
    property bool deckShown: false
    // Stop and edit was pressed: the finished recording opens on the Editor tab.
    property bool editAfterStop: false
    Connections {
        target: rec
        function onRecordingChanged() {
            if (rec.recording) return
            // The window comes back before the deck goes, so there is always a window showing.
            if (page.minimizedForRecording) {
                page.minimizedForRecording = false
                page.showWindow()
            }
            page.deckShown = false
        }
    }

    function stopAndEdit() {
        if (!rec.recording) return
        page.editAfterStop = true
        rec.stop()
    }

    // The screen source as the control deck names it.
    function screenLabel() {
        if (sourceWindow.checked && windowBox.currentIndex >= 0 && windowBox.currentIndex < rec.windows.length)
            return rec.windows[windowBox.currentIndex].label
        if (sourceRegion.checked)
            return page.region.length === 4 ? qsTr("Region %1×%2").arg(page.region[2]).arg(page.region[3]) : qsTr("Region")
        if (displayBox.currentIndex >= 0 && displayBox.currentIndex < rec.displays.length)
            return qsTr("Display %1").arg(rec.displays[displayBox.currentIndex].index + 1)
        return qsTr("Screen")
    }

    property var pendingConfig: null

    // The face lamp. Record shows it when Show Face Lamp is ticked, before the count down so the light is there from
    // the first frame; with Keep Open off (its right-click menu) it closes when the recording ends.
    FaceLampWindow { id: faceLamp }
    // This press of Record opened it, for a count down that is then cancelled.
    property bool lampOpenedForRecord: false
    function lampForRecording() {
        if (!saved.showFaceLamp) {
            // Not ticked, but the lamp may be showing (opened with Configure): it stays as it is, and the tick box too.
            return
        }
        if (faceLamp.visible) return
        faceLamp.open(false)
        page.lampOpenedForRecord = true
    }
    function lampAfterRecording() {
        page.lampOpenedForRecord = false
        if (!faceLamp.keepOpen) faceLamp.close()
    }
    // The main window has closed. The lamp, the control deck and the marks on the desktop are windows of their own,
    // and any one left showing would keep CanAwesome running with nothing to close it by.
    property bool closing: false
    function closeWindows() {
        page.closing = true
        faceLamp.close()
    }
    Connections {
        target: rec
        // Here for recordings started without the button too (record.start).
        function onRecordingChanged() {
            if (rec.recording) page.lampForRecording()
            else page.lampAfterRecording()
        }
    }

    function begin(config) {
        const plan = page.plannedSources
        page.recordingScreenLabel = page.screenLabel()
        if (!rec.start(config)) {
            if (page.lampOpenedForRecord) page.lampAfterRecording()
            return
        }
        page.applyStartOff(plan)
        if (page.whileRecording === "deck") {
            controlDeck.screenLabel = page.recordingScreenLabel
            page.deckShown = true
        }
        // The deck takes the window's place (gone from the taskbar too); minimize only shrinks it.
        if (page.whileRecording === "deck" || page.whileRecording === "minimize") {
            page.minimizedForRecording = true
            if (page.whileRecording === "deck") page.Window.window.hide()
            else page.Window.window.showMinimized()
        }
    }

    function toggle() {
        if (countdown.running) {
            countdown.cancel()
            page.pendingConfig = null
            if (page.lampOpenedForRecord) page.lampAfterRecording()
            return
        }
        if (rec.recording) {
            rec.stop()
            return
        }
        const target = sourceRegion.checked ? "region" : sourceDisplay.checked ? "display" : sourceWindow.checked ? "window" : "none"
        if (sourceRegion.checked && page.region.length !== 4) {
            page.startAfterPick = true
            page.chooseRegion()
            return
        }
        page.remember()
        const config = {
            target: target,
            display: displayBox.currentIndex >= 0 ? rec.displays[displayBox.currentIndex].index : 0,
            region: sourceRegion.checked ? page.region : [],
            window: windowBox.currentIndex >= 0 && rec.windows.length > 0 ? rec.windows[windowBox.currentIndex].handle : "0",
            fps: parseInt(fpsBox.currentText),
            microphones: selectedMics(),
            systemAudio: systemAudio.checked,
            cameras: selectedCameras(),
            format: formatBox.currentText,
            replay: replayBox.checked ? replayLength.currentValue : 0
        }
        if (!countdownBox.checked) {
            page.begin(config)
            return
        }
        page.pendingConfig = config
        page.lampForRecording()
        countdown.targetScreen = target === "none" ? page.Window.window.screen
                                                   : page.screenFor(rec.displays[Math.max(0, displayBox.currentIndex)])
        countdown.seconds = countdownSeconds.value
        countdown.start()
    }

    // The teleprompter: its settings live in the project file (ProjectController.teleprompter); a project
    // without them starts from the preferred ones (Save as Preferred), else from the defaults.
    property var prompter: ({})
    Settings {
        id: promptPrefs
        category: "teleprompter"
        property string preferred: ""
    }
    function prompterDefaults() {
        const found = Teleprompter.prompterDisplay()
        // The first time, on a prompter's own screen (such as the Elgato Prompter): full screen there, mirrored for
        // its glass. Else a window near the top of the main display.
        return found >= 0 ? { display: found, fullScreen: true, mirror: true, flip: false, speed: 4, fontSize: 56, follow: true }
                          : { fullScreen: false, mirror: false, flip: false, speed: 4, fontSize: 56, follow: true }
    }
    // Where the window is and how it reads: what Save as Preferred keeps (not the script).
    function prompterPlace() {
        const place = teleprompter.windowedPlace()
        return { x: place.x, y: place.y, width: place.width, height: place.height,
                 fullScreen: teleprompter.fullScreen, mirror: page.prompter.mirror === true,
                 flip: page.prompter.flip === true, speed: teleprompter.speed, fontSize: teleprompter.fontSize,
                 follow: page.prompter.follow !== false }
    }
    function setPrompter(changes) {
        const next = Object.assign({}, page.prompter, changes)
        page.prompter = next
        if (page.project !== null) page.project.setTeleprompter(next)
    }
    function loadPrompter() {
        let p = page.project !== null ? page.project.teleprompter() : ({})
        if (Object.keys(p).length === 0) {
            p = page.prompterDefaults()
            if (promptPrefs.preferred !== "") {
                try { p = Object.assign(p, JSON.parse(promptPrefs.preferred)) } catch (e) {}
            }
        }
        page.prompter = p
        teleprompter.speed = p.speed || 4
        teleprompter.fontSize = p.fontSize || 56
        if (p.width > 0 && p.height > 0) {
            teleprompter.width = p.width
            teleprompter.height = p.height
        }
        if (p.x !== undefined && p.y !== undefined) {
            teleprompter.x = p.x
            teleprompter.y = p.y
        } else {
            const s = Qt.application.screens[Math.min(p.display || 0, Qt.application.screens.length - 1)]
            if (s) {
                teleprompter.x = s.virtualX + (s.width - teleprompter.width) / 2
                teleprompter.y = s.virtualY + 40
            }
        }
    }
    // A project opened, saved elsewhere or made new: its teleprompter.
    property string prompterProject: page.project !== null ? page.project.filePath : ""
    onPrompterProjectChanged: page.loadPrompter()
    property string prompterError: ""

    TeleprompterWindow {
        id: teleprompter
        script: page.prompter.script || ""
        mirror: page.prompter.mirror === true
        flip: page.prompter.flip === true
        // Saved before F11 and the full-screen button: "fill" (a display picker's Fill it) means the same.
        startFullScreen: page.prompter.fullScreen === true || page.prompter.fill === true
        onSettingChanged: (key, value) => {
            const change = {}
            change[key] = value
            page.setPrompter(change)
        }
        onPlaceChanged: if (visible) page.setPrompter({ x: x, y: y, width: width, height: height })
        onSpeedChanged: if (page.prompter.speed !== speed) page.setPrompter({ speed: speed })
        onFontSizeChanged: if (page.prompter.fontSize !== fontSize) page.setPrompter({ fontSize: fontSize })
    }
    // Scrolling with the recording: the count shows on the teleprompter too, scrolling starts with the
    // recording, pauses with it and stops with it.
    readonly property bool prompterFollows: teleprompter.visible && page.prompter.follow !== false
    Connections {
        target: countdown
        enabled: page.prompterFollows
        function onRemainingChanged() { teleprompter.showCount(countdown.running ? countdown.remaining : 0) }
        function onFinished() { teleprompter.showCount(0) }
    }
    Connections {
        target: rec
        enabled: page.prompterFollows
        function onRecordingChanged() {
            teleprompter.showCount(0)
            if (rec.recording && !rec.replay) teleprompter.play()
            else teleprompter.pause()
        }
        function onStatusChanged() {
            if (!rec.recording || rec.replay) return
            if (rec.paused && teleprompter.playing) {
                page.prompterPausedByRecording = true
                teleprompter.pause()
            } else if (!rec.paused && page.prompterPausedByRecording) {
                page.prompterPausedByRecording = false
                teleprompter.play()
            }
        }
    }
    property bool prompterPausedByRecording: false

    Countdown {
        id: countdown
        objectName: "countdown"
        onFinished: {
            const config = page.pendingConfig
            page.pendingConfig = null
            if (config) page.begin(config)
        }
    }

    // The clock the clapperboard's Delay next count down reads, ticking only while an instant replay runs.
    property real replayNow: Date.now()
    Timer {
        interval: 200
        repeat: true
        running: rec.replay && rec.replayReadyAt > page.replayNow
        onTriggered: page.replayNow = Date.now()
    }
    Connections {
        target: rec
        function onReplaySavingChanged() { page.replayNow = Date.now() }
    }

    function showWindow() {
        const w = page.Window.window
        w.showNormal()
        w.raise()
        w.requestActivate()
    }

    ControlDeck {
        id: controlDeck
        recorder: rec
        visible: page.deckShown && rec.recording && !page.closing
        replayHotkeyReady: replayHotkey.registered
        onStopAndEditRequested: page.stopAndEdit()
        onStopRequested: rec.stop()
        onShowMainRequested: page.showWindow()
    }

    RecordTray {
        id: tray
        objectName: "tray"
        recording: rec.recording
        seconds: rec.seconds
        onToggleRequested: page.toggle()
        onShowRequested: page.showWindow()
        // Quitting mid-recording still closes the file: the controller stops the session on its way out.
        onQuitRequested: Qt.quit()
    }

    // The window is no taller than the Record tab needs, so there is no empty space between the settings
    // and the Record strip. Done when the tab is shown, and never while maximized or full screen.
    // Each tab keeps a size of its own (Main.qml).
    // False once the window has a Record size of its own (Main.qml): then it only grows, for what would not fit.
    property bool autoFit: true
    // The window's size folded down to the strip: its buttons on one line, nothing around it.
    // (Named one by one: a loop over the Flow's children compiles to C++ that GCC's -Wconversion refuses.)
    readonly property real foldedWidth: stripControls.implicitWidth + stripFlow.spacing + stripSourcesColumn.implicitWidth
                                        + (openInEditorButton.visible ? stripFlow.spacing + openInEditorButton.implicitWidth : 0) + 12 + 44
    readonly property real foldedHeight: strip.implicitHeight
    function fitWindow() {
        const w = page.Window.window
        if (!w || !page.visible || page.collapsed || w.visibility !== Window.Windowed) return
        const need = page.topPadding + page.bottomPadding + pageColumn.implicitHeight
        const spare = page.height - need
        if (spare > 1 && page.autoFit) {
            w.height = Math.round(w.height - spare)
        } else if (spare < -1) {
            // Grown since (the live track list while recording): taller, as far as the screen allows.
            const room = w.screen ? w.screen.desktopAvailableHeight - 40 : w.height - spare
            w.height = Math.round(Math.min(room, w.height - spare))
        }
    }
    Component.onCompleted: fitTimer.start()
    // Once the device lists have filled in.
    Timer { id: fitTimer; interval: 400; onTriggered: page.fitWindow() }

    ColumnLayout {
        id: pageColumn
        anchors.fill: parent
        onImplicitHeightChanged: if (page.visible) Qt.callLater(page.fitWindow)
        spacing: 12
        enabled: true

        // Recordings a crash or power cut left without their ending.
        Frame {
            Layout.fillWidth: true
            visible: rec.unfinished.length > 0 && !rec.recording && !page.collapsed
            background: Rectangle { color: "#3a2e12"; radius: 6 }
            RowLayout {
                anchors.fill: parent
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: "#f5d78e"
                    text: (rec.unfinished.length === 1
                           ? qsTr("A recording stopped without being closed (the app or the computer stopped).")
                           : qsTr("%1 recordings stopped without being closed (the app or the computer stopped).").arg(rec.unfinished.length))
                          + " " + qsTr("They play, but show no length and seek slowly until repaired.")
                }
                Button { icon.source: Ui.icon("repair"); icon.color: enabled ? Ui.iconColor : Ui.iconDisabledColor; display: AbstractButton.TextBesideIcon; ToolTip.visible: hovered; ToolTip.text: qsTr("Repair the recording that was cut off: keep everything up to the last second or so"); text: qsTr("Repair"); onClicked: rec.recoverUnfinished() }
            }
        }

        // The settings take the room above the Record strip, and scroll when the window is short (many
        // audio devices make a long list); the strip stays at the bottom of the window, always in view. (The form inside keeps its old indentation.)
        ScrollView {
            id: formScroll
            objectName: "recorderForm"
            visible: !page.collapsed
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: form.implicitHeight
            Layout.minimumHeight: Math.min(form.implicitHeight, 160)
            contentWidth: availableWidth
            contentHeight: form.height
            clip: true
        // What to record on the left (Screen Capture, then Recording), the peripherals on the right; one
        // above the other when the window is too narrow for both side by side.
        GridLayout {
            id: form
            width: formScroll.availableWidth
            // At least the room above the strip, so the peripheral lists reach down to it.
            height: Math.max(implicitHeight, formScroll.availableHeight)
            columns: page.wideForm ? 2 : 1
            columnSpacing: 40
            rowSpacing: 16
            enabled: !rec.recording

            // Where recordings go, across the full width above both columns.
            RowLayout {
                objectName: "saveToRow"
                Layout.columnSpan: page.wideForm ? 2 : 1
                Layout.fillWidth: true
                spacing: 16
                Label { text: qsTr("Save to") }
                TextField {
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Where recordings are saved")
                    id: folderField
                    Layout.fillWidth: true
                    // Shown with the system's separators (C:\Users\...); either kind works when typed.
                    text: Qt.platform.os === "windows" ? rec.outputFolder.replace(/\//g, "\\") : rec.outputFolder
                    onEditingFinished: rec.outputFolder = text
                }
                Button {
                    icon.source: Ui.icon("folder")
                    icon.color: enabled ? Ui.iconColor : Ui.iconDisabledColor
                    display: AbstractButton.TextBesideIcon
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Pick the folder recordings are saved to")
                    text: qsTr("Browse…")
                    onClicked: folderDialog.open()
                }
                ComboBox {
                    id: formatBox
                    model: ["mkv", "mp4"]
                    implicitWidth: 90
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("mkv keeps each microphone's name on its track; mp4 plays in more apps. Both survive a crash mid-recording.")
                }
                FolderDialog {
                    id: folderDialog
                    title: qsTr("Choose where recordings are saved")
                    currentFolder: "file:///" + rec.outputFolder
                    onAccepted: {
                        // A file URL: file:///C:/... on Windows, file:///home/... elsewhere.
                        const url = selectedFolder.toString()
                        rec.outputFolder = decodeURIComponent(url.replace(/^file:\/\/\/(?=[A-Za-z]:)/, "").replace(/^file:\/\//, ""))
                    }
                }
            }

            GridLayout {
                id: settingsGrid
                objectName: "settingsColumn"
                Layout.alignment: Qt.AlignTop
                Layout.fillWidth: true
                Layout.maximumWidth: page.wideForm ? 760 : Number.POSITIVE_INFINITY
                columns: 2
                columnSpacing: 16
                rowSpacing: 8

                SectionHeader { text: qsTr("Screen Capture"); first: true }

                Label { text: qsTr("Source") }
                RowLayout {
                    RadioButton { id: sourceDisplay; objectName: "sourceDisplay"; text: qsTr("Display"); checked: saved.source === "display"; ToolTip.visible: hovered; ToolTip.text: qsTr("Record a whole display") }
                    RadioButton { id: sourceRegion; objectName: "sourceRegion"; text: qsTr("Region"); checked: saved.source === "region"; ToolTip.visible: hovered; ToolTip.text: qsTr("Record a rectangle you drag on a display") }
                    RadioButton { id: sourceWindow; objectName: "sourceWindow"; text: qsTr("Window"); checked: saved.source === "window"; ToolTip.visible: hovered; ToolTip.text: qsTr("Record one window, even when others cover it") }
                    RadioButton { id: sourceNone; text: qsTr("None"); checked: saved.source === "none"; ToolTip.visible: hovered; ToolTip.text: qsTr("Record no screen: only microphones, computer sound and the webcam") }
                }

                Label { text: sourceWindow.checked ? qsTr("Window") : qsTr("Display"); visible: !sourceNone.checked }
                ComboBox {
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Which display, or which window, to record")
                    id: displayBox
                    objectName: "displayBox"
                    visible: sourceDisplay.checked || sourceRegion.checked
                    // A region stays while it still touches the display chosen.
                    onActivated: if (!page.regionTouches(currentIndex)) page.region = []
                    Layout.fillWidth: true
                    Layout.maximumWidth: 360
                    model: rec.displays
                    textRole: "label"
                    Component.onCompleted: {
                        for (let i = 0; i < rec.displays.length; ++i)
                            if (rec.displays[i].label.indexOf(", main") >= 0) currentIndex = i
                    }
                }
                RowLayout {
                    visible: sourceWindow.checked
                    Layout.fillWidth: true
                    ComboBox {
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Which window to record")
                        id: windowBox
                        objectName: "windowBox"
                        Layout.fillWidth: true
                        Layout.maximumWidth: 640
                        model: rec.windows
                        textRole: "label"
                    }
                    CheckBox {
                        id: outlineBox
                        objectName: "outlineBox"
                        text: qsTr("Outline it")
                        checked: true
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Draw a line round the chosen window while this tab is open. It never shows in recordings")
                    }
                }

                Label { text: qsTr("Region"); visible: sourceRegion.checked }
                RowLayout {
                    visible: sourceRegion.checked
                    Button {
                        icon.source: Ui.icon("region")
                        icon.color: enabled ? Ui.iconColor : Ui.iconDisabledColor
                        display: AbstractButton.TextBesideIcon
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Drag a rectangle on the screen to record just that part")
                        text: page.region.length === 4 ? qsTr("Choose again…") : qsTr("Choose region…")
                        onClicked: page.chooseRegion()
                    }
                    CheckBox {
                        id: dimBox
                        objectName: "dimBox"
                        text: qsTr("Dim outside")
                        checked: true
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Dim everything outside the chosen region while this tab is open. It never shows in recordings")
                    }
                    Label {
                        text: page.region.length === 4
                              ? qsTr("%1 × %2 at %3, %4").arg(page.region[2]).arg(page.region[3]).arg(page.region[0]).arg(page.region[1])
                              : qsTr("Not chosen yet: Record asks for it")
                        color: "#8a8a90"
                    }
                }

                Label { text: qsTr("Frame rate"); visible: !sourceNone.checked }
                RowLayout {
                    visible: !sourceNone.checked
                    spacing: 12
                    ComboBox {
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Frames per second. 120 needs a display that refreshes at 120 Hz or more")
                        id: fpsBox
                        objectName: "fpsBox"
                        model: ["30 fps", "60 fps", "120 fps"]
                        currentIndex: 1
                    }
                    // Windows hands over one frame per refresh, so a 60 Hz display cannot give 120 fps.
                    Label {
                        objectName: "fpsWarning"
                        visible: page.displayHz > 0 && parseInt(fpsBox.currentText) > Math.round(page.displayHz) + 1
                        text: qsTr("This display refreshes at %1 Hz, so the recording gets at most %1 frames a second.")
                              .arg(Math.round(page.displayHz))
                        color: "#ffb35c"
                    }
                }

                SectionHeader { text: qsTr("Recording") }

                Label { text: replayBox.checked ? qsTr("Save Replay will") : qsTr("When I stop") }
                ComboBox {
                    id: whenStoppedBox
                    objectName: "whenStoppedBox"
                    Layout.fillWidth: true
                    // As wide as the three While recording choices.
                    Layout.maximumWidth: whileChoices.implicitWidth
                    textRole: "text"
                    valueRole: "value"
                    model: [{ text: qsTr("Add the recording to the end of the timeline"), value: "end" },
                            { text: qsTr("Add the recording to the beginning of the timeline"), value: "start" },
                            { text: qsTr("Save and add to the Collected Media"), value: "media" },
                            { text: qsTr("Insert at the cursor frame"), value: "cursor" }]
                    // Before this choice there was a tick box: unticked kept it off the timeline.
                    currentIndex: saved.whenStopped >= 0 ? saved.whenStopped : saved.addToTimeline ? 0 : 2
                    onActivated: saved.whenStopped = currentIndex
                    ToolTip.visible: hovered
                    ToolTip.delay: 400
                    ToolTip.text: qsTr("Where a finished recording goes. At the beginning or the cursor, what is already there moves later to make room; Collected Media keeps it off the timeline, ready to drag on")
                }

                Label { text: qsTr("Computer audio") }
                CheckBox { id: systemAudio; text: qsTr("Record what the speakers play, on its own track"); ToolTip.visible: hovered; ToolTip.text: qsTr("Record what plays through the speakers, such as a game or a call, on a track of its own") }

                Label { text: qsTr("Count down") }
                RowLayout {
                    CheckBox {
                        id: countdownBox
                        objectName: "countdownBox"
                        text: qsTr("Count down Timer")
                        checked: true
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Count down on screen before recording starts")
                    }
                    SpinBox {
                        id: countdownSeconds
                        objectName: "countdownSeconds"
                        from: 1
                        to: 10
                        value: 3
                        editable: true
                        enabled: countdownBox.checked
                        implicitWidth: 110
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("How many seconds to count down, 1 to 10")
                    }
                    Label { text: qsTr("seconds"); color: "#8b8b93"; enabled: countdownBox.checked }
                }

                Label { text: qsTr("Instant replay") }
                RowLayout {
                    Layout.fillWidth: true
                    CheckBox {
                        id: replayBox
                        objectName: "replayBox"
                        text: qsTr("Instant Replay Mode")
                        ToolTip.visible: hovered
                        ToolTip.delay: 600
                        ToolTip.text: qsTr("Record all session long without filling the disk: only the last stretch is kept, in memory. When something worth keeping happens, press Save replay or Ctrl+Shift+F9 and that stretch becomes a file of its own. Stop with none saved keeps the last stretch; the rest is not recorded.")
                    }
                    Label { text: qsTr("keeps the last"); enabled: replayBox.checked }
                    ComboBox {
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("How much to keep: the last 15 seconds to 2 minutes, in memory")
                        id: replayLength
                        objectName: "replayLength"
                        enabled: replayBox.checked
                        textRole: "text"
                        valueRole: "value"
                        model: [{ text: qsTr("15 seconds"), value: 15 }, { text: qsTr("30 seconds"), value: 30 },
                                { text: qsTr("1 minute"), value: 60 }, { text: qsTr("2 minutes"), value: 120 }]
                        currentIndex: 1
                        implicitWidth: 110
                    }
                    Label { text: qsTr("Delay next"); enabled: replayBox.checked }
                    SpinBox {
                        id: replayDelayBox
                        objectName: "replayDelay"
                        enabled: replayBox.checked
                        from: 0
                        to: 600
                        value: 5
                        editable: true
                        implicitWidth: 100
                        ToolTip.visible: hovered
                        ToolTip.delay: 400
                        ToolTip.text: qsTr("The least seconds between one saved replay and the next: the arrows or the arrow keys change it a second at a time, or type a number")
                    }
                    Label { text: qsTr("s"); color: "#8b8b93"; enabled: replayBox.checked }
                }

                Label { text: qsTr("While recording") }
                RowLayout {
                    spacing: 12
                    // Exactly one of the three.
                    RowLayout {
                        id: whileChoices
                        objectName: "whileRecordingChoices"
                        spacing: 6
                        ButtonGroup { id: whileGroup }
                        Repeater {
                            model: [{ mode: "open", text: qsTr("Keep this window open"), name: "openChoice",
                                      tip: qsTr("Leave this window as it is while recording; this strip becomes the controls") },
                                    { mode: "deck", text: qsTr("Control deck"), name: "deckChoice",
                                      tip: qsTr("Swap this window for a small one you can drag anywhere: switch each source off and on with a click, pause, or stop and edit. It stays out of the recording") },
                                    { mode: "minimize", text: qsTr("Minimize"), name: "minimizeChoice",
                                      tip: qsTr("Get CanAwesome out of the way while recording. Ctrl+Shift+R or the notification-area icon stops it") }]
                            AbstractButton {
                                id: choice
                                required property var modelData
                                required property int index
                                objectName: modelData.name
                                text: modelData.text
                                checkable: true
                                checked: page.whileRecording === modelData.mode
                                ButtonGroup.group: whileGroup
                                hoverEnabled: true
                                implicitHeight: 28
                                implicitWidth: choiceLabel.implicitWidth + 20
                                background: Rectangle {
                                    radius: 14
                                    color: choice.checked ? (choice.hovered ? "#1e3a5f" : "#172f4d") : choice.hovered ? "#2a2a30" : "#202024"
                                    border.color: choice.checked ? "#3b82f6" : "#3f3f46"
                                }
                                contentItem: Label {
                                    id: choiceLabel
                                    text: choice.text
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                    font.pixelSize: 12
                                    color: choice.checked ? "#e4e4e7" : "#a1a1aa"
                                }
                                onClicked: page.pickWhileRecording(modelData.mode)
                                ToolTip.visible: hovered
                                ToolTip.delay: 400
                                ToolTip.text: modelData.tip
                            }
                        }
                    }
                    CheckBox {
                        objectName: "showFaceLamp"
                        text: qsTr("Show Face Lamp")
                        checked: saved.showFaceLamp
                        onToggled: saved.showFaceLamp = checked
                        ToolTip.visible: hovered
                        ToolTip.delay: 400
                        ToolTip.text: qsTr("Open a window of plain light when you press Record, to light your face for the webcam. It stays out of the recording")
                    }
                    Button {
                        objectName: "configureFaceLamp"
                        text: qsTr("Configure")
                        onClicked: faceLamp.open(true)
                        ToolTip.visible: hovered
                        ToolTip.delay: 400
                        ToolTip.text: qsTr("Open the lamp now, to place it and set its light: drag over it to change the colour, right-click it for the rest")
                    }
                }

                SectionHeader { text: qsTr("Teleprompter") }

                Label { text: qsTr("Script") }
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        objectName: "scriptName"
                        Layout.fillWidth: true
                        Layout.maximumWidth: 300
                        elide: Text.ElideMiddle
                        readonly property string script: page.prompter.script || ""
                        text: page.prompterError !== "" ? page.prompterError
                              : (page.prompter.scriptName || "") !== "" ? page.prompter.scriptName
                              : script !== "" ? qsTr("A script") : qsTr("None loaded")
                        color: page.prompterError !== "" ? "#f87171" : script !== "" ? "#e4e4e7" : "#8b8b93"
                        ToolTip.visible: scriptHover.hovered && script !== ""
                        ToolTip.text: qsTr("%1 words, about %2 minutes read aloud").arg(script.split(/\s+/).filter(w => w !== "").length)
                                      .arg(Math.max(1, Math.round(script.split(/\s+/).filter(w => w !== "").length / 150)))
                        HoverHandler { id: scriptHover }
                    }
                    Button {
                        objectName: "loadScript"
                        icon.source: Ui.icon("open")
                        icon.color: enabled ? Ui.iconColor : Ui.iconDisabledColor
                        display: AbstractButton.TextBesideIcon
                        text: qsTr("Load…")
                        onClicked: scriptDialog.open()
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Load a script to read from: plain text or Markdown")
                    }
                    Button {
                        objectName: "rehearse"
                        icon.source: Ui.icon("play")
                        icon.color: enabled ? Ui.iconColor : Ui.iconDisabledColor
                        display: AbstractButton.TextBesideIcon
                        text: qsTr("Rehearsal Run")
                        enabled: (page.prompter.script || "") !== ""
                        onClicked: teleprompter.rehearse(countdownBox.checked ? countdownSeconds.value : 0)
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Practise the read without recording: the teleprompter counts down, scrolls from the top and times you")
                    }
                    FileDialog {
                        id: scriptDialog
                        title: qsTr("Load a script")
                        nameFilters: [qsTr("Scripts (*.txt *.md *.markdown)"), qsTr("All files (*)")]
                        onAccepted: {
                            const text = Teleprompter.readScript(selectedFile)
                            page.prompterError = text === "" ? Teleprompter.lastError() : ""
                            if (text === "") return
                            const url = selectedFile.toString()
                            page.setPrompter({ script: text, scriptPath: decodeURIComponent(url.replace(/^file:\/\/\/(?=[A-Za-z]:)/, "").replace(/^file:\/\//, "")),
                                               scriptName: decodeURIComponent(url.substring(url.lastIndexOf("/") + 1)) })
                            teleprompter.top()
                        }
                    }
                }

                Label { text: qsTr("Window") }
                RowLayout {
                    CheckBox {
                        id: showPrompter
                        objectName: "showTeleprompter"
                        text: qsTr("Show the teleprompter")
                        checked: teleprompter.visible
                        onToggled: checked ? teleprompter.show() : teleprompter.hide()
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("A window of its own that stays on top and out of recordings. Space plays and pauses, Up and Down change the speed")
                    }
                    CheckBox {
                        objectName: "prompterFollows"
                        text: qsTr("Scroll while recording")
                        checked: page.prompter.follow !== false
                        onToggled: page.setPrompter({ follow: checked })
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Start scrolling when recording starts (after the count down), pause with it and stop when it stops")
                    }
                }

                Label { text: qsTr("Position") }
                RowLayout {
                    Label {
                        text: qsTr("Kept with this project")
                        color: "#8b8b93"
                        ToolTip.visible: keptHover.hovered
                        ToolTip.text: qsTr("Where the teleprompter sits, whether it is full screen, its speed, text size and mirroring are saved in the project file. A new project starts from the preferred ones")
                        HoverHandler { id: keptHover }
                    }
                    Button {
                        objectName: "prompterSavePreferred"
                        icon.source: Ui.icon("save")
                        icon.color: enabled ? Ui.iconColor : Ui.iconDisabledColor
                        display: AbstractButton.TextBesideIcon
                        text: qsTr("Save as Preferred")
                        onClicked: preferredConfirm.open()
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Make this place and these settings the teleprompter's starting point for every project")
                    }
                    MessageDialog {
                        id: preferredConfirm
                        title: qsTr("Save as Preferred")
                        text: qsTr("Are you sure?  This will overwrite the current global preferences for the Teleprompter.")
                        buttons: MessageDialog.Yes | MessageDialog.No
                        onButtonClicked: (button, role) => {
                            if (button === MessageDialog.Yes) promptPrefs.preferred = JSON.stringify(page.prompterPlace())
                        }
                    }
                }

            }

            ColumnLayout {
                id: peripheralsColumn
                objectName: "peripheralsColumn"
                Layout.alignment: Qt.AlignTop
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 8

                SectionHeader {
                    first: true
                    text: qsTr("Peripherals")
                    // One Refresh for both lists, at the heading's far right.
                    Button {
                        icon.source: Ui.icon("refresh")
                        icon.color: enabled ? Ui.iconColor : Ui.iconDisabledColor
                        display: AbstractButton.TextBesideIcon
                        objectName: "refreshDevices"
                        text: qsTr("Refresh")
                        flat: true
                        enabled: !rec.recording
                        onClicked: rec.refresh()
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Look again for microphones and webcams (and displays and windows), after plugging one in")
                    }
                }

                RowLayout {
                    Layout.columnSpan: 2
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 32
                    ColumnLayout {
                        objectName: "microphoneColumn"
                        Layout.alignment: Qt.AlignTop
                        Layout.fillHeight: true
                        spacing: 0
                        Label { text: qsTr("Audio Sources"); color: "#a1a1aa"; Layout.bottomMargin: 4 }
                        // The window is sized for ten at most; the list then fills down to the Record strip, and scrolls
                        // when there are more than fit.
                        ScrollView {
                            id: micScroll
                            objectName: "microphoneList"
                            readonly property real rowHeight: micColumn.children.length > 1 ? micColumn.children[0].implicitHeight : 35
                            Layout.preferredWidth: micColumn.implicitWidth + (contentHeight > height + 1 ? effectiveScrollBarWidth + 8 : 0)
                            Layout.preferredHeight: Math.min(micRepeater.count, 10) * rowHeight
                            Layout.minimumHeight: Math.min(micRepeater.count, 3) * rowHeight
                            Layout.maximumHeight: micRepeater.count * rowHeight
                            Layout.fillHeight: true
                            visible: micRepeater.count > 0
                            contentWidth: micColumn.implicitWidth
                            contentHeight: micColumn.implicitHeight
                            clip: true
                            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                            Column {
                                id: micColumn
                                Repeater {
                                    id: micRepeater
                                    // A to Z by name.
                                    model: rec.microphones.slice().sort((a, b) => a.label.localeCompare(b.label, undefined, { sensitivity: "base", numeric: true }))
                                    CheckBox {
                                        required property var modelData
                                        property string deviceId: modelData.id
                                        text: modelData.label
                                        ToolTip.visible: hovered
                                        ToolTip.text: qsTr("Record this microphone, on a track of its own so you can fix or mute it later")
                                        // The ones chosen last time; the default microphone before anything was chosen.
                                        checked: saved.microphones === "" ? modelData.isDefault : saved.microphones.split(",").indexOf(modelData.id) >= 0
                                        onCheckedChanged: page.sourcesRev++
                                        Component.onCompleted: Qt.callLater(() => page.sourcesRev++)
                                        Component.onDestruction: Qt.callLater(() => page.sourcesRev++)
                                    }
                                }
                            }
                        }
                        Label { visible: rec.microphones.length === 0; text: qsTr("No microphones found"); color: "#8a8a90" }
                    }
                    ColumnLayout {
                        objectName: "webcamColumn"
                        Layout.alignment: Qt.AlignTop
                        spacing: 0
                        Label { text: qsTr("Webcams"); color: "#a1a1aa"; Layout.bottomMargin: 4 }
                        Repeater {
                            id: cameraRepeater
                            model: rec.cameras
                            CheckBox {
                                required property var modelData
                                property string deviceId: modelData.id
                                objectName: "camera_" + index
                                required property int index
                                text: modelData.label
                                enabled: !rec.recording
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Record this webcam with the screen, in the same file; each webcam goes on a track of its own when edited")
                                // The ones chosen last time, while they are plugged in.
                                checked: page.cameraWasChosen(modelData)
                                onCheckedChanged: { page.countCameras(); page.sourcesRev++ }
                                Component.onCompleted: Qt.callLater(() => { page.countCameras(); page.sourcesRev++ })
                                Component.onDestruction: Qt.callLater(() => { page.countCameras(); page.sourcesRev++ })
                            }
                        }
                        Label { visible: rec.cameras.length === 0; text: qsTr("No webcams found"); color: "#8a8a90" }
                        Label {
                            visible: page.selectedCameraCount > 1
                            Layout.maximumWidth: 360
                            wrapMode: Text.Wrap
                            text: qsTr("Several webcams on one USB port or hub may not have the bandwidth to run together. One that cannot start is left out, and the rest still record.")
                            color: "#8a8a90"
                        }
                    }
                    Item { Layout.fillWidth: true }
                }
            }
        }
        }

        // The Record strip: like the control deck, it shows what will be recorded and lets each source start on
        // or off, with the choices for pressing Record beside it. While recording it is the deck: each source
        // switches off and on with a click.
        Rectangle {
            id: strip
            objectName: "recordStrip"
            Layout.fillWidth: true
            implicitHeight: stripFlow.implicitHeight + 24 + (stripMessage.visible ? stripMessage.implicitHeight + 8 : 0)
            radius: page.collapsed ? 0 : 10
            color: "#1c1c20"
            border.width: 1
            border.color: rec.paused ? "#f5b942" : rec.recording ? "#7a2a2a" : "#3f3f46"

            // Folded, the strip is the whole window: dragging its background moves the window.
            MouseArea {
                anchors.fill: parent
                enabled: page.collapsed
                cursorShape: page.collapsed ? Qt.SizeAllCursor : Qt.ArrowCursor
                onPressed: page.Window.window.startSystemMove()
            }

            // Folds the window down to this strip, or opens it out again.
            ToolButton {
                objectName: "collapseButton"
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.margins: 4
                icon.source: Ui.icon(page.collapsed ? "unfold" : "fold")
                icon.color: Ui.iconColor
                display: AbstractButton.IconOnly
                Accessible.name: ToolTip.text
                ToolTip.visible: hovered
                ToolTip.text: page.collapsed ? qsTr("Open the window out again, at the size it had") : qsTr("Fold the window down to this strip; drag its background to move it")
                onClicked: page.collapsed = !page.collapsed
            }

            // What the recorder last said (saved, saving, a source left out...), under the buttons: one line, cut in
            // the middle so the start and the file name both show; the whole of it on hover.
            Label {
                id: stripMessage
                objectName: "stripMessage"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                anchors.bottomMargin: 10
                visible: text !== ""
                text: rec.message
                elide: Text.ElideMiddle
                maximumLineCount: 1
                font.pixelSize: 12
                color: "#a1a1aa"
                HoverHandler { id: messageHover }
                ToolTip.visible: messageHover.hovered && truncated
                ToolTip.text: text
            }
            Flow {
                id: stripFlow
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 12
                anchors.rightMargin: 44
                spacing: 16

                // The hotkey, then Record (or Stop, Pause, Marker, Save replay) and the clock, in line with the buttons beside them.
                ColumnLayout {
                    id: stripControls
                    spacing: 6
                    Label {
                        text: rec.recording && !rec.replay ? (markerHotkey.registered ? qsTr("Ctrl+Shift+F8 from any app marks this moment")
                                                                                      : qsTr("Ctrl+Shift+F8 marks this moment"))
                              : rec.replay ? (replayHotkey.registered ? qsTr("Ctrl+Shift+F9 from any app saves the replay")
                                                                    : qsTr("Ctrl+Shift+F9 saves the replay"))
                              // Idle in Instant Replay Mode the strip says so, in the deck's replay blue: the folded strip
                              // hides the tick box, and Record then keeps only the last stretch.
                              : replayBox.checked ? qsTr("Instant Replay Mode: Start keeps only the last %1").arg(replayLength.currentText)
                                         : hotkey.registered ? qsTr("Ctrl+Shift+R from any app") : qsTr("Ctrl+Shift+R")
                        objectName: "stripHint"
                        color: !rec.recording && replayBox.checked ? "#60a5fa" : "#8b8b93"
                        font.pixelSize: 12
                    }
                    RowLayout {
                        spacing: 12
                        Button {
                            ToolTip.visible: hovered
                            ToolTip.text: rec.recording ? (rec.replay ? qsTr("Stop instant replay (Ctrl+Shift+R from any app). If none was saved yet, the last stretch is kept") : qsTr("Stop recording (Ctrl+Shift+R from any app)")) : replayBox.checked ? qsTr("Instant Replay Mode is on: this keeps only the last stretch in memory until the clapperboard saves it, and Stop with none saved keeps the last stretch. Untick it on the Record tab for a full recording") : qsTr("Start recording (Ctrl+Shift+R from any app)")
                            // Idle it sits on the blue highlight, so the record circle carries its own white ring.
                            icon.source: Ui.icon(rec.recording || rec.saving ? "stop" : "record-lit")
                            icon.color: !enabled ? Ui.iconDisabledColor : rec.recording ? Ui.stopColor : "transparent"
                            display: AbstractButton.TextBesideIcon
                            id: recordButton
                            // In Instant Replay Mode it says Start and gives up width to the clapperboard beside it.
                            text: rec.saving ? qsTr("Saving…") : rec.recording ? qsTr("Stop") : replayBox.checked ? qsTr("Start") : qsTr("Record")
                            enabled: !rec.saving
                            highlighted: !rec.recording
                            font.pixelSize: 18
                            implicitWidth: replayBox.checked || rec.replay ? 112 : 140
                            implicitHeight: 52
                            background: StripButtonBackground {}
                            onClicked: page.toggle()
                        }
                        // Instant Replay Mode: the clapperboard, beside Start or Stop. Each press saves the last stretch,
                        // placed as Save Replay will says; recording goes on and the tab stays. After a press it is dimmed,
                        // with the seconds left over it, until Delay next has passed.
                        Button {
                            id: saveReplayButton
                            objectName: "saveReplayButton"
                            readonly property int wait: rec.replay ? Math.max(0, Math.ceil((rec.replayReadyAt - page.replayNow) / 1000)) : 0
                            ToolTip.visible: hovered
                            ToolTip.text: !rec.recording ? qsTr("Start first: then this saves the last stretch to the timeline (Ctrl+Shift+F9 from any app)")
                                          : wait > 0 ? qsTr("The next replay can be saved in %1 s (Delay next)").arg(wait)
                                          : qsTr("Save the last stretch, placed as Save Replay will says (Ctrl+Shift+F9 from any app). Recording goes on, and you stay on this tab")
                            // Drawn like the source buttons beside it: the icon over a small caption.
                            icon.source: Ui.icon("clapperboard")
                            icon.color: enabled ? Ui.iconColor : Ui.iconDisabledColor
                            icon.width: 22
                            icon.height: 22
                            display: AbstractButton.TextUnderIcon
                            spacing: 2
                            text: rec.savingReplay ? qsTr("Saving replay…") : qsTr("Save Replay to Timeline")
                            visible: replayBox.checked || rec.replay
                            enabled: rec.replay && !rec.savingReplay && !rec.saving && wait === 0
                            font.pixelSize: 11
                            leftPadding: 8
                            rightPadding: 8
                            implicitHeight: 52
                            background: StripButtonBackground {}
                            onClicked: rec.saveReplay("button")
                            // While Delay next runs, the icon and words fade and the seconds left sit over them.
                            Binding {
                                target: saveReplayButton.contentItem
                                property: "opacity"
                                value: saveReplayButton.wait > 0 ? 0.25 : 1
                            }
                            Label {
                                objectName: "replayWait"
                                anchors.centerIn: parent
                                visible: saveReplayButton.wait > 0
                                text: saveReplayButton.wait
                                font.pixelSize: 32
                                font.bold: true
                                color: "#60a5fa"
                            }
                        }
                        Button {
                            objectName: "pauseButton"
                            icon.source: Ui.icon(rec.paused ? "record" : "pause")
                            icon.color: !enabled ? Ui.iconDisabledColor : rec.paused ? Ui.stopColor : Ui.iconColor
                            display: AbstractButton.TextBesideIcon
                            text: rec.paused ? qsTr("Go on") : qsTr("Pause")
                            visible: rec.recording && !rec.replay
                            enabled: !rec.saving
                            font.pixelSize: 18
                            implicitHeight: 52
                            background: StripButtonBackground {}
                            ToolTip.visible: hovered
                            ToolTip.text: rec.paused ? qsTr("Go on recording") : qsTr("Hold the recording still; the file plays straight through the pause")
                            onClicked: rec.paused ? rec.resume() : rec.pause()
                        }
                        Label {
                            text: page.clock(rec.seconds)
                            font.pixelSize: 28
                            font.family: "monospace"
                            color: rec.paused ? "#f5b942" : rec.recording ? "#ff6b6b" : "#c8c8cc"
                            visible: rec.recording || rec.seconds > 0
                        }
                        Button {
                            icon.source: Ui.icon("marker")
                            icon.color: enabled ? Ui.iconColor : Ui.iconDisabledColor
                            display: AbstractButton.TextBesideIcon
                            id: markerButton
                            objectName: "markerButton"
                            text: rec.markers > 0 ? qsTr("Marker (%1)").arg(rec.markers) : qsTr("Marker")
                            visible: rec.recording && !rec.replay
                            enabled: !rec.saving
                            font.pixelSize: 18
                            implicitHeight: 52
                            background: StripButtonBackground {}
                            ToolTip.visible: hovered
                            ToolTip.delay: 600
                            ToolTip.text: qsTr("Mark this moment (Ctrl+Shift+F8 from any app). Markers go on the timeline with the recording, so you can jump back to them.")
                            onClicked: rec.addMarker()
                        }
                    }
                }

                // One button for each source: before recording it says whether that source starts on or off;
                // while recording it switches the source off and on, as on the control deck.
                ColumnLayout {
                    id: stripSourcesColumn
                    objectName: "stripSources"
                    spacing: 6
                    Label {
                        text: rec.recording ? qsTr("Recording: click a source to switch it off or on")
                                            : qsTr("Starts with: click a source to start it off")
                        color: "#8b8b93"
                        font.pixelSize: 12
                    }
                    RowLayout {
                        spacing: 8
                        Repeater {
                            id: stripSources
                            model: rec.recording ? rec.tracks.length : page.plannedSources.length
                            SourceChip {
                                required property int index
                                readonly property var live: rec.recording ? rec.tracks[index] : null
                                readonly property var plan: rec.recording ? null : page.plannedSources[index]
                                objectName: "stripSource_" + index
                                kind: live ? live.kind : plan ? plan.kind : ""
                                name: live ? (live.kind === "screen" ? page.recordingScreenLabel
                                              : live.kind === "system" ? qsTr("Computer audio") : live.title)
                                           : plan ? plan.name : ""
                                on: live ? live.on !== false : plan ? page.startOff[plan.key] !== true : true
                                levelDb: live ? (live.levelDb !== undefined ? live.levelDb : -120) : plan && audio && on ? page.plannedLevel(plan) : -120
                                // Why it cannot be heard, before recording finds out.
                                readonly property string problem: plan && audio && on ? sourceLevels.problems[page.audioDevice(plan)] || "" : ""
                                dropped: live && live.dropped !== undefined ? live.dropped : 0
                                volume: live ? (live.volume !== undefined ? live.volume : 1)
                                             : plan && page.startVolume[plan.key] !== undefined ? page.startVolume[plan.key] : 1
                                // The slider sets the volume, and never switches the source on; all the way
                                // down switches it off.
                                onVolumeMoved: v => {
                                    if (live) rec.setTrackVolume(index, v)
                                    else if (plan) page.setStartVolume(plan.key, v)
                                    if (v <= 0.001 && on) {
                                        if (live) rec.setTrackOn(index, false)
                                        else if (plan) page.setStartOff(plan.key, true)
                                    }
                                }
                                enabled: !rec.saving
                                tip: problem !== "" ? qsTr("%1 cannot be heard: %2").arg(name).arg(problem)
                                     : rec.recording
                                     ? (on ? qsTr("%1 is recording. Click to switch it off") : qsTr("%1 is off. Click to switch it on again")).arg(name)
                                     : (on ? qsTr("%1 starts on. Click to start it off: it records black or silence until you switch it on")
                                           : qsTr("%1 starts off, and records black or silence until you switch it on. Click to start it on")).arg(name)
                                onClicked: {
                                    // Switched on with the slider at the bottom: back to as captured, or it stays silent.
                                    if (!on && audio && volume <= 0.001) volumeMoved(1)
                                    if (live) rec.setTrackOn(index, !on)
                                    else if (plan) page.setStartOff(plan.key, on)
                                }
                            }
                        }
                        Label {
                            visible: stripSources.count === 0
                            text: qsTr("Nothing to record: pick a screen source, a microphone or a webcam")
                            color: "#ffb35c"
                        }
                    }
                }

                Button {
                    icon.source: Ui.icon("preview")
                    icon.color: enabled ? Ui.iconColor : Ui.iconDisabledColor
                    display: AbstractButton.TextBesideIcon
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Open the last recording on the Editor tab to edit it")
                    id: openInEditorButton
                    text: qsTr("Open in editor")
                    visible: !rec.recording && rec.lastFile !== ""
                    onClicked: page.openInEditor(rec.lastFile)
                }
            }
        }

    }

    RecordMarks {
        id: recordMarks
        objectName: "recordMarks"
        owner: page.Window.window
        active: page.visible && !regionPicker.showing && !page.closing
        recording: rec.recording
        dimOn: sourceRegion.checked && dimBox.checked
        displays: rec.displays
        region: page.region
        outlineOn: sourceWindow.checked && outlineBox.checked
        windowHandle: windowBox.currentIndex >= 0 && windowBox.currentIndex < rec.windows.length ? rec.windows[windowBox.currentIndex].handle : ""
    }

    RegionPicker {
        id: regionPicker
        objectName: "regionPicker"
        displays: rec.displays
        preferredDisplay: displayBox.currentIndex >= 0 && displayBox.currentIndex < rec.displays.length
                          ? rec.displays[displayBox.currentIndex].index : -1
        onPicked: (x, y, w, h) => {
            page.region = [x, y, w, h]
            // The Display box follows the region, so the refresh-rate note and the countdown go with it.
            const i = page.displayForRegion(page.region)
            if (i >= 0) displayBox.currentIndex = i
            if (page.startAfterPick) {
                page.startAfterPick = false
                page.toggle()
            }
        }
        onCancelled: page.startAfterPick = false
    }

    // Starts and stops recording from any application; the window shortcut covers platforms without one.
    GlobalShortcut {
        id: hotkey
        objectName: "recordHotkey"
        description: qsTr("Start or stop recording")
        sequence: "Ctrl+Shift+R"
        onActivated: page.toggle()
    }
    Shortcut { sequence: "Ctrl+Shift+R"; enabled: !hotkey.registered; onActivated: page.toggle() }
    // Saves the instant replay; held only while one runs, so the keys stay free for other apps otherwise.
    GlobalShortcut {
        id: replayHotkey
        objectName: "replayHotkey"
        description: qsTr("Save the instant replay")
        sequence: "Ctrl+Shift+F9"
        enabled: rec.replay
        onActivated: rec.saveReplay("hotkey")
    }
    Shortcut { sequence: "Ctrl+Shift+F9"; enabled: rec.replay && !replayHotkey.registered; onActivated: rec.saveReplay("hotkey") }
    // Drops a marker; held only while recording.
    GlobalShortcut {
        id: markerHotkey
        objectName: "markerHotkey"
        description: qsTr("Mark this moment in the recording")
        sequence: "Ctrl+Shift+F8"
        enabled: rec.recording && !rec.replay
        onActivated: rec.addMarker()
    }
    Shortcut { sequence: "Ctrl+Shift+F8"; enabled: rec.recording && !rec.replay && !markerHotkey.registered; onActivated: rec.addMarker() }

    // A source on the Record strip, drawn as on the control deck: lit when on, struck through when off.
    component SourceChip: AbstractButton {
        id: chip
        property string kind
        property string name
        property bool on: true
        property string tip
        // Microphones and computer audio: a level meter and a volume slider inside the button, at its right.
        readonly property bool audio: kind === "mic" || kind === "system"
        property real levelDb: -120       // live meter, dBFS
        property real volume: 1           // 0 silent, 1 as captured, 2 twice as loud
        property int dropped: 0           // the screen and webcams: frames dropped so far, shown once there are any
        readonly property bool showsDropped: !audio && dropped > 0
        signal volumeMoved(real value)
        // Sets the volume from the slider, the wheel or the middle button, and shows the gain for a moment.
        function moveVolume(v) {
            v = Math.round(Math.max(0, Math.min(2, v)) * 20) / 20
            gainReadout.show(v)
            if (Math.abs(v - volume) > 0.0001 || v <= 0) volumeMoved(v)
        }
        readonly property real meterRoom: audio ? 26 : 0
        implicitWidth: Math.min(160 + meterRoom, Math.max(72, chipLabel.implicitWidth + 16) + meterRoom)
        implicitHeight: 52
        rightPadding: meterRoom
        hoverEnabled: true
        ToolTip.visible: hovered && !chipVolume.hovered && !chipVolume.pressed
        ToolTip.delay: 400
        ToolTip.text: tip
        Accessible.name: name
        Accessible.checkable: true
        Accessible.checked: on
        background: Rectangle {
            radius: 7
            color: !chip.on ? (chip.hovered ? "#2a2a30" : "#202024") : chip.hovered ? "#1f4f3a" : "#173d2d"
            border.color: chip.on ? "#2f8f62" : "#3f3f46"
            // A webcam's own microphone: a small camera in the top right corner.
            IconLabel {
                visible: chip.kind === "mic" && Ui.isCameraMic(chip.name, rec.cameras)
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.margins: 4
                anchors.rightMargin: 4 + chip.meterRoom
                icon.source: Ui.icon("camera")
                icon.color: chip.on ? "#86efac" : "#71717a"
                icon.width: 12
                icon.height: 12
                display: AbstractButton.IconOnly
            }
        }
        // The meter, -60 to 0 dB: green, amber from -12 dB, red from -3 dB.
        Rectangle {
            visible: chip.audio
            objectName: "chipMeter"
            x: chip.width - chip.meterRoom + 2
            y: 6
            width: 5
            height: chip.height - 12
            radius: 2
            color: "#27272a"
            readonly property real fraction: Math.max(0, Math.min(1, (chip.levelDb + 60) / 60))
            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: parent.height * parent.fraction
                radius: 2
                color: !chip.on ? "#52525b" : chip.levelDb > -3 ? "#ef4444" : chip.levelDb > -12 ? "#f5b942" : "#4ade80"
            }
        }
        // The volume, from silent (bottom) to twice as loud (top); the mark is as captured. It works before
        // recording too (the volume to start at) and while the source is off: moving it never switches the
        // source on, and all the way down switches it off. Its presses stay with it: the button does not toggle.
        Slider {
            id: chipVolume
            objectName: "chipVolume"
            visible: chip.audio
            orientation: Qt.Vertical
            x: chip.width - chip.meterRoom + 8
            y: 2
            width: chip.meterRoom - 9
            height: chip.height - 4
            padding: 4
            from: 0
            to: 2
            stepSize: 0.05
            value: chip.volume
            enabled: chip.enabled
            wheelEnabled: false // the chip's own wheel handler moves it, over the whole button
            onMoved: chip.moveVolume(value)
            onPressedChanged: gainReadout.show(value)
            background: Rectangle {
                x: chipVolume.leftPadding + chipVolume.availableWidth / 2 - width / 2
                y: chipVolume.topPadding
                width: 3
                height: chipVolume.availableHeight
                radius: 1
                color: "#3f3f46"
                Rectangle { // as captured
                    x: -2; y: parent.height / 2 - 1; width: 7; height: 2; color: "#71717a"
                }
            }
            handle: Rectangle {
                x: chipVolume.leftPadding + chipVolume.availableWidth / 2 - width / 2
                y: chipVolume.topPadding + chipVolume.visualPosition * (chipVolume.availableHeight - height)
                width: 10
                height: 10
                radius: 5
                color: !chipVolume.enabled || !chip.on ? "#71717a"
                     : chipVolume.value > 1.001 ? "#f5b942" : chipVolume.pressed ? "#ffffff" : "#e4e4e7"
            }
            hoverEnabled: true
            ToolTip.visible: (hovered || pressed) && !gainReadout.visible
            ToolTip.delay: 300
            ToolTip.text: qsTr("%1 volume: %2 %. Drag or scroll to change it, all the way down to switch it off; middle-click or double-click for 100 %")
                          .arg(chip.name).arg(Math.round(value * 100))
            Accessible.name: qsTr("%1 volume").arg(chip.name)
            TapHandler {
                onDoubleTapped: if (chipVolume.enabled) chip.moveVolume(1)
            }
        }
        // Over the whole button: the wheel moves the volume a step a notch, the middle button sets it back to
        // as captured. Neither switches the source on or off, unless the wheel takes it to the bottom.
        WheelHandler {
            objectName: "chipWheel"
            enabled: chip.audio && chip.enabled
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            property real rest: 0 // part notches, from touchpads and smooth wheels
            onWheel: event => {
                rest += event.angleDelta.y / 120
                const steps = rest > 0 ? Math.floor(rest) : Math.ceil(rest)
                if (steps === 0) return
                rest -= steps
                chip.moveVolume(chip.volume + steps * 0.05)
            }
        }
        TapHandler {
            objectName: "chipMiddle"
            enabled: chip.audio && chip.enabled
            acceptedButtons: Qt.MiddleButton
            onTapped: chip.moveVolume(1)
        }
        // The gain, in dB, beside the icon while it changes; it fades out over a second.
        Rectangle {
            id: gainReadout
            objectName: "chipGain"
            visible: chip.audio && opacity > 0
            opacity: 0
            z: 2
            x: chip.width - chip.meterRoom - width - 3
            y: 4
            width: gainText.implicitWidth + 8
            height: gainText.implicitHeight + 2
            radius: 4
            color: "#cc111114"
            property real shown: 1
            function show(v) {
                shown = v
                fade.restart()
            }
            Label {
                id: gainText
                anchors.centerIn: parent
                font.pixelSize: 11
                font.bold: true
                color: gainReadout.shown > 1.001 ? "#f5b942" : gainReadout.shown <= 0 ? "#ef4444" : "#e4e4e7"
                text: gainReadout.shown <= 0 ? qsTr("Off")
                    : Math.abs(gainReadout.shown - 1) < 0.001 ? qsTr("0 dB")
                    : qsTr("%1 dB").arg((gainReadout.shown > 1 ? "+" : "") + (20 * Math.log10(gainReadout.shown)).toFixed(1))
            }
            SequentialAnimation {
                id: fade
                PropertyAction { target: gainReadout; property: "opacity"; value: 1 }
                PauseAnimation { duration: 400 }
                // Held while the slider is down.
                ScriptAction { script: if (chipVolume.pressed) fade.stop() }
                NumberAnimation { target: gainReadout; property: "opacity"; to: 0; duration: 1000; easing.type: Easing.InQuad }
            }
        }
        contentItem: ColumnLayout {
            spacing: 2
            Item {
                Layout.alignment: Qt.AlignHCenter
                implicitWidth: 22; implicitHeight: 22
                IconLabel {
                    anchors.centerIn: parent
                    icon.source: Ui.icon(chip.kind === "screen" ? "monitor" : chip.kind === "webcam" ? "webcam" : chip.kind === "system" ? "sound-on" : "mic")
                    icon.color: chip.on ? "#86efac" : "#71717a"
                    icon.width: 22
                    icon.height: 22
                    display: AbstractButton.IconOnly
                }
                Rectangle { visible: !chip.on; anchors.centerIn: parent; width: 28; height: 2; radius: 1; rotation: -40; color: "#ef4444" }
            }
            // Frames the screen or a webcam dropped, between its icon and its name; nothing until one is dropped.
            Label {
                objectName: "chipDropped"
                Layout.alignment: Qt.AlignHCenter
                visible: chip.showsDropped
                text: qsTr("%n dropped", "", chip.dropped)
                font.pixelSize: 10
                font.bold: true
                color: "#ef4444"
                topPadding: -2
                bottomPadding: -2
            }
            Label {
                id: chipLabel
                Layout.alignment: Qt.AlignHCenter
                Layout.maximumWidth: 144
                text: chip.kind === "mic" ? Ui.shortAudioName(chip.name) : chip.name
                // Cut in the middle, so the start and end of a long name both show.
                elide: Text.ElideMiddle
                font.pixelSize: 11
                color: chip.on ? "#e4e4e7" : "#71717a"
            }
        }
    }

    // The look of Record, Pause, Marker and Save replay on the Record strip: the same height and corners as
    // the source buttons beside them. Record, highlighted, is blue.
    component StripButtonBackground: Rectangle {
        radius: 7
        color: !parent ? "#202024"
               : parent.highlighted ? (parent.down ? "#1d4ed8" : parent.hovered ? "#2563eb" : "#1e40af")
               : parent.down ? "#34343b" : parent.hovered ? "#2a2a30" : "#202024"
        border.color: parent && parent.highlighted ? "#3b82f6" : "#3f3f46"
        opacity: parent && !parent.enabled ? 0.5 : 1
    }

    // A heading over a group of rows, across both columns, with room for buttons at its far right.
    component SectionHeader: Item {
        property alias text: heading.text
        property bool first: false
        default property alias trailing: tail.data
        Layout.columnSpan: 2
        Layout.fillWidth: true
        Layout.topMargin: first ? 0 : 10
        // The same height with or without buttons, so headings side by side line up.
        implicitHeight: 36
        Label {
            id: heading
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            anchors.verticalCenterOffset: -3
            font.pixelSize: 15
            font.bold: true
            color: "#f4f4f5"
        }
        Row {
            id: tail
            anchors.right: parent.right
            anchors.verticalCenter: heading.verticalCenter
        }
        Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; height: 1; color: "#2e2e33" }
    }
}
