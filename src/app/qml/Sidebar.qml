// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl
import QtQuick.Layouts
import QtQuick.Dialogs
import CanAwesome

// The editor's right sidebar. Media: the project's files (its recordings and whatever was brought in),
// a palette to drag from; drop files from Explorer on it to add them without putting them on the timeline
// (pictures, video, sound, .srt captions, fonts and 3D models). Modifiers: transitions, entrances and exits,
// templates, zoom and motion, looks, fades, filters, particles, titles and the composite divider, dragged to
// the timeline or the picture. Collapses to a strip of icons. Double-click anything to add it at the playhead.
Rectangle {
    id: bar
    required property ProjectController project
    required property PaletteDrag dragger

    Settings {
        id: state
        category: "sidebar"
        property bool collapsed: false
        property int tab: 0
        property string folded: "" // section names folded shut, "|" between
    }
    property alias collapsed: state.collapsed
    // A sound or video file to open in the audio editor.
    signal editAudio(string path)
    // Open the audio editor window empty, to record or open a sound.
    signal openSoundEditor()
    property alias tab: state.tab
    implicitWidth: collapsed ? 48 : 300
    color: "#18181b"

    Rectangle {
        width: 1
        height: parent.height
        color: "#2c2c31"
    }

    readonly property var pictureExt: /\.(png|jpe?g|bmp|gif|webp|tiff?)$/i
    function mediaIcon(m) {
        return m.kind === "captions" ? "captions" : m.kind === "font" ? "font" : m.kind === "model" ? "model"
             : !m.video ? "sound" : bar.pictureExt.test(m.path) ? "picture" : "media"
    }
    function mediaGroup(m) {
        return m.kind === "captions" ? qsTr("Captions") : m.kind === "font" ? qsTr("Fonts") : m.kind === "model" ? qsTr("3D models")
             : !m.video ? qsTr("Music and sound") : bar.pictureExt.test(m.path) ? qsTr("Pictures") : qsTr("Recordings and video")
    }
    function duration(s) {
        if (!(s > 0)) return ""
        const m = Math.floor(s / 60)
        return m > 0 ? qsTr("%1:%2").arg(m).arg(String(Math.floor(s % 60)).padStart(2, "0")) : qsTr("%1 s").arg(s.toFixed(1))
    }

    // The Modifiers, in sections: {name, icon, items: [payload with label, tip and icon]}.
    readonly property var sections: {
        const out = []
        const catalog = project.transitionCatalog
        const groups = []
        for (const e of catalog) if (groups.indexOf(e.group) < 0) groups.push(e.group)
        const entrances = qsTr("Entrances & exits")
        for (const g of groups) {
            const entry = g === "Entrances & exits"
            out.push({ name: entry ? entrances : qsTr("Transitions: %1").arg(g), icon: entry ? "entrances" : "transitions",
                       tip: entry ? qsTr("Drop on the start or the end of a clip: how it comes in or goes out")
                                  : qsTr("Drop on the start or the end of a video clip, or where two video clips overlap"),
                       items: catalog.filter(e => e.group === g).map(e => ({ kind: "transition", label: e.name, tip: e.tip, icon: entry ? "entrances" : "transitions", entry: e })) })
        }
        // Sound effects for clips with sound, one section a group (Volume, Delay and space, EQ and filters, ...).
        const fx = project.soundEffects
        const fxGroups = []
        for (const e of fx) if (fxGroups.indexOf(e.group) < 0) fxGroups.push(e.group)
        for (const g of fxGroups)
            out.push({ name: qsTr("Sound: %1").arg(g), icon: "waveform",
                       tip: qsTr("Drop on a clip with sound, or double-click for the selected one. Its settings are under the timeline, by the volume"),
                       items: fx.filter(e => e.group === g).map(e => ({ kind: "sound", label: e.name, tip: e.tip, icon: "waveform", effect: e.id })) })
        out.push({ name: qsTr("Templates"), icon: "templates", tip: qsTr("Several pictures in set places: the clips under the playhead fill them"),
                   items: project.templateLayouts.map(l => ({ kind: "template", label: l.name, tip: l.tip, icon: "templates", layout: l.layout })) })
        out.push({ name: qsTr("Zoom and motion"), icon: "motion", tip: qsTr("Zooms, and ready-made motion for a clip"),
                   items: [{ kind: "zoom", label: qsTr("Zoom"), tip: qsTr("Zoom in for 3 s; on the picture, where you let go"), icon: "zoom" },
                           { kind: "motion", label: qsTr("Slow zoom in"), tip: qsTr("Drop on a clip: slowly closer over its whole length"), icon: "motion", preset: "zoom-in" },
                           { kind: "motion", label: qsTr("Slow zoom out"), tip: qsTr("Drop on a clip: slowly further over its whole length"), icon: "motion", preset: "zoom-out" },
                           { kind: "motion", label: qsTr("Pan left"), tip: qsTr("Drop on a clip: drift left across it"), icon: "motion", preset: "pan-left" },
                           { kind: "motion", label: qsTr("Pan right"), tip: qsTr("Drop on a clip: drift right across it"), icon: "motion", preset: "pan-right" }] })
        const preset = p => {
            const args = { preset: p.name }
            if (p.duration !== undefined) args.duration = p.duration
            return { kind: "filter", label: p.name, tip: p.tip, icon: p.group === "Particles" ? "particles" : "effects", args: args }
        }
        out.push({ name: qsTr("Fades (whole picture)"), icon: "composite", tip: qsTr("On the Filters track: over everything. On a video clip: that clip only, attached to it"),
                   items: project.filterPresets.filter(p => p.group === "Fades").map(preset) })
        out.push({ name: qsTr("Looks"), icon: "effects", tip: qsTr("Ready-made looks: a few filters together. Drop on a video clip to attach to it, or on the Filters track for the whole picture"),
                   items: project.filterPresets.filter(p => p.group === undefined || p.group === "").map(preset) })
        out.push({ name: qsTr("Filters"), icon: "colour", tip: qsTr("One filter to build on. Drop on a video clip to attach to it, or on the Filters track for the whole picture"),
                   items: project.filterTypes.filter(t => t.group !== "Particles" && t.group !== "Transition")
                              .map(t => ({ kind: "filter", label: t.label, tip: t.tip, icon: "colour", args: { filters: [{ type: t.type }], name: t.label } })) })
        out.push({ name: qsTr("Particles"), icon: "particles", tip: qsTr("Dust, snow, sparks, smoke and more"),
                   items: project.filterPresets.filter(p => p.group === "Particles").map(preset) })
        out.push({ name: qsTr("Titles and annotations"), icon: "annotate", tip: qsTr("Text and marks drawn over the picture"),
                   items: [{ kind: "annotation", label: qsTr("Title"), icon: "annotate", annotation: "title", params: { text: qsTr("Title"), subtitle: "" }, tip: qsTr("A title card") },
                           { kind: "annotation", label: qsTr("Lower third"), icon: "annotate", annotation: "lower-third", params: { text: qsTr("Your name"), subtitle: qsTr("What you do") }, tip: qsTr("A name and a line under it") },
                           { kind: "annotation", label: qsTr("Callout"), icon: "callout", annotation: "callout", tip: qsTr("A note pointing at something") },
                           { kind: "annotation", label: qsTr("Step number"), icon: "annotate", annotation: "step", tip: qsTr("A numbered circle") },
                           { kind: "annotation", label: qsTr("Highlight"), icon: "annotate", annotation: "highlight", tip: qsTr("Dims all but a rectangle") },
                           { kind: "annotation", label: qsTr("Arrow"), icon: "annotate", annotation: "arrow", tip: qsTr("An arrow") },
                           { kind: "annotation", label: qsTr("Blur"), icon: "annotate", annotation: "blur", tip: qsTr("Blurs a rectangle: a password, an address") }] })
        out.push({ name: qsTr("Layers"), icon: "composite", tip: qsTr("How the timeline's tracks are put together"),
                   items: [{ kind: "composite", label: qsTr("Composite divider"), icon: "composite",
                             tip: qsTr("Filter tracks under it change the finished picture: whole-screen fades, looks and transitions over everything") }] })
        return out
    }
    property string search: ""
    function isFolded(name) { return ("|" + state.folded + "|").indexOf("|" + name + "|") >= 0 }
    function setFolded(name, shut) {
        const list = state.folded === "" ? [] : state.folded.split("|").filter(n => n !== name)
        if (shut) list.push(name)
        state.folded = list.join("|")
    }
    // Collapsed: an icon opens the sidebar on its section, with the others folded.
    function openSection(name) {
        state.folded = sections.map(s => s.name).filter(n => n !== name).join("|")
        tab = 1
        collapsed = false
    }

    // Something that can be dragged out: press and move to drag, double-click to add it at the playhead.
    component Draggable: MouseArea {
        id: area
        required property var payload
        property point pressAt
        property bool dragging: false
        hoverEnabled: true
        preventStealing: true
        cursorShape: dragging ? (bar.dragger.valid ? Qt.DragCopyCursor : Qt.ForbiddenCursor) : Qt.OpenHandCursor
        onPressed: mouse => {
            pressAt = Qt.point(mouse.x, mouse.y)
            dragging = false
        }
        onPositionChanged: mouse => {
            if (!pressed) return
            const scene = mapToItem(null, mouse.x, mouse.y)
            if (!dragging && Math.abs(mouse.x - pressAt.x) + Math.abs(mouse.y - pressAt.y) > 6) {
                dragging = true
                bar.dragger.begin(payload, scene)
            } else if (dragging) {
                bar.dragger.move(scene)
            }
        }
        onReleased: mouse => {
            if (dragging) bar.dragger.end(mapToItem(null, mouse.x, mouse.y))
            dragging = false
        }
        onCanceled: {
            if (dragging) bar.dragger.cancel()
            dragging = false
        }
        onDoubleClicked: bar.dragger.addAtPlayhead(payload)
    }

    FileDialog {
        id: stageDialog
        title: qsTr("Add files to the media")
        fileMode: FileDialog.OpenFiles
        nameFilters: [qsTr("Media, captions, fonts and models (*.mp4 *.mkv *.mov *.webm *.avi *.mp3 *.wav *.m4a *.aac *.flac *.ogg *.png *.jpg *.jpeg *.bmp *.gif *.webp *.srt *.ttf *.otf *.obj *.stl)"),
                      qsTr("All files (*)")]
        onAccepted: bar.stage(selectedFiles)
    }

    // Files that are part of a take (a recording, its speakers file, its webcams): offer the rest of the take,
    // linked as recorded.
    function stage(urls) {
        const others = bar.project.takeFilesFor(urls)
        if (others.length === 0) {
            bar.project.stageUrls(urls)
            return
        }
        takeDialog.urls = urls
        takeDialog.others = others
        takeDialog.open()
    }

    Dialog {
        id: takeDialog
        objectName: "takeDialog"
        property var urls: []
        property var others: []
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        width: Math.min(420, parent ? parent.width - 40 : 420)
        title: qsTr("Recorded together")
        Label {
            width: takeDialog.availableWidth
            wrapMode: Text.WordWrap
            text: qsTr("These were recorded together with what you are adding:\n\n%1\n\nAdd them too, linked as they were recorded?").arg(takeDialog.others.join("\n"))
        }
        footer: DialogButtonBox {
            Button {
                objectName: "takeBoth"
                text: qsTr("Add them, linked")
                DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
            }
            Button {
                text: qsTr("Only what I picked")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            }
        }
        onAccepted: bar.project.stageUrls(urls, true)
        onRejected: bar.project.stageUrls(urls)
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: 1
        spacing: 0

        // The tabs, and the button that collapses the sidebar to icons.
        GridLayout {
            Layout.fillWidth: true
            Layout.margins: 4
            columns: bar.collapsed ? 1 : 3
            columnSpacing: 2
            rowSpacing: 2
            ToolButton {
                objectName: "sidebarCollapse"
                Layout.alignment: Qt.AlignHCenter
                icon.source: Ui.icon(bar.collapsed ? "expand" : "collapse")
                icon.color: Ui.iconColor
                display: AbstractButton.IconOnly
                onClicked: bar.collapsed = !bar.collapsed
                ToolTip.visible: hovered
                ToolTip.text: bar.collapsed ? qsTr("Open the sidebar") : qsTr("Shrink the sidebar to icons")
            }
            Repeater {
                model: [{ name: qsTr("Media"), icon: "media", tip: qsTr("The project's files, to drag to the timeline or the picture. Drop files here to add them") },
                        { name: qsTr("Modifiers"), icon: "effects", tip: qsTr("Transitions, templates, zooms, looks, filters, particles and titles, to drag to the timeline or the picture") }]
                delegate: TabButton {
                    required property var modelData
                    required property int index
                    objectName: "sidebarTab" + index
                    Layout.fillWidth: !bar.collapsed
                    Layout.preferredWidth: bar.collapsed ? 40 : -1
                    checked: bar.tab === index
                    text: modelData.name
                    icon.source: Ui.icon(modelData.icon)
                    icon.color: Ui.iconColor
                    display: bar.collapsed ? AbstractButton.IconOnly : AbstractButton.TextBesideIcon
                    onClicked: bar.tab = index
                    ToolTip.visible: hovered
                    ToolTip.text: modelData.tip
                }
            }
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: bar.tab

            // Media.
            Item {
                DropArea {
                    id: fileDrop
                    objectName: "sidebarFileDrop"
                    anchors.fill: parent
                    keys: ["text/uri-list"]
                    onDropped: drop => {
                        if (!drop.hasUrls) return
                        const urls = drop.urls
                        drop.acceptProposedAction()
                        bar.stage(urls)
                    }
                }
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 4
                    Button {
                        objectName: "stageFiles"
                        Layout.fillWidth: !bar.collapsed
                        Layout.alignment: Qt.AlignHCenter
                        Layout.leftMargin: bar.collapsed ? 0 : 6
                        Layout.rightMargin: bar.collapsed ? 0 : 6
                        icon.source: Ui.icon("add")
                        icon.color: Ui.iconColor
                        display: bar.collapsed ? AbstractButton.IconOnly : AbstractButton.TextBesideIcon
                        text: qsTr("Add files…")
                        onClicked: stageDialog.open()
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Bring files into the media without putting them on the timeline: video, pictures, music and sound, .srt captions, fonts (.ttf, .otf) and 3D models (.obj, .stl). Or drop them here")
                    }
                    Button {
                        objectName: "openSoundEditor"
                        Layout.fillWidth: !bar.collapsed
                        Layout.alignment: Qt.AlignHCenter
                        Layout.leftMargin: bar.collapsed ? 0 : 6
                        Layout.rightMargin: bar.collapsed ? 0 : 6
                        icon.source: Ui.icon("waveform")
                        icon.color: Ui.iconColor
                        display: bar.collapsed ? AbstractButton.IconOnly : AbstractButton.TextBesideIcon
                        text: qsTr("Open Sound Editor…")
                        onClicked: bar.openSoundEditor()
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Record or edit a sound on a waveform in its own window. It saves back to this media palette. To edit a sound already here, right-click it")
                    }
                    Label {
                        visible: bar.project.mediaFiles.length === 0 && !bar.collapsed
                        Layout.fillWidth: true
                        Layout.margins: 10
                        wrapMode: Text.WordWrap
                        color: "#8a8a90"
                        text: qsTr("Your recordings show here. Drop music, pictures, video, captions, fonts or 3D models here to keep them ready, then drag them to the timeline or the picture.")
                    }
                    ListView {
                        id: mediaList
                        objectName: "sidebarMedia"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: 2
                        ScrollBar.vertical: ScrollBar {}
                        // In groups (recordings and video first), each group's name over its first file. Files recorded
                        // together stay together, under the first of them (the recording), whatever their kind.
                        readonly property var files: {
                            const order = [qsTr("Recordings and video"), qsTr("Pictures"), qsTr("Music and sound"), qsTr("Captions"), qsTr("Fonts"), qsTr("3D models")]
                            const all = bar.project.mediaFiles.map((m, i) => Object.assign({ group: bar.mediaGroup(m), place: i, sub: 0 }, m))
                            const lead = {}
                            for (const m of all) {
                                if (!m.link) continue
                                const l = lead[m.link]
                                if (!l || (m.video && !l.video)) lead[m.link] = m
                            }
                            for (const m of all) {
                                const l = m.link ? lead[m.link] : null
                                if (!l || l === m) continue
                                m.group = l.group
                                m.sub = m.place + 1
                                m.place = l.place
                            }
                            return all.sort((a, b) => (order.indexOf(a.group) - order.indexOf(b.group)) || (a.place - b.place) || (a.sub - b.sub))
                        }
                        model: files.length
                        delegate: Item {
                            id: mediaRow
                            required property int index
                            readonly property var m: mediaList.files[index] || ({ id: "", name: "", path: "", kind: "", video: false, duration: 0, uses: 0, missing: false, group: "" })
                            readonly property bool first: index === 0 || (mediaList.files[index - 1] || {}).group !== m.group
                            // Linked with the row above or below: recorded together.
                            readonly property bool linkUp: !!m.link && !first && (mediaList.files[index - 1] || {}).link === m.link
                            readonly property bool linkDown: !!m.link && (mediaList.files[index + 1] || {}).link === m.link
                            width: mediaList.width
                            height: row.height + (groupName.visible ? groupName.height : 0)
                            Label {
                                id: groupName
                                visible: mediaRow.first && !bar.collapsed
                                leftPadding: 8
                                topPadding: 6
                                bottomPadding: 2
                                text: mediaRow.m.group
                                color: "#8a8a90"
                                font.pixelSize: 11
                                font.bold: true
                            }
                        Rectangle {
                            id: row
                            y: groupName.visible ? groupName.height : 0
                            width: parent.width
                            height: bar.collapsed ? 40 : 46
                            radius: 4
                            color: mediaDrag.containsMouse ? "#27272a" : "transparent"
                            // The link mark: a little checkerboard down the left edge, joining files recorded together.
                            Image {
                                objectName: "mediaLink"
                                visible: !!mediaRow.m.link
                                x: 0
                                y: mediaRow.linkUp ? -2 : 6
                                width: 4
                                height: parent.height - y + (mediaRow.linkDown ? 2 : -6)
                                source: "qrc:/icons/link-checker.svg"
                                sourceSize: Qt.size(4, 4)
                                fillMode: Image.Tile
                                smooth: false
                                ToolTip.visible: linkHover.hovered
                                ToolTip.text: qsTr("Recorded together: dropping one on the timeline brings the others, linked")
                                HoverHandler { id: linkHover }
                            }
                            Rectangle {
                                id: thumb
                                x: bar.collapsed ? (parent.width - width) / 2 : 6
                                anchors.verticalCenter: parent.verticalCenter
                                width: bar.collapsed ? 36 : 64
                                height: bar.collapsed ? 32 : 36
                                radius: 3
                                color: "#0f0f12"
                                clip: true
                                Image {
                                    anchors.fill: parent
                                    visible: mediaRow.m.kind === "" && mediaRow.m.video && !mediaRow.m.missing
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                    sourceSize.height: 72
                                    source: visible ? "image://thumbnails/" + encodeURIComponent(mediaRow.m.path) + "@" + Math.round(Math.min(1, mediaRow.m.duration / 2) * 1000) : ""
                                }
                                IconImage {
                                    anchors.centerIn: parent
                                    visible: !(mediaRow.m.kind === "" && mediaRow.m.video) || mediaRow.m.missing
                                    width: 20
                                    height: 20
                                    source: Ui.icon(bar.mediaIcon(mediaRow.m))
                                    color: mediaRow.m.missing ? "#f87171" : Ui.iconColor
                                    sourceSize: Qt.size(40, 40)
                                }
                            }
                            Column {
                                visible: !bar.collapsed
                                anchors.left: thumb.right
                                anchors.leftMargin: 8
                                anchors.right: parent.right
                                anchors.rightMargin: 6
                                anchors.verticalCenter: parent.verticalCenter
                                Label {
                                    width: parent.width
                                    elide: Text.ElideMiddle
                                    text: mediaRow.m.name
                                    color: mediaRow.m.missing ? "#f87171" : "#e4e4e7"
                                }
                                Label {
                                    width: parent.width
                                    elide: Text.ElideRight
                                    font.pixelSize: 10
                                    color: "#8a8a90"
                                    text: [bar.duration(mediaRow.m.duration),
                                           mediaRow.m.missing ? qsTr("missing") : "",
                                           mediaRow.m.uses > 0 ? qsTr("used %n time(s)", "", mediaRow.m.uses) : qsTr("not used yet")].filter(s => s !== "").join(" · ")
                                }
                            }
                            Draggable {
                                id: mediaDrag
                                objectName: "media:" + mediaRow.m.name
                                anchors.fill: parent
                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                payload: ({ kind: "media", media: mediaRow.m, label: mediaRow.m.name, icon: bar.mediaIcon(mediaRow.m) })
                                onClicked: mouse => { if (mouse.button === Qt.RightButton) mediaMenu.popup() }
                                ToolTip.visible: containsMouse && !dragging
                                ToolTip.delay: 500
                                ToolTip.text: mediaRow.m.kind === "font" ? qsTr("%1\nDrag onto a title, lower third, callout or step number to use this font").arg(mediaRow.m.path)
                                            : mediaRow.m.kind === "model" ? qsTr("%1\nDrag to the picture or the timeline: a turning 3D model").arg(mediaRow.m.path)
                                            : mediaRow.m.kind === "captions" ? qsTr("%1\nDrag to the timeline: its captions start where you let go").arg(mediaRow.m.path)
                                            : qsTr("%1\nDrag to the timeline or the picture; double-click to add it at the playhead").arg(mediaRow.m.path)
                                              + (mediaRow.m.link ? "\n" + qsTr("Recorded together with the files linked to it: they come along, linked") : "")
                            }
                            Menu {
                                id: mediaMenu
                                MenuItem {
                                    objectName: "mediaEditAudio"
                                    text: qsTr("Edit in the audio editor")
                                    // Sound, and the sound of a video; not pictures, captions, fonts or models.
                                    enabled: mediaRow.m.kind === "" && !mediaRow.m.missing && !bar.pictureExt.test(mediaRow.m.path)
                                    onTriggered: bar.editAudio(mediaRow.m.path)
                                }
                                MenuItem {
                                    text: qsTr("Remove from the media")
                                    enabled: mediaRow.m.uses === 0
                                    onTriggered: bar.project.run("media.remove", { media: mediaRow.m.id })
                                }
                            }
                        }
                        }
                    }
                }
                Rectangle {
                    anchors.fill: parent
                    visible: fileDrop.containsDrag
                    color: "#3338bdf8"
                    border.color: "#38bdf8"
                    border.width: 2
                    Label {
                        anchors.centerIn: parent
                        width: parent.width - 16
                        wrapMode: Text.WordWrap
                        horizontalAlignment: Text.AlignHCenter
                        text: bar.collapsed ? "+" : qsTr("Drop to add to the media")
                    }
                }
            }

            // Modifiers.
            ColumnLayout {
                spacing: 4
                TextField {
                    objectName: "modifierSearch"
                    visible: !bar.collapsed
                    Layout.fillWidth: true
                    Layout.leftMargin: 6
                    Layout.rightMargin: 6
                    placeholderText: qsTr("Find a modifier")
                    onTextChanged: bar.search = text.trim().toLowerCase()
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Show only the modifiers whose name or description has these words")
                }
                // Collapsed: one icon a section; it opens the sidebar there.
                ListView {
                    visible: bar.collapsed
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: bar.sections
                    delegate: ToolButton {
                        required property var modelData
                        width: ListView.view.width
                        icon.source: Ui.icon(modelData.icon)
                        icon.color: Ui.iconColor
                        display: AbstractButton.IconOnly
                        onClicked: bar.openSection(modelData.name)
                        ToolTip.visible: hovered
                        ToolTip.text: modelData.name + "\n" + modelData.tip
                    }
                }
                ScrollView {
                    id: modifiersView
                    objectName: "sidebarModifiers"
                    visible: !bar.collapsed
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentWidth: availableWidth
                    clip: true
                    Column {
                        width: modifiersView.availableWidth
                        spacing: 2
                        Repeater {
                            model: bar.sections
                            delegate: Column {
                                id: section
                                required property var modelData
                                readonly property var shown: bar.search === "" ? modelData.items
                                    : modelData.items.filter(i => (i.label + " " + (i.tip || "")).toLowerCase().indexOf(bar.search) >= 0)
                                readonly property bool open: bar.search !== "" || !bar.isFolded(modelData.name)
                                width: parent.width
                                visible: shown.length > 0
                                ItemDelegate {
                                    width: parent.width
                                    height: 30
                                    icon.source: Ui.icon(section.modelData.icon)
                                    icon.color: Ui.iconColor
                                    text: (section.open ? "▾ " : "▸ ") + section.modelData.name.replace(/&/g, "&&") + "  (" + section.shown.length + ")"
                                    font.bold: true
                                    onClicked: bar.setFolded(section.modelData.name, section.open)
                                    ToolTip.visible: hovered
                                    ToolTip.delay: 500
                                    ToolTip.text: section.modelData.tip
                                }
                                Flow {
                                    visible: section.open
                                    width: parent.width - 12
                                    x: 6
                                    spacing: 4
                                    bottomPadding: 6
                                    Repeater {
                                        model: section.open ? section.shown : []
                                        delegate: Rectangle {
                                            id: chip
                                            required property var modelData
                                            objectName: "modifier:" + modelData.label
                                            width: (parent.width - 4) / 2
                                            height: 28
                                            radius: 4
                                            color: chipDrag.containsMouse ? "#3f3f46" : "#27272a"
                                            border.color: chipDrag.dragging ? "#38bdf8" : "transparent"
                                            Row {
                                                x: 6
                                                anchors.verticalCenter: parent.verticalCenter
                                                spacing: 6
                                                IconImage {
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    width: 14
                                                    height: 14
                                                    source: Ui.icon(chip.modelData.icon)
                                                    color: Ui.iconColor
                                                    sourceSize: Qt.size(28, 28)
                                                }
                                                Label {
                                                    width: chip.width - 32
                                                    elide: Text.ElideRight
                                                    font.pixelSize: 11
                                                    text: chip.modelData.label
                                                }
                                            }
                                            Draggable {
                                                id: chipDrag
                                                anchors.fill: parent
                                                payload: chip.modelData
                                                ToolTip.visible: containsMouse && !dragging
                                                ToolTip.delay: 400
                                                ToolTip.text: chip.modelData.label + (chip.modelData.tip ? "\n" + chip.modelData.tip : "")
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                Button {
                    visible: !bar.collapsed
                    Layout.fillWidth: true
                    Layout.margins: 6
                    flat: true
                    text: qsTr("Your own transitions…")
                    onClicked: Qt.openUrlExternally("file:///" + bar.project.userTransitionsFolder())
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Opens the folder for your own transitions: one .json file each, with a name, a type and a shader (see docs/editor.md). They show here the next time CanAwesome starts")
                }
            }
        }
    }
}
