// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl
import CanAwesome

// A drag from the sidebar (Media or Modifiers) to the timeline or the picture. While the button is held:
// over the timeline, the strip shows the track it would go on, or a line where a new track goes in; over
// the picture, it is added for real (one undo step) so the picture and the timeline show it, and taken back
// if the drag moves away; back over the sidebar, or anywhere it cannot go, it shows a "no" sign and letting
// go does nothing. One undo step for each drop.
//
// A payload is {kind, label, icon, ...}: media {media}; zoom; filter {args: filter.add's}; annotation
// {annotation, params}; transition {entry}; motion {preset}; template {layout}; composite; sound {effect} (a
// sound effect for a clip with sound).
Item {
    id: drag
    required property ProjectController project
    required property Item timeline
    required property Item preview
    required property Item sidebar
    // The title, lower third, callout or step selected now (a font dropped on the picture goes to it).
    property string textClip: ""

    property var payload: null
    readonly property bool active: payload !== null
    property point pos: Qt.point(0, 0)   // the pointer, in the window
    property string zone: ""             // sidebar, timeline, canvas, or "" (somewhere it cannot go)
    property bool valid: false
    property string reason: ""
    // A live trial on the picture is open (ProjectController.beginTrial): taken back without a trace
    // in the history, or kept when let go.
    property bool trying: false
    property point canvasAt: Qt.point(960, 540)
    signal placed(string clipId)

    // What it needs under it on the timeline (TimelineStrip.dropTargetAt).
    function need(p) {
        switch (p.kind) {
        case "media":
            return p.media.kind === "captions" ? "caption" : p.media.kind === "font" ? "clip:text"
                 : p.media.kind === "model" ? "overlay" : p.media.video ? "video" : "audio"
        case "zoom": return "zoom"
        case "filter": return "filter"
        case "annotation": return "overlay"
        case "transition": return "clip:transition"
        case "motion": return "clip:video"
        case "sound": return "clip:sound"
        case "template": return "template"
        case "composite": return "composite"
        }
        return ""
    }
    // How long it is on the timeline, seconds, when known (0: not known), so a clip that would overlap others
    // goes on a track beside them, and a filter attached to a clip shows how far it runs.
    function lengthOf(p) {
        switch (p.kind) {
        case "media":
            // A picture is put in for 5 s, as ProjectController::clipParams does.
            if (p.media.kind === "" && /\.(png|jpe?g|bmp|gif|webp|tiff?)$/i.test(p.media.path || "")) return 5
            return p.media.kind === "" ? (p.media.duration > 0 ? p.media.duration : 5) : p.media.kind === "model" ? 5 : 0
        case "filter": return p.args.duration !== undefined ? p.args.duration : 5
        case "annotation": return p.annotation === "title" || p.annotation === "lower-third" ? 4 : 3
        }
        return 0
    }
    // Whether it follows the pointer on the picture (else it goes at the playhead, wherever it is let go).
    function positioned(p) {
        return p.kind === "zoom" || (p.kind === "media" && (p.media.kind === "model" || (p.media.kind === "" && p.media.video && videoAt(preview.position) !== null)))
    }

    function inside(item, scene) {
        if (item === null || !item.visible) return null
        const p = item.mapFromItem(null, scene.x, scene.y)
        return p.x >= 0 && p.y >= 0 && p.x < item.width && p.y < item.height ? p : null
    }
    // The top video clip showing at `t`: {id, edge (the nearer end)}, or null.
    function videoAt(t) {
        const tracks = project.tracks
        for (let i = tracks.length - 1; i >= 0; --i) {
            if (tracks[i].kind !== "video" || tracks[i].hidden) continue
            const c = tracks[i].clips.find(c => !c.plugin && c.start <= t && t < c.start + c.duration)
            if (c !== undefined) return { id: c.id, edge: t < c.start + c.duration / 2 ? "start" : "end" }
        }
        return null
    }

    // The clip with sound to put a sound effect on at `t`: the selected one when it plays there, else the top
    // one heard there. Its id, or "".
    function soundAt(t) {
        const heard = (track, c) => !c.plugin && !c.freeze && !track.muted && c.start <= t && t < c.start + c.duration
                                    && (track.kind === "audio" || (track.kind === "video" && c.audio === true && c.volume > 0))
        const tracks = project.tracks
        for (const track of tracks)
            for (const c of track.clips)
                if (c.id === timeline.selectedClip && heard(track, c)) return c.id
        for (let i = tracks.length - 1; i >= 0; --i) {
            const c = tracks[i].clips.find(c => heard(tracks[i], c))
            if (c !== undefined) return c.id
        }
        return ""
    }

    function begin(p, scene) {
        payload = p
        zone = ""
        trying = false
        move(scene)
    }

    function move(scene) {
        pos = scene
        if (!active) return
        let local = inside(sidebar, scene)
        if (local !== null) {
            setZone("sidebar")
            valid = false
            reason = qsTr("Let go here to cancel")
            return
        }
        local = inside(timeline, scene)
        if (local !== null) {
            setZone("timeline")
            const h = timeline.dropTargetAt(local.x, local.y, need(payload), lengthOf(payload))
            timeline.dropHint = h
            valid = h.ok
            reason = h.ok ? "" : payload.kind === "composite" ? qsTr("The project already has a composite divider")
                               : payload.kind === "media" && payload.media.kind === "font" ? qsTr("Drop a font on a title, lower third, callout or step number")
                               : payload.kind === "sound" ? qsTr("Drop it on a clip with sound")
                               : qsTr("Drop it on a video clip")
            return
        }
        local = inside(preview, scene)
        if (local !== null) {
            const f = preview.canvasRect
            canvasAt = Qt.point(Math.round((local.x - f.x) / Math.max(1, f.width) * 1920), Math.round((local.y - f.y) / Math.max(1, f.height) * 1080))
            if (zone !== "canvas") {
                setZone("canvas")
                tryOnCanvas()
            } else if (positioned(payload)) {
                again.restart()
            }
            return
        }
        setZone("")
        valid = false
        reason = qsTr("Drop it on the timeline or the picture")
    }

    function end(scene) {
        if (!active) return
        again.stop()
        move(scene)
        again.stop()
        let id = ""
        if (zone === "timeline" && valid) {
            const h = timeline.dropHint
            id = perform({ canvas: false, at: h.at, track: h.track, newTrackAt: h.newTrackAt, clip: h.clip, edge: h.edge,
                          attach: h.attach === true, seconds: h.seconds || 0 })
        } else if (zone === "canvas") {
            if (positioned(payload)) {
                // Where the pointer is now, not where the last trial was.
                takeBackTrial()
                tryOnCanvas()
            }
            if (!valid) takeBackTrial()
            id = lastTrial
            if (trying) project.endTrial(true) // kept: one step in the history
            trying = false
        }
        finish()
        if (id !== "") placed(id)
    }

    // A double-click in the sidebar: added at the playhead, as if let go in the middle of the picture
    // (a transition or motion goes on the clip showing there).
    function addAtPlayhead(p) {
        if (active) return
        payload = p
        const id = perform({ canvas: true, at: preview.position, x: 960, y: 540, track: -1, newTrackAt: -1, clip: "", edge: "start" })
        payload = null
        if (id !== "") placed(id)
    }

    function cancel() {
        again.stop()
        takeBackTrial()
        finish()
    }

    function finish() {
        payload = null
        zone = ""
        valid = false
        reason = ""
        timeline.dropHint = null
        lastTrial = ""
    }

    function setZone(z) {
        if (z === zone) return
        if (zone === "canvas") takeBackTrial()
        if (zone === "timeline") timeline.dropHint = null
        zone = z
    }

    property string lastTrial: ""
    function tryOnCanvas() {
        takeBackTrial()
        project.beginTrial()
        trying = true
        const id = perform({ canvas: true, at: preview.position, x: canvasAt.x, y: canvasAt.y, track: -1, newTrackAt: -1, clip: "", edge: "start" })
        lastTrial = id
        valid = id !== ""
        if (!valid) reason = project.error !== "" ? project.error : qsTr("Nothing here to put it on")
    }
    function takeBackTrial() {
        if (!trying) return
        project.endTrial(false)
        trying = false
        lastTrial = ""
    }
    // Moving on the picture tries again where the pointer is, a few times a second.
    Timer {
        id: again
        interval: 60
        onTriggered: if (drag.zone === "canvas" && drag.active) {
            drag.takeBackTrial()
            drag.tryOnCanvas()
        }
    }

    // Adds it, as one undo step. Returns the clip added (or changed), or "".
    function perform(w) {
        project.beginUndoGroup(qsTr("Add %1").arg(payload.label))
        let id = ""
        try {
            id = add(payload, w)
        } finally {
            project.endUndoGroup()
        }
        return id || ""
    }

    function trackFor(kind, w) {
        if (w.newTrackAt >= 0) {
            const r = project.run("track.add", { kind: kind, at: w.newTrackAt })
            return r ? r.id : ""
        }
        return w.track >= 0 ? project.tracks[w.track].id : ""
    }

    function add(p, w) {
        const idOf = r => r !== undefined && r !== null && r.id !== undefined ? r.id : ""
        switch (p.kind) {
        case "media": {
            const where = { at: w.at }
            if (w.canvas) {
                if (p.media.kind === "" && p.media.video) {
                    // On top of the picture: half size where it was let go, or the whole frame when nothing shows there.
                    where.newTrackAt = timeline.pictureTop()
                    const over = videoAt(w.at) !== null
                    where.x = over ? w.x : 960
                    where.y = over ? w.y : 540
                    where.scale = over ? 0.5 : 1
                } else if (p.media.kind === "" ) {
                    where.newTrackAt = timeline.pictureTop()
                } else if (p.media.kind === "model") {
                    where.x = w.x
                    where.y = w.y
                } else if (p.media.kind === "font") {
                    where.clip = textClip
                }
            } else {
                if (w.track >= 0) where.track = w.track
                if (w.newTrackAt >= 0) where.newTrackAt = w.newTrackAt
                if (w.clip !== "") where.clip = w.clip
            }
            return project.dropMedia(p.media.id, where)
        }
        case "zoom": {
            const a = { start: w.at, duration: 3 }
            if (w.canvas) {
                a.x = Math.max(0, Math.min(1920, w.x))
                a.y = Math.max(0, Math.min(1080, w.y))
                a.scale = 2
            }
            return idOf(project.run("zoom.add", a))
        }
        case "filter": {
            if (!w.canvas && w.attach === true)
                return idOf(project.run("filter.attach", Object.assign({ clip: w.clip, start: w.at, duration: 5 }, p.args)))
            const a = Object.assign({ start: w.at, duration: 5 }, p.args)
            const t = w.canvas ? "" : trackFor("filter", w)
            if (t !== "") a.track = t
            return idOf(project.run("filter.add", a))
        }
        case "annotation": {
            const a = { kind: p.annotation, start: w.canvas ? Math.max(0, w.at - 0.4) : w.at,
                        duration: p.annotation === "title" || p.annotation === "lower-third" ? 4 : 3 }
            if (p.params !== undefined) a.params = p.params
            const t = w.canvas ? "" : trackFor("overlay", w)
            if (t !== "") a.track = t
            return idOf(project.run("annotation.add", a))
        }
        case "transition":
        case "motion": {
            const c = w.canvas ? videoAt(w.at) : { id: w.clip, edge: w.edge }
            if (c === null || c.id === "") return ""
            if (p.kind === "motion") return project.run("clip.motion-preset", { clip: c.id, preset: p.preset }) ? c.id : ""
            return project.applyTransition(c.id, c.edge, p.entry, w.canvas ? 0 : (w.seconds || 0)) ? c.id : ""
        }
        case "sound": {
            const id = w.canvas ? soundAt(w.at) : w.clip
            if (id === "") return ""
            return project.run("clip.add-sound-fx", { clip: id, effect: p.effect }) ? id : ""
        }
        case "template":
            return project.addTemplate(p.layout, w.at, Math.max(3, project.duration - w.at))
        case "composite": {
            const a = { kind: "composite" }
            if (!w.canvas && w.newTrackAt >= 0) a.at = w.newTrackAt
            return idOf(project.run("track.add", a))
        }
        }
        return ""
    }

    // The thing being dragged, by the pointer; a "no" sign where letting go does nothing.
    Rectangle {
        objectName: "dragGhost"
        visible: drag.active
        x: Math.max(0, Math.min(drag.pos.x + 14, drag.width - width))
        y: Math.max(0, Math.min(drag.pos.y + 12, drag.height - height))
        width: ghostRow.width + 16
        height: ghostRow.height + 10
        radius: 6
        color: "#e61c1c20"
        border.color: drag.valid ? "#38bdf8" : "#f87171"
        Row {
            id: ghostRow
            x: 8
            y: 5
            spacing: 8
            // The "no" sign: a ring with a bar across it.
            Item {
                width: 22
                height: 22
                visible: !drag.valid
                anchors.verticalCenter: parent.verticalCenter
                Rectangle {
                    anchors.fill: parent
                    radius: width / 2
                    color: "transparent"
                    border.color: "#f87171"
                    border.width: 3
                }
                Rectangle {
                    anchors.centerIn: parent
                    width: parent.width - 4
                    height: 3
                    rotation: -45
                    color: "#f87171"
                }
            }
            IconImage {
                color: Ui.iconColor
                visible: drag.valid && drag.payload !== null && drag.payload.icon !== undefined
                anchors.verticalCenter: parent.verticalCenter
                width: 18
                height: 18
                source: drag.payload !== null && drag.payload.icon !== undefined ? Ui.icon(drag.payload.icon) : ""
                sourceSize: Qt.size(36, 36)
            }
            Column {
                anchors.verticalCenter: parent.verticalCenter
                Label {
                    text: drag.payload !== null ? drag.payload.label : ""
                    color: "#e4e4e7"
                    font.pixelSize: 12
                }
                Label {
                    visible: text !== ""
                    text: drag.valid ? "" : drag.reason
                    color: "#fca5a5"
                    font.pixelSize: 10
                }
            }
        }
    }
}
