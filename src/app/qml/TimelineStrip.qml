// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl
import CanAwesome

// The project's tracks as rows of clips under the preview. Click empty space to move the playhead and
// clear the selection; click a clip to select it. Drag a clip to move it (sideways in time, up or down
// to another track) and drag its edges to trim it. Each gesture is one undoable command when you let
// go. Moves and trims snap to the playhead, the markers and other clips' edges. Ctrl+wheel zooms around the
// pointer, the wheel scrolls; zoom 1 (1:1) fits the whole project. Alt+wheel makes the tracks taller or shorter,
// Shift+wheel scrolls them up and down; the two chips over the track names show both zooms and put them back to
// 1:1. A track collapses to a thin strip (the arrow by its name). A ruler on top shows the time. Right-click a
// clip for cut, copy, paste, delete, properties, grouping and more; right-click empty space on a track to paste
// there. A group folds part of the timeline into one element: double-click it to work inside it, where the strip
// shows just its tracks until it is closed.
// A clip let go over others goes on the track beside them, or a new one (in front, or behind when let go high in the
// row). A filter clip let go on a video track goes in a filter layer just in front of it. Filters attached to a clip
// show as bands along its top, transitions as wedges at its ends, and a transition between clips on two video
// tracks as a checkered band joining them.
Rectangle {
    id: strip
    required property ProjectController project
    required property real position     // playhead, seconds
    property string selectedClip: ""
    signal seekRequested(real seconds)
    // From the clip menu, for the selected clip: cut, copy, paste, duplicate, delete, ripple-delete, split,
    // separate-audio, remove-transitions, properties. The window runs them, as it does their shortcuts.
    // Link and unlink (clips of one recording) and pinning to the timeline run here.
    signal clipAction(string action)
    // "Paste here" on empty track space: the track's id and the time, seconds.
    signal pasteRequested(string track, real at)
    // Something has been copied or cut: what it is ("" for media, else its plugin) and paste can go.
    property bool canPaste: false
    property string pasteKind: ""
    // While a clip is moved or trimmed, the clips linked to it (same link) show where they will land too:
    // shifted by liveShift (a move), their start by liveStartShift and their end by liveEndShift (trims).
    property string liveLink: ""
    property string liveFrom: ""
    property real liveShift: 0
    property real liveStartShift: 0
    property real liveEndShift: 0
    function followGesture(c, shift, startShift, endShift) {
        liveLink = c.linked === true ? (c.link || "") : ""
        liveFrom = c.id
        liveShift = shift
        liveStartShift = startShift
        liveEndShift = endShift
    }
    function endGesture() { liveLink = ""; liveFrom = ""; liveShift = 0; liveStartShift = 0; liveEndShift = 0 }

    // The links between clips recorded together, drawn as a band of little squares in the gap between them:
    // [{link, upper, lower (track rows), start, end (seconds: where both play), broken (one is unlinked)}].
    readonly property var linkBands: {
        const groups = {}
        const tracks = project.tracks
        for (let r = 0; r < tracks.length; ++r)
            for (const c of tracks[r].clips)
                if ((c.link || "") !== "") (groups[c.link] = groups[c.link] || []).push({ row: r, start: c.start, end: c.start + c.duration, linked: c.linked === true })
        const out = []
        for (const k in groups) {
            const g = groups[k].sort((a, b) => a.row - b.row || a.start - b.start)
            for (let i = 1; i < g.length; ++i) {
                const a = g[i - 1], b = g[i]
                if (a.row === b.row) continue
                const start = Math.max(a.start, b.start), end = Math.min(a.end, b.end)
                out.push({ link: k, upper: a.row, lower: b.row, start: end > start ? start : Math.min(a.start, b.start),
                           end: end > start ? end : Math.min(a.start, b.start), broken: !a.linked || !b.linked })
            }
        }
        return out
    }
    // The marked part (I and O keys), in seconds; below 0: not set. Shaded on the ruler and the tracks.
    property real rangeIn: -1
    property real rangeOut: -1

    readonly property real span: Math.max(project.duration * 1.1, 10)
    // 1 shows the whole span; higher shows less of it, down to a few frames.
    property real zoom: 1
    readonly property real maxZoom: Math.max(1, span * 30 / Math.max(1, width - header)) // 30 px per frame at 30 fps
    // The time at the left edge of the clip area, seconds.
    property real scrollSeconds: 0
    readonly property real visibleSeconds: span / zoom
    readonly property real pxPerSecond: (width - header) / span * zoom
    readonly property int header: 120
    // Vertical zoom: 1 is the usual track height (1:1); Alt+wheel, Alt+= and Alt+- change it, Alt+0 resets it.
    property real rowScale: 1
    readonly property real minRowScale: 0.5
    readonly property real maxRowScale: 4
    readonly property int rowHeight: Math.round(34 * rowScale)
    // A collapsed track: a thin strip that still shows where its clips are.
    readonly property int collapsedHeight: 12
    readonly property int rulerHeight: 18
    // While a group is open: the trail back out of it, above the ruler.
    readonly property var openGroups: project.openGroups
    readonly property var openGroup: openGroups.length > 0 ? openGroups[openGroups.length - 1] : null
    readonly property int crumbHeight: openGroup !== null ? 24 : 0
    readonly property int rowsTop: crumbHeight + rulerHeight + 4
    // The rows scroll up and down when they are taller than the strip (Shift+wheel, or the bar on the right).
    property real scrollY: 0
    readonly property real maxScrollY: Math.max(0, rowsTop + rowsHeight + rowHeight / 2 - height)
    function clampScrollY(s) { return Math.max(0, Math.min(s, maxScrollY)) }
    onMaxScrollYChanged: scrollY = clampScrollY(scrollY)

    // While a group is open the strip shows just its tracks.
    function inScope(t) { return openGroup === null || openGroup.tracks.indexOf(t.id) >= 0 }
    function trackRowHeight(t) { return !inScope(t) ? 0 : t.collapsed === true ? collapsedHeight : rowHeight }
    // Each track's top, counted from the first row; the last entry is the bottom of the last row.
    readonly property var rowTops: {
        const out = [0]
        let y = 0
        for (const t of project.tracks) {
            y += trackRowHeight(t)
            out.push(y)
        }
        return out
    }
    readonly property real rowsHeight: rowTops[rowTops.length - 1]
    // Track i's top in strip coordinates (i = the track count gives the bottom of the last row).
    function rowY(i) { return rowsTop + rowTops[Math.max(0, Math.min(i, rowTops.length - 1))] - scrollY }
    function rowH(i) { return i >= 0 && i < project.tracks.length ? rowTops[i + 1] - rowTops[i] : 0 }
    // The shown track under strip y, or -1.
    function rowIndexAt(y) {
        const rel = y - rowsTop + scrollY
        for (let i = 0; i < project.tracks.length; ++i)
            if (rel >= rowTops[i] && rel < rowTops[i + 1]) return i
        return -1
    }
    // The gap between shown rows nearest strip y: 0 is above the first track, the track count below the last.
    function boundaryAt(y) {
        const rel = y - rowsTop + scrollY
        const n = project.tracks.length
        let best = n, bestD = Infinity
        for (let i = 0; i <= n; ++i) {
            const shown = (i < n && rowH(i) > 0) || (i > 0 && rowH(i - 1) > 0) || n === 0
            if (!shown) continue
            const d = Math.abs(rowTops[i] - rel)
            if (d < bestD) { bestD = d; best = i }
        }
        return best
    }
    function zoomRows(factor) {
        rowScale = Math.max(minRowScale, Math.min(maxRowScale, rowScale * factor))
    }
    function taller() { zoomRows(1.25) }
    function shorter() { zoomRows(1 / 1.25) }
    function resetHeight() { rowScale = 1 }
    // Groups. Opening one shows just its tracks with its time in view; closing it puts the view back as it was.
    property var viewStack: []
    function findClip(id) {
        for (const t of project.tracks)
            for (const c of t.clips)
                if (c.id === id) return { clip: c, track: t }
        return null
    }
    function openGroupClip(id) {
        const found = findClip(id)
        if (found === null || found.clip.plugin !== "group") return
        const c = found.clip
        Qt.callLater(() => {
            const view = { zoom: zoom, scrollSeconds: scrollSeconds, scrollY: scrollY }
            if (project.run("group.open", { clip: id }) === undefined) return
            viewStack = viewStack.concat([view])
            selectedClip = ""
            scrollY = 0
            showRange(c.start, c.start + c.duration)
        })
    }
    // Closes the open group (all of them with `all`) and selects the group it folded back into.
    function closeGroup(all) {
        Qt.callLater(() => {
            let last = null
            do {
                const r = project.run("group.close", {})
                if (r === undefined) break
                last = r
                if (viewStack.length > 0) {
                    const v = viewStack[viewStack.length - 1]
                    viewStack = viewStack.slice(0, -1)
                    zoom = v.zoom
                    scrollSeconds = clampScroll(v.scrollSeconds)
                    scrollY = v.scrollY
                }
            } while (all && project.openGroups.length > 0)
            if (last !== null && last.clip) selectedClip = last.clip
        })
    }
    // Folds from..to (seconds) of every video, sound and callout track with a clip there into a group.
    function groupRange(from, to) {
        Qt.callLater(() => {
            const r = project.run("group.make", { from: from, to: to })
            if (r !== undefined) selectedClip = r.clip
        })
    }
    // Folds clip `id` and the clips linked to it (their tracks, over its time) into a group.
    function groupClip(id) {
        const found = findClip(id)
        if (found === null) return
        const c = found.clip
        const tracks = [found.track.id]
        if (c.linked === true && (c.link || "") !== "") {
            for (const t of project.tracks)
                if (tracks.indexOf(t.id) < 0 && t.clips.some(o => o.link === c.link && o.linked === true))
                    tracks.push(t.id)
        }
        Qt.callLater(() => {
            const r = project.run("group.make", { from: c.start, to: c.start + c.duration, tracks: tracks })
            if (r !== undefined) selectedClip = r.clip
        })
    }
    function ungroupClip(id) {
        Qt.callLater(() => {
            if (project.run("group.ungroup", { clip: id }) !== undefined) selectedClip = ""
        })
    }
    // Collapses or expands every track, as one undo step.
    function collapseAll(collapse) {
        const ids = project.tracks.filter(t => t.kind !== "composite" && (t.collapsed === true) !== collapse && inScope(t)).map(t => t.id)
        if (ids.length === 0) return
        Qt.callLater(() => {
            project.beginUndoGroup(collapse ? qsTr("Collapse tracks") : qsTr("Expand tracks"))
            for (const id of ids) project.run("track.set", { track: id, collapsed: collapse })
            project.endUndoGroup()
        })
    }
    // Shows from..to (seconds) across the strip, with a little room either side.
    function showRange(from, to) {
        const len = Math.max(0.5, to - from)
        zoom = Math.max(1, Math.min(maxZoom, span / (len * 1.1)))
        scrollSeconds = clampScroll(from - len * 0.05)
    }
    // Off: moves and trims land where the pointer lets go.
    property bool snapping: true
    readonly property real snapPx: snapping ? 8 : 0

    color: "#151517"
    // Half a row under the last track: room to drop something from the sidebar on a new track there.
    implicitHeight: rowsTop + Math.max(rowHeight, rowsHeight) + rowHeight / 2
    clip: true

    function toSeconds(x) { return Math.max(0, scrollSeconds + (x - header) / pxPerSecond) }
    function timeX(t) { return header + (t - scrollSeconds) * pxPerSecond }
    function clampScroll(s) { return Math.max(0, Math.min(s, span - visibleSeconds)) }
    // Zoom by `factor`, keeping the time under x (a strip coordinate) where it is.
    function zoomAt(factor, x) {
        const t = toSeconds(x)
        zoom = Math.max(1, Math.min(maxZoom, zoom * factor))
        scrollSeconds = clampScroll(t - (x - header) / pxPerSecond)
    }
    function zoomIn() { zoomAt(1.5, Math.max(header, Math.min(width, timeX(position)))) }
    function zoomOut() { zoomAt(1 / 1.5, Math.max(header, Math.min(width, timeX(position)))) }
    function zoomToFit() { zoom = 1; scrollSeconds = 0 }
    onSpanChanged: scrollSeconds = clampScroll(scrollSeconds)
    onWidthChanged: scrollSeconds = clampScroll(scrollSeconds)
    // Keep the playhead in view while it moves (playing, or stepping frames).
    onPositionChanged: {
        if (zoom <= 1) return
        if (position < scrollSeconds || position > scrollSeconds + visibleSeconds * 0.95)
            scrollSeconds = clampScroll(position - visibleSeconds * 0.1)
    }

    // A ruler step that leaves at least 70 px between labels.
    function rulerStep() {
        const steps = [1 / 30, 0.1, 0.25, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800, 3600]
        for (const s of steps)
            if (s * pxPerSecond >= 70) return s
        return 7200
    }
    function timeLabel(t, step) {
        const m = Math.floor(t / 60)
        const s = t - m * 60
        const sec = step < 1 ? s.toFixed(step < 0.1 ? 2 : 1) : Math.round(s).toString()
        return m > 0 ? m + ":" + (s < 10 ? "0" : "") + sec : sec + "s"
    }

    // The nearest snap point to `t` (seconds) within snapPx, or t itself. Points: 0, the playhead, the
    // markers, and every clip edge except those of the clip being edited.
    function snap(t, exceptClip) {
        let best = t
        let bestPx = snapPx
        const consider = p => {
            const d = Math.abs(p - t) * pxPerSecond
            if (d < bestPx) { bestPx = d; best = p }
        }
        consider(0)
        consider(position)
        for (const m of project.markers) consider(m.at)
        for (const track of project.tracks)
            for (const c of track.clips)
                if (c.id !== exceptClip) { consider(c.start); consider(c.start + c.duration) }
        return best
    }

    // A clip moving to `start`: snap whichever of its edges lands nearer a snap point.
    function snapMove(start, duration, clipId) {
        const s = snap(start, clipId)
        const e = snap(start + duration, clipId) - duration
        if (s === start) return e
        if (e === start) return s
        return Math.abs(s - start) <= Math.abs(e - start) ? s : e
    }

    // The shown track nearest strip y: the first or last shown one above or below the rows.
    function trackIndexAt(y) {
        const i = rowIndexAt(y)
        if (i >= 0) return i
        let first = -1, last = -1
        for (let k = 0; k < project.tracks.length; ++k) {
            if (rowH(k) <= 0) continue
            if (first < 0) first = k
            last = k
        }
        if (first < 0) return 0
        return y < rowY(first) ? first : last
    }

    // Commands run after the gesture's handler returns: the change rebuilds these delegates.
    function runLater(name, params) {
        Qt.callLater(() => project.run(name, params))
    }

    // A drag from the sidebar: where it would land (from dropTargetAt), drawn while the button is held.
    property var dropHint: null
    // The composite divider's index, or the track count when there is none.
    function compositeAt() {
        const i = project.tracks.findIndex(t => t.kind === "composite")
        return i < 0 ? project.tracks.length : i
    }
    // Where a new track that makes the picture goes in (core's Project::pictureTop): under the whole-picture
    // filter tracks (and the zoom and caption tracks among and over them), so those filters still cover it.
    function pictureTop() {
        const top = compositeAt()
        let i = top
        let whole = false
        while (i > 0) {
            const t = project.tracks[i - 1]
            if (t.kind !== "zoom" && t.kind !== "caption" && !(t.kind === "filter" && t.whole === true)) break
            whole = whole || t.kind === "filter"
            --i
        }
        return whole ? i : top
    }
    function trackLabel(i) {
        const t = project.tracks[i]
        return t === undefined ? "" : t.name !== "" ? t.name : qsTr("Track %1").arg(i + 1)
    }
    // Whether track i has room for [from, from + length), leaving clip `except` out.
    function roomOn(i, from, length, except) {
        const t = project.tracks[i]
        return t !== undefined && t.clips.every(c => c.id === except || c.start + c.duration <= from + 1e-6 || from + length <= c.start + 1e-6)
    }
    // Something of `kind` let go on row r over clips already there, `fy` pixels down the row: it goes on the track
    // beside it (behind, the row above, when let go in the row's top third; else in front, the row below) when that
    // track is of its kind and has room, else on a new track there. Returns {track, newTrackAt, label}.
    function besideOccupied(r, fy, from, length, except, kind) {
        const front = fy >= rowH(r) * 0.35
        const n = front ? r + 1 : r - 1
        if (n >= 0 && n < project.tracks.length && project.tracks[n].kind === kind && roomOn(n, from, length, except))
            return { track: n, newTrackAt: -1, label: qsTr("On %1: it would overlap a clip here").arg(trackLabel(n)) }
        const at = front ? Math.min(r + 1, Math.max(r, pictureTop())) : r
        return { track: -1, newTrackAt: at, label: front ? qsTr("New track in front: it would overlap a clip here")
                                                         : qsTr("New track behind: it would overlap a clip here") }
    }
    // A transition let go where two video clips on different tracks overlap goes on the one in front (the lower row)
    // for as long as they overlap (up to 5 s): at its start when it comes in over the other, at its end when it
    // leaves to it. The clip under the pointer is the one in front when it can be, and the end nearer the pointer
    // wins. A clip that starts and ends inside the other gets the transition's own length. Returns the drop's
    // fields for dropTargetAt, or null.
    function overlapAt(r, at) {
        const tracks = project.tracks
        if (r < 0 || r >= tracks.length || tracks[r].kind !== "video") return null
        const playing = t => t.clips.find(c => !c.plugin && c.start <= at && at < c.start + c.duration)
        const here = playing(tracks[r])
        if (here === undefined) return null
        let best = null
        for (let i = 0; i < tracks.length; ++i) {
            if (i === r || tracks[i].kind !== "video") continue
            const other = playing(tracks[i])
            if (other === undefined) continue
            const front = i > r ? other : here
            const back = i > r ? here : other
            const frontEnd = front.start + front.duration, backEnd = back.start + back.duration
            const from = Math.max(front.start, back.start), to = Math.min(frontEnd, backEnd)
            if (to - from < 0.1) continue
            const startsIn = front.start >= back.start - 1e-6, endsIn = frontEnd <= backEnd + 1e-6
            for (const edge of ["start", "end"]) {
                if (edge === "start" ? !startsIn : !endsIn) continue // the front clip's end is not over the other
                const score = (front === here ? 0 : 1e6) + Math.abs(at - (edge === "start" ? front.start : frontEnd)) + Math.abs(i - r) * 1e-3
                if (best === null || score < best.score)
                    best = { score: score, i: i, front: front, back: back, edge: edge, inside: startsIn && endsIn, from: from, to: to }
            }
        }
        if (best === null) return null
        const front = best.front, frontEnd = front.start + front.duration
        const seconds = best.inside ? 0 : Math.min(5, best.to - best.from)
        const length = seconds > 0 ? seconds : Math.min(1, front.duration / 2)
        return { track: Math.max(best.i, r), clip: front.id, edge: best.edge, clipStart: front.start, clipDuration: front.duration,
                 overlap: true, backTrack: Math.min(best.i, r), seconds: seconds,
                 hintFrom: best.edge === "start" ? front.start : frontEnd - length, hintTo: best.edge === "start" ? front.start + length : frontEnd,
                 label: qsTr("Transition between %1 and %2").arg(front.name).arg(best.back.name) }
    }

    // Where something dragged to (x, y) would land. `need` is the track kind it goes on (video, audio, overlay,
    // filter), "zoom" or "caption" (their one track, made when needed), "template" (a track of its own at the
    // back), "composite" (the divider) or a clip: "clip:video" (motion), "clip:transition" (a transition: also
    // where two video clips overlap), "clip:text" (fonts) or "clip:sound" (a sound effect: a clip with sound). `length` (seconds) is how long it is, when known: a
    // clip that would overlap others goes on a track beside them. A filter let go on a video clip attaches to it.
    // Returns {ok, at (seconds), track (an existing track's index, or -1), newTrackAt (where a new track goes
    // in, or -1), clip, edge ("start" or "end": the clip's nearer half), clipStart, clipDuration, label (what
    // will happen, when it is not plain)}, with attach and length for a filter on a clip, and overlap, backTrack,
    // seconds, hintFrom and hintTo for a transition between two clips.
    function dropTargetAt(x, y, need, length) {
        const n = project.tracks.length
        const r = rowIndexAt(y)
        const fy = r >= 0 ? y - rowY(r) : 0
        const h = r >= 0 ? rowH(r) : rowHeight
        const at = snap(toSeconds(Math.max(header, x)), "")
        const len = length > 0 ? length : 0
        const out = { ok: true, at: at, track: -1, newTrackAt: -1, clip: "", edge: "start", clipStart: 0, clipDuration: 0, label: "" }
        const row = r >= 0 && r < n ? project.tracks[r] : null
        const divider = compositeAt()
        if (need === "clip:transition") {
            const o = overlapAt(r, at)
            if (o !== null) return Object.assign(out, o)
            need = "clip:video"
        }
        if (need === "filter" && row !== null && row.kind === "video") {
            const c = row.clips.find(c => !c.plugin && c.start <= at && at < c.start + c.duration)
            if (c !== undefined) {
                out.track = r
                out.clip = c.id
                out.attach = true
                out.clipStart = c.start
                out.clipDuration = c.duration
                out.length = len > 0 ? len : 5
                out.label = qsTr("Attach to %1").arg(c.name)
                return out
            }
        }
        if (need === "clip:video" || need === "clip:text" || need === "clip:sound") {
            const texts = ["title", "lower-third", "callout", "step"]
            const fits = c => need === "clip:video" ? !c.plugin && row.kind === "video"
                            : need === "clip:sound" ? !c.plugin && !c.freeze && (row.kind === "audio" || (row.kind === "video" && c.audio === true && c.volume > 0))
                            : texts.indexOf(c.plugin) >= 0
            const c = row === null ? undefined : row.clips.find(c => c.start <= at && at < c.start + c.duration && fits(c))
            if (c === undefined) {
                out.ok = false
                return out
            }
            out.track = r
            out.clip = c.id
            out.edge = at < c.start + c.duration / 2 ? "start" : "end"
            out.clipStart = c.start
            out.clipDuration = c.duration
            if (need === "clip:sound") out.label = qsTr("Add to %1").arg(c.name || "")
            return out
        }
        if (need === "template") {
            out.newTrackAt = 0
            return out
        }
        if (need === "zoom" || need === "caption") {
            const i = project.tracks.findIndex(t => t.kind === need)
            if (i >= 0) out.track = i
            else out.newTrackAt = divider
            return out
        }
        const boundary = boundaryAt(y)
        if (need === "composite") {
            if (divider < n) {
                out.ok = false
                return out
            }
            // Only filter tracks may follow it.
            let last = 0
            for (let i = 0; i < n; ++i) if (project.tracks[i].kind !== "filter") last = i + 1
            out.newTrackAt = Math.max(boundary, last)
            return out
        }
        const edge = Math.min(7, h / 4)
        if (row !== null && row.kind === need && fy > edge && fy < h - edge) {
            if (len > 0 && (need === "video" || need === "audio" || need === "overlay") && !roomOn(r, at, len, "")) {
                const b = besideOccupied(r, fy, at, len, "", need)
                out.track = b.track
                out.newTrackAt = b.newTrackAt
                out.label = b.label
                return out
            }
            out.track = r
            return out
        }
        out.newTrackAt = need === "filter" ? boundary : Math.min(boundary, pictureTop())
        return out
    }

    // A clip `c` dragged from row `fromRow` to row r (its middle `fy` pixels down that row), to start at `start`:
    // where it goes when that is not simply there. A filter clip let go on a video track goes in a filter layer just
    // in front of it (one already there with room, or a new one); a clip that would overlap others goes on a track
    // beside them (besideOccupied). Returns a drop hint (as dropTargetAt's) or null.
    function moveTarget(c, fromRow, r, fy, start) {
        const tracks = project.tracks
        const from = tracks[fromRow], to = tracks[r]
        if (from === undefined || to === undefined) return null
        if ((c.plugin || "") === "filter" && to.kind === "video") {
            const n = r + 1
            if (n < tracks.length && tracks[n].kind === "filter" && tracks[n].whole !== true && roomOn(n, start, c.duration, c.id))
                return { ok: true, at: start, track: n, newTrackAt: -1, clip: "", layer: true,
                         label: qsTr("Into the filter layer in front of %1").arg(trackLabel(r)) }
            return { ok: true, at: start, track: -1, newTrackAt: n, clip: "", layer: true,
                     label: qsTr("New filter layer in front of %1: it changes it and what is behind it").arg(trackLabel(r)) }
        }
        if (to.kind !== from.kind || (to.kind !== "video" && to.kind !== "audio" && to.kind !== "overlay")) return null
        if (roomOn(r, start, c.duration, c.id)) return null
        return Object.assign({ ok: true, at: start, clip: "" }, besideOccupied(r, fy, start, c.duration, c.id, to.kind))
    }
    // Lets go of a clip move that moveTarget redirected: onto that track, or a new one made for it, in one undo step.
    function moveInto(c, start, hint, kind) {
        const id = c.id, at = start, h = hint
        const f = project.filters.find(x => x.id === id)
        const scope = f !== undefined ? f.params.scope : undefined
        Qt.callLater(() => {
            const before = project.undoCount()
            project.beginUndoGroup(h.layer ? qsTr("Move filter into a layer") : qsTr("Move clip"))
            let ok = false
            try {
                let track = h.track >= 0 ? project.tracks[h.track].id : ""
                if (track === "") {
                    const t = project.run("track.add", { kind: h.layer ? "filter" : kind, at: h.newTrackAt, name: h.layer ? qsTr("Filter layer") : "" })
                    track = t ? t.id : ""
                }
                ok = track !== "" && project.run("clip.move", { clip: id, start: at, track: track }) !== undefined
                // A layer changes what is behind it: a filter for the finished frame or what is in front no longer fits.
                if (ok && h.layer && (scope === "frame" || scope === "above")) project.run("filter.set", { clip: id, scope: "below" })
            } finally {
                project.endUndoGroup()
            }
            if (!ok && project.undoCount() > before) project.undo()
        })
    }

    // Whether a clip of `plugin` ("" for media) may go on a track of `kind` (as core's place() decides).
    function trackTakes(kind, plugin) {
        if (kind === "composite") return false
        if (plugin === "zoom" || plugin === "caption" || plugin === "filter") return kind === plugin
        if (plugin === "mouse" || kind === "mouse") return plugin === "mouse" && kind === "mouse"
        if (plugin === "group") return kind === "video" || kind === "audio" || kind === "overlay"
        if (plugin !== "") return kind === "overlay"
        return kind === "video" || kind === "audio"
    }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onPressed: mouse => {
            if (mouse.button === Qt.RightButton) {
                const r = strip.rowIndexAt(mouse.y)
                if (mouse.x < strip.header || r < 0 || mouse.y < strip.rowsTop) return
                spaceMenu.openFor(strip.project.tracks[r], strip.snap(strip.toSeconds(mouse.x), ""))
                return
            }
            strip.selectedClip = ""
            strip.seekRequested(strip.toSeconds(mouse.x))
        }
        onPositionChanged: mouse => { if (pressed) strip.seekRequested(strip.toSeconds(mouse.x)) }
        onWheel: wheel => {
            // Alt turns a wheel sideways on some systems: take whichever way it went.
            const d = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.angleDelta.x
            if (wheel.modifiers & Qt.AltModifier) {
                strip.zoomRows(Math.pow(1.0015, d))
            } else if (wheel.modifiers & Qt.ShiftModifier) {
                strip.scrollY = strip.clampScrollY(strip.scrollY - d / 120 * strip.rowHeight)
            } else if (wheel.modifiers & Qt.ControlModifier) {
                strip.zoomAt(Math.pow(1.0015, wheel.angleDelta.y), Math.max(strip.header, wheel.x))
            } else {
                const d = wheel.angleDelta.x !== 0 ? wheel.angleDelta.x : wheel.angleDelta.y
                strip.scrollSeconds = strip.clampScroll(strip.scrollSeconds - d / 120 * strip.visibleSeconds / 10)
            }
        }
    }

    // Time ruler.
    Item {
        id: ruler
        x: strip.header
        y: strip.crumbHeight
        width: strip.width - strip.header
        height: strip.rulerHeight
        visible: strip.project.tracks.length > 0
        readonly property real step: strip.rulerStep()
        readonly property int first: Math.floor(strip.scrollSeconds / step)
        Repeater {
            model: Math.ceil(strip.visibleSeconds / ruler.step) + 2
            delegate: Item {
                required property int index
                readonly property real t: (ruler.first + index) * ruler.step
                x: (t - strip.scrollSeconds) * strip.pxPerSecond
                height: ruler.height
                visible: x >= -1 && x <= ruler.width
                Rectangle { width: 1; height: 6; anchors.bottom: parent.bottom; color: "#52525b" }
                Label {
                    x: 3
                    y: 1
                    font.pixelSize: 10
                    color: "#8a8a90"
                    text: strip.timeLabel(parent.t, ruler.step)
                }
            }
        }
    }

    // The marked part: a band on the ruler and a light wash over the tracks.
    Item {
        id: range
        objectName: "markedRange"
        readonly property real from: strip.rangeIn >= 0 ? strip.rangeIn : 0
        readonly property real to: strip.rangeOut >= 0 ? strip.rangeOut : strip.project.duration
        readonly property real leftX: Math.max(strip.header, strip.timeX(from))
        readonly property real rightX: Math.min(strip.width, strip.timeX(to))
        visible: strip.project.tracks.length > 0 && (strip.rangeIn >= 0 || strip.rangeOut >= 0) && to > from && rightX > leftX
        x: leftX
        y: strip.crumbHeight
        width: rightX - leftX
        height: strip.height - y
        z: 1
        Rectangle { width: parent.width; height: strip.rulerHeight; color: "#3b82f6"; opacity: 0.35 }
        Rectangle { y: strip.rulerHeight; width: parent.width; height: parent.height - y; color: "#3b82f6"; opacity: 0.08 }
        Rectangle { visible: strip.rangeIn >= 0; width: 2; height: parent.height; color: "#60a5fa" }
        Rectangle { visible: strip.rangeOut >= 0; x: parent.width - 2; width: 2; height: parent.height; color: "#60a5fa" }
    }

    Label {
        anchors.centerIn: parent
        visible: strip.project.tracks.length === 0
        color: "#8a8a90"
        text: qsTr("Add media to start a timeline")
    }

    // The rows, under the ruler, scrolled by scrollY. A drag of a clip shows above them.
    Item {
        id: rowsView
        objectName: "rows"
        y: strip.rowsTop
        width: parent.width
        height: Math.max(0, strip.height - y)
        clip: true
      Item {
        id: rowsHolder
        y: -strip.scrollY
        width: parent.width
        height: strip.rowsHeight
        // The rows and clips are counted, not handed the lists: a list is new after every edit, and a
        // Repeater given a new list re-creates every delegate in it. With a count, a delegate is only
        // re-created when the count changes; otherwise it reads its new data by index.
        Repeater {
            model: strip.project.tracks.length
            delegate: Item {
                id: row
                required property int index
                readonly property var modelData: strip.project.tracks[index] || ({ id: -1, name: "", kind: "", clips: [] })
                readonly property bool collapsed: modelData.collapsed === true
                width: strip.width
                y: strip.rowTops[index] || 0
                height: strip.rowH(index)
                visible: height > 0
                z: clipsRepeater.dragging ? 1 : 0

                // Track name, over any clip scrolled to the left of the clip area.
                Rectangle {
                    width: strip.header
                    height: parent.height
                    z: 3
                    color: strip.color
                }
                // Collapse the track to a thin strip, or open it out again (one undo step, saved with the project).
                Text {
                    id: collapseMark
                    objectName: "trackCollapse"
                    z: 3
                    x: 2
                    width: 12
                    anchors.verticalCenter: parent.verticalCenter
                    visible: row.modelData.kind !== "composite"
                    horizontalAlignment: Text.AlignHCenter
                    text: row.collapsed ? "▸" : "▾"
                    font.pixelSize: row.collapsed ? 9 : 11
                    color: collapseArea.containsMouse ? "#f4f4f5" : "#8a8a90"
                    MouseArea {
                        id: collapseArea
                        anchors.fill: parent
                        anchors.margins: -2
                        hoverEnabled: true
                        onClicked: strip.project.run("track.set", { track: row.modelData.id, collapsed: !row.collapsed })
                        ToolTip.visible: containsMouse
                        ToolTip.delay: 500
                        ToolTip.text: row.collapsed ? qsTr("Expand this track") : qsTr("Collapse this track to a thin strip")
                    }
                }
                // Double-click the name to rename the track.
                Label {
                    id: trackName
                    z: 3
                    width: strip.header - 18 - (toggles.visible ? toggles.width : 0)
                    x: 15
                    anchors.verticalCenter: parent.verticalCenter
                    elide: Text.ElideRight
                    font.pointSize: row.collapsed ? 7 : Qt.application.font.pointSize
                    color: "#a1a1aa"
                    visible: !nameField.visible
                    text: row.modelData.name !== "" ? row.modelData.name : qsTr("Track %1").arg(row.index + 1)
                    MouseArea {
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        onClicked: mouse => {
                            if (mouse.button === Qt.RightButton) trackMenu.openFor(row.modelData, trackName)
                        }
                        onDoubleClicked: mouse => {
                            if (mouse.button !== Qt.LeftButton) return
                            nameField.text = row.modelData.name
                            nameField.visible = true
                            nameField.forceActiveFocus()
                            nameField.selectAll()
                        }
                        ToolTip.visible: containsMouse
                        ToolTip.text: qsTr("Double-click to rename; right-click for more")
                    }
                }
                TextField {
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("The track's name. Enter keeps it, Escape cancels")
                    id: nameField
                    objectName: "trackNameField"
                    z: 4
                    visible: false
                    x: 2
                    width: strip.header - 4 - toggles.width
                    height: Math.max(20, parent.height - 6)
                    anchors.verticalCenter: parent.verticalCenter
                    font.pixelSize: 11
                    onAccepted: {
                        if (text !== row.modelData.name) strip.project.run("track.set", { track: row.modelData.id, name: text })
                        visible = false
                    }
                    onActiveFocusChanged: if (!activeFocus) visible = false
                    Keys.onEscapePressed: visible = false
                }
                // Hide (video, callout, caption and zoom tracks) and mute (tracks with sound), one undo step each.
                Row {
                    id: toggles
                    z: 3
                    visible: !row.collapsed && row.height >= 20
                    x: strip.header - width - 4
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2
                    readonly property bool canHide: row.modelData.kind !== "audio" && row.modelData.kind !== "composite"
                    readonly property bool canMute: row.modelData.kind === "video" || row.modelData.kind === "audio" || row.modelData.kind === "mouse"
                    Repeater {
                        model: [
                            { key: "hidden", shown: toggles.canHide, icon: "👁", tipOn: qsTr("Hide this track in the preview and the export"),
                              tipOff: qsTr("Hidden: show this track again") },
                            { key: "muted", shown: toggles.canMute, icon: "🔊", tipOn: qsTr("Mute this track's sound"),
                              tipOff: qsTr("Muted: turn this track's sound back on") }
                        ]
                        delegate: Rectangle {
                            id: toggle
                            required property var modelData
                            readonly property bool off: row.modelData[modelData.key] === true
                            objectName: "track-" + modelData.key
                            visible: modelData.shown
                            width: 18
                            height: 18
                            radius: 3
                            color: off ? "#7f1d1d" : toggleArea.containsMouse ? "#3f3f46" : "transparent"
                            Text {
                                anchors.centerIn: parent
                                text: toggle.modelData.icon
                                font.pixelSize: 11
                                opacity: toggle.off ? 0.45 : 0.85
                            }
                            // A slash over the icon while it is off.
                            Rectangle {
                                visible: toggle.off
                                anchors.centerIn: parent
                                width: 16
                                height: 2
                                rotation: -45
                                color: "#fca5a5"
                            }
                            MouseArea {
                                id: toggleArea
                                anchors.fill: parent
                                hoverEnabled: true
                                onClicked: {
                                    const change = { track: row.modelData.id }
                                    change[toggle.modelData.key] = !toggle.off
                                    strip.project.run("track.set", change)
                                }
                                ToolTip.visible: containsMouse
                                ToolTip.text: toggle.off ? toggle.modelData.tipOff : toggle.modelData.tipOn
                            }
                        }
                    }
                }

                // The composite divider: what is above it makes the picture; filter tracks under it change the
                // finished frame (whole-screen fades and looks).
                Rectangle {
                    objectName: "compositeDivider"
                    visible: row.modelData.kind === "composite"
                    x: strip.header
                    width: strip.width - strip.header
                    height: parent.height
                    color: "#22f59e0b"
                    Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width
                        height: 2
                        color: "#f59e0b"
                    }
                    Label {
                        x: 12
                        anchors.verticalCenter: parent.verticalCenter
                        leftPadding: 6
                        rightPadding: 6
                        font.pixelSize: 10
                        color: "#fbbf24"
                        text: qsTr("Composite: filter tracks below this line change the finished picture")
                        background: Rectangle { color: strip.color; radius: 3 }
                    }
                }

                Repeater {
                    id: clipsRepeater
                    property bool dragging: false
                    model: row.modelData.clips.length
                    delegate: Rectangle {
                        id: clip
                        objectName: "clip-" + modelData.id
                        required property int index
                        readonly property var modelData: row.modelData.clips[index]
                                                         || ({ id: -1, name: "", path: "", start: 0, duration: 0, in: 0 })
                        readonly property bool selected: strip.selectedClip === modelData.id
                        // While a gesture runs, the clip shows where it will land.
                        property real liveStart: modelData.start
                        property real liveDuration: modelData.duration
                        property int trackOffset: 0
                        readonly property bool busy: move.active || leftEdge.active || rightEdge.active
                        // Linked to the clip being moved or trimmed: it goes along.
                        readonly property bool following: strip.liveLink !== "" && modelData.linked === true
                                                          && modelData.link === strip.liveLink && modelData.id !== strip.liveFrom
                        readonly property real shownStart: busy ? liveStart
                                                         : following ? Math.max(0, modelData.start + strip.liveShift + strip.liveStartShift)
                                                         : modelData.start
                        readonly property real shownDuration: busy ? liveDuration
                                                            : following ? modelData.duration - strip.liveStartShift + strip.liveEndShift
                                                            : modelData.duration

                        x: strip.timeX(shownStart)
                        // Moved up or down a track: where that track is, however tall the rows between.
                        readonly property real offsetY: (strip.rowTops[row.index + trackOffset] || 0) - (strip.rowTops[row.index] || 0)
                        y: (row.collapsed ? 2 : 3) + offsetY
                        // Over its neighbours when filters attached to it run on past its end.
                        z: busy || following ? 2 : (modelData.attached || []).length > 0 ? 1 : 0
                        width: Math.max(2, shownDuration * strip.pxPerSecond)
                        height: Math.max(4, row.height - (row.collapsed ? 4 : 6))
                        radius: row.collapsed ? 2 : 4
                        // Groups in green, with the tracks they hold drawn as lines along the top.
                        readonly property bool groupClip: modelData.plugin === "group"
                        // Callouts in amber, media in blue.
                        readonly property bool callout: (modelData.plugin || "") !== "" && !groupClip
                        // Zooms in teal.
                        readonly property bool zoomClip: modelData.plugin === "zoom"
                        // Captions in violet.
                        readonly property bool captionClip: modelData.plugin === "caption"
                        // Filters in rose.
                        readonly property bool filterClip: modelData.plugin === "filter"
                        // Mouse actions in slate, their clicks and right clicks marked along them.
                        readonly property bool mouseClip: modelData.plugin === "mouse"
                        color: mouseClip ? (busy ? "#5b6b84" : selected ? "#52617a" : "#3d4a5f")
                             : groupClip ? (busy ? "#3f9a62" : selected ? "#368a56" : "#2b6e45")
                             : zoomClip ? (busy ? "#1fb5a8" : selected ? "#17988d" : "#117a71")
                             : filterClip ? (busy ? "#e0527f" : selected ? "#cc3f6c" : "#a8325a")
                             : captionClip ? (busy ? "#9a6ee0" : selected ? "#8a5cd4" : "#6c43b0")
                             : callout ? (busy ? "#d99a1e" : selected ? "#c98a12" : "#a36f0c")
                                       : (busy ? "#4f7fd8" : selected ? "#4a72c0" : "#3a5f9f")
                        border.color: selected ? "#f4f4f5" : mouseClip ? "#94a3b8" : groupClip ? "#6ee7a0" : zoomClip ? "#2dd4bf" : filterClip ? "#fb7aa5" : captionClip ? "#b794f4" : callout ? "#f0b93a" : "#6b93e0"
                        border.width: selected ? 2 : 1
                        // A hidden track's clips are dimmed.
                        opacity: (move.active && trackOffset !== 0 ? 0.85 : 1) * (row.modelData.hidden ? 0.4 : 1)

                        function reset() {
                            liveStart = Qt.binding(() => modelData.start)
                            liveDuration = Qt.binding(() => modelData.duration)
                            trackOffset = 0
                        }
                        // Re-made mid-gesture (the tracks changed under it): what it showed the others goes too.
                        Component.onDestruction: if (busy || strip.liveFrom === modelData.id) strip.endGesture()
                        // Pinned to the timeline: it is not moved, and its start is not trimmed.
                        readonly property bool timePinned: modelData.timePinned === true

                        // A mouse clip's clicks (yellow) and right clicks (blue) as ticks where they fall in it.
                        Repeater {
                            id: clickMarks
                            readonly property var clipData: clip.modelData
                            readonly property real clipHeight: clip.height
                            model: !clip.mouseClip || row.collapsed ? []
                                 : (clip.modelData.clickTimes || []).map(t => ({ t: t, right: false }))
                                       .concat((clip.modelData.rightClickTimes || []).map(t => ({ t: t, right: true })))
                            delegate: Rectangle {
                                required property var modelData
                                readonly property real at: clickMarks.clipData.freeze ? -1 : (modelData.t - clickMarks.clipData.in) / (clickMarks.clipData.speed || 1)
                                visible: at >= 0 && at <= clickMarks.clipData.duration
                                x: at * strip.pxPerSecond - width / 2
                                y: modelData.right ? clickMarks.clipHeight * 0.5 : 3
                                z: 2
                                width: 2
                                height: clickMarks.clipHeight * 0.5 - 3
                                color: modelData.right ? "#5aa9ff" : "#ffc733"
                                opacity: 0.85
                            }
                        }
                        // Keyframes as small diamonds along the bottom edge, where they fall in the clip.
                        Repeater {
                            id: keyMarks
                            // For the delegates, where `clip` is the Rectangle's own property.
                            readonly property var clipData: clip.modelData
                            readonly property real clipHeight: clip.height
                            model: row.collapsed ? [] : clip.modelData.keyframes || []
                            delegate: Rectangle {
                                required property var modelData
                                readonly property real at: (modelData.at - keyMarks.clipData.in) / (keyMarks.clipData.speed || 1) // seconds into the clip
                                visible: at >= 0 && at <= keyMarks.clipData.duration
                                x: at * strip.pxPerSecond - width / 2
                                y: keyMarks.clipHeight - height / 2 - 6
                                z: 3
                                width: 8
                                height: 8
                                rotation: 45
                                color: "#fbbf24"
                                border.color: "#1b1b1f"
                                border.width: 1
                            }
                        }
                        // Pictures of a video clip, one at the start of each tile, faded under the name and the sound.
                        // Only the tiles on screen are asked for; each is decoded once (image://thumbnails).
                        Item {
                            id: thumbs
                            objectName: "clipThumbnails"
                            readonly property real tile: Math.round((clip.height - 2) * 16 / 9)
                            readonly property real shownFrom: Math.max(0, strip.header - clip.x)
                            readonly property real shownTo: Math.min(clip.width, strip.width - clip.x)
                            readonly property bool wanted: !clip.callout && !row.collapsed && clip.modelData.video === true && row.modelData.kind === "video" && clip.modelData.path !== ""
                                                           && clip.width >= tile && shownTo > shownFrom
                            readonly property int first: Math.floor(shownFrom / tile)
                            // For the delegates, where `clip` is an Image's own property.
                            readonly property string path: clip.modelData.path || ""
                            readonly property real inPoint: clip.modelData.in
                            readonly property real speed: clip.modelData.freeze ? 0 : (clip.modelData.speed || 1)
                            anchors.fill: parent
                            anchors.margins: 1
                            clip: true
                            visible: wanted
                            opacity: clip.selected ? 0.7 : 0.5
                            Repeater {
                                model: thumbs.wanted ? Math.ceil(thumbs.shownTo / thumbs.tile) - thumbs.first : 0
                                delegate: Image {
                                    required property int index
                                    readonly property real at: (thumbs.first + index) * thumbs.tile
                                    x: at
                                    width: Math.min(thumbs.tile, thumbs.width - at)
                                    height: thumbs.height
                                    clip: true
                                    horizontalAlignment: Image.AlignLeft
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                    sourceSize.height: Math.ceil(thumbs.height * Screen.devicePixelRatio)
                                    // Rounded to a tenth of a second, so zooming reuses pictures already made.
                                    source: "image://thumbnails/" + encodeURIComponent(thumbs.path) + "@"
                                            + Math.round((thumbs.inPoint + at / strip.pxPerSecond * thumbs.speed) * 10) * 100
                                }
                            }
                        }
                        // The clip's sound as a loudness outline. Only the part on screen is drawn, so a long clip
                        // zoomed in stays a small canvas.
                        Canvas {
                            id: wave
                            objectName: "clipWaveform"
                            readonly property real shownFrom: Math.max(0, strip.header - clip.x)
                            readonly property real shownTo: Math.min(clip.width, strip.width - clip.x)
                            readonly property bool wanted: !clip.callout && !row.collapsed && clip.modelData.audio === true && shownTo - shownFrom > 2
                            readonly property var peaks: {
                                strip.project.waveformVersion // asks again when a waveform is ready
                                if (!wanted) return []
                                const speed = clip.modelData.speed || 1
                                const from = clip.modelData.in + shownFrom / strip.pxPerSecond * speed
                                const to = clip.modelData.in + shownTo / strip.pxPerSecond * speed
                                return strip.project.peaks(clip.modelData.media, from, to, Math.max(1, Math.ceil((shownTo - shownFrom) / 2)))
                            }
                            x: shownFrom
                            y: 2
                            width: Math.max(0, shownTo - shownFrom)
                            height: parent.height - 4
                            visible: wanted && peaks.length > 0
                            onPeaksChanged: requestPaint()
                            onPaint: {
                                const ctx = getContext("2d")
                                ctx.reset()
                                if (peaks.length === 0) return
                                ctx.fillStyle = clip.selected ? "rgba(255,255,255,0.38)" : "rgba(255,255,255,0.26)"
                                const mid = height / 2
                                const w = width / peaks.length
                                // Shaped by the clip's volume and fades, as the export will sound.
                                const d = clip.modelData
                                const volume = d.volume === undefined ? 1 : d.volume
                                for (let i = 0; i < peaks.length; ++i) {
                                    const t = (shownFrom + (i + 0.5) * w) / strip.pxPerSecond // seconds into the clip
                                    let g = volume
                                    if (d.fadeIn > 0 && t < d.fadeIn) g *= t / d.fadeIn
                                    if (d.fadeOut > 0 && d.duration - t < d.fadeOut) g *= Math.max(0, d.duration - t) / d.fadeOut
                                    // A square root lifts quiet speech so it shows next to loud parts.
                                    const h = Math.max(0.5, Math.sqrt(Math.min(1, peaks[i] * g)) * mid)
                                    ctx.fillRect(i * w, mid - h, Math.max(1, w - 0.5), h * 2)
                                }
                            }
                        }

                        // A group: a line along the top for each track it holds, as if they were stacked inside.
                        Column {
                            visible: clip.groupClip && !row.collapsed
                            x: 4
                            y: 3
                            spacing: 2
                            Repeater {
                                model: clip.groupClip ? Math.min(4, clip.modelData.groupTracks || 0) : 0
                                delegate: Rectangle {
                                    width: Math.max(0, clip.width - 8)
                                    height: 1
                                    color: "#6ee7a0"
                                    opacity: 0.55
                                }
                            }
                        }
                        Label {
                            anchors.fill: parent
                            anchors.rightMargin: 6
                            visible: !row.collapsed
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                            color: "#f4f4f5"
                            font.pixelSize: 11
                            anchors.leftMargin: pinMark.visible ? 20 : 6
                            text: clip.groupClip ? "▣ " + qsTr("%1 · %n track(s)", "", clip.modelData.groupTracks || 0).arg(clip.modelData.name)
                                  : clip.modelData.freeze ? qsTr("Freeze: %1").arg(clip.modelData.name)
                                  : (clip.modelData.speed || 1) !== 1 ? clip.modelData.name + "  " + (clip.modelData.speed * 100).toFixed(0) + "%" : clip.modelData.name
                        }
                        // Pinned to the timeline: it stays at its time. Right-click to unpin it.
                        IconImage {
                            id: pinMark
                            objectName: "pinMark"
                            visible: clip.timePinned && clip.width > 30 && !row.collapsed
                            x: 4
                            anchors.verticalCenter: parent.verticalCenter
                            width: 12
                            height: 12
                            sourceSize: Qt.size(24, 24)
                            source: Ui.icon("pin")
                            color: "#fbbf24"
                            HoverHandler { id: pinHover }
                            ToolTip.visible: pinHover.hovered
                            ToolTip.delay: 500
                            ToolTip.text: qsTr("Pinned to the timeline: it stays at this time. Right-click to unpin it")
                        }

                        // Takes the press, so the strip underneath does not seek or clear the selection; a
                        // drag below still takes over from it.
                        TapHandler {
                            gesturePolicy: TapHandler.WithinBounds
                            onTapped: strip.selectedClip = clip.modelData.id
                            // Double-click a group to open it and work inside it.
                            onDoubleTapped: if (clip.groupClip) strip.openGroupClip(clip.modelData.id)
                        }
                        // Right-click selects the clip and opens its menu at the pointer.
                        TapHandler {
                            acceptedButtons: Qt.RightButton
                            gesturePolicy: TapHandler.WithinBounds
                            onPressedChanged: {
                                if (!pressed) return
                                strip.selectedClip = clip.modelData.id
                                clipMenu.openFor(clip.modelData, row.modelData)
                            }
                        }

                        // The body moves the clip; the grips at its edges trim it. Kept apart so a drag that
                        // starts on a grip never moves the clip.
                        Item {
                            anchors.fill: parent
                            anchors.leftMargin: Math.min(6, clip.width / 4)
                            anchors.rightMargin: Math.min(6, clip.width / 4)

                            DragHandler {
                                id: move
                                target: null
                                enabled: !clip.timePinned
                                onActiveChanged: {
                                    clipsRepeater.dragging = active
                                    if (active) {
                                        strip.selectedClip = clip.modelData.id
                                        return
                                    }
                                    // Over other clips, or a filter over a video track: where moveTarget sends it.
                                    const hint = strip.dropHint
                                    strip.dropHint = null
                                    if (hint !== null && hint.ok && (hint.track >= 0 || hint.newTrackAt >= 0)) {
                                        const c = clip.modelData, start = clip.liveStart
                                        clip.reset()
                                        strip.endGesture()
                                        strip.moveInto(c, start, hint, row.modelData.kind)
                                        return
                                    }
                                    const params = { clip: clip.modelData.id, start: clip.liveStart }
                                    const to = row.index + clip.trackOffset
                                    if (clip.trackOffset !== 0) params.track = strip.project.tracks[to].id
                                    const changed = Math.abs(clip.liveStart - clip.modelData.start) > 1e-6 || clip.trackOffset !== 0
                                    clip.reset()
                                    strip.endGesture()
                                    if (changed) strip.runLater("clip.move", params)
                                }
                                onTranslationChanged: {
                                    // Only while dragging: the handler also resets its translation when a press
                                    // starts or ends, and that must not leave this clip or its links drawn elsewhere.
                                    if (!active) return
                                    const raw = Math.max(0, clip.modelData.start + translation.x / strip.pxPerSecond)
                                    clip.liveStart = Math.max(0, strip.snapMove(raw, clip.modelData.duration, clip.modelData.id))
                                    strip.followGesture(clip.modelData, clip.liveStart - clip.modelData.start, 0, 0)
                                    const rowY = strip.rowY(row.index) + row.height / 2 + translation.y
                                    clip.trackOffset = strip.trackIndexAt(rowY) - row.index
                                    const to = row.index + clip.trackOffset
                                    strip.dropHint = strip.moveTarget(clip.modelData, row.index, to,
                                                                      rowY - strip.rowY(to), clip.liveStart)
                                }
                            }
                        }

                        // Trim handles: a grip at each edge.
                        Rectangle {
                            width: 6
                            height: parent.height
                            radius: 2
                            color: leftEdge.active || leftHover.hovered ? "#f4f4f5" : "transparent"
                            HoverHandler { id: leftHover; cursorShape: clip.timePinned ? Qt.ArrowCursor : Qt.SizeHorCursor }
                            DragHandler {
                                id: leftEdge
                                target: null
                                enabled: !clip.timePinned
                                yAxis.enabled: false
                                onActiveChanged: {
                                    if (active) {
                                        strip.selectedClip = clip.modelData.id
                                        return
                                    }
                                    const to = clip.liveStart
                                    const changed = Math.abs(to - clip.modelData.start) > 1e-6
                                    clip.reset()
                                    strip.endGesture()
                                    if (changed) strip.runLater("clip.trim", { clip: clip.modelData.id, edge: "start", to: to })
                                }
                                onTranslationChanged: {
                                    if (!active) return
                                    const end = clip.modelData.start + clip.modelData.duration
                                    let t = strip.snap(clip.modelData.start + translation.x / strip.pxPerSecond, clip.modelData.id)
                                    t = Math.max(0, Math.min(t, end - 0.01))
                                    clip.liveStart = t
                                    clip.liveDuration = end - t
                                    strip.followGesture(clip.modelData, 0, t - clip.modelData.start, 0)
                                }
                            }
                        }
                        Rectangle {
                            width: 6
                            height: parent.height
                            anchors.right: parent.right
                            radius: 2
                            color: rightEdge.active || rightHover.hovered ? "#f4f4f5" : "transparent"
                            HoverHandler { id: rightHover; cursorShape: Qt.SizeHorCursor }
                            DragHandler {
                                id: rightEdge
                                target: null
                                yAxis.enabled: false
                                onActiveChanged: {
                                    if (active) {
                                        strip.selectedClip = clip.modelData.id
                                        return
                                    }
                                    const to = clip.modelData.start + clip.liveDuration
                                    const changed = Math.abs(clip.liveDuration - clip.modelData.duration) > 1e-6
                                    clip.reset()
                                    strip.endGesture()
                                    if (changed) strip.runLater("clip.trim", { clip: clip.modelData.id, edge: "end", to: to })
                                }
                                onTranslationChanged: {
                                    if (!active) return
                                    const end = strip.snap(clip.modelData.start + clip.modelData.duration + translation.x / strip.pxPerSecond,
                                                           clip.modelData.id)
                                    clip.liveDuration = Math.max(0.01, end - clip.modelData.start)
                                    strip.followGesture(clip.modelData, 0, 0, clip.liveDuration - clip.modelData.duration)
                                }
                            }
                        }

                        // Its transitions: a wedge over the part each plays, from the clip's edge. Drag the wedge's
                        // inner edge to make it longer or shorter.
                        Repeater {
                            id: wedges
                            // For the delegates, where `clip` is an Item's own property.
                            readonly property var host: clip.modelData
                            readonly property real hostWidth: clip.width
                            readonly property real hostHeight: clip.height
                            model: [{ key: "transitionIn", at: "start" }, { key: "transitionOut", at: "end" }]
                            delegate: Item {
                                id: wedge
                                required property var modelData
                                readonly property var t: wedges.host[modelData.key] || null
                                readonly property bool atStart: modelData.at === "start"
                                property real liveDuration: -1
                                readonly property real seconds: liveDuration >= 0 ? liveDuration : t !== null ? t.duration : 0
                                objectName: "transitionWedge"
                                visible: t !== null && wedges.hostWidth > 12
                                width: Math.min(wedges.hostWidth, seconds * strip.pxPerSecond)
                                height: wedges.hostHeight
                                x: atStart ? 0 : wedges.hostWidth - width
                                z: 3
                                Canvas {
                                    anchors.fill: parent
                                    onWidthChanged: requestPaint()
                                    onPaint: {
                                        const ctx = getContext("2d")
                                        ctx.reset()
                                        ctx.fillStyle = "rgba(255,255,255,0.2)"
                                        ctx.strokeStyle = "rgba(255,255,255,0.75)"
                                        ctx.lineWidth = 1
                                        ctx.beginPath()
                                        // From nothing at the clip's edge to all of it where the transition ends.
                                        if (wedge.atStart) {
                                            ctx.moveTo(0, height)
                                            ctx.lineTo(width, 0)
                                            ctx.lineTo(0, 0)
                                        } else {
                                            ctx.moveTo(width, height)
                                            ctx.lineTo(0, 0)
                                            ctx.lineTo(width, 0)
                                        }
                                        ctx.closePath()
                                        ctx.fill()
                                        ctx.beginPath()
                                        ctx.moveTo(wedge.atStart ? 0 : width, height)
                                        ctx.lineTo(wedge.atStart ? width : 0, 0)
                                        ctx.stroke()
                                    }
                                }
                                Rectangle {
                                    objectName: "transitionGrip"
                                    visible: wedge.width > 10
                                    x: wedge.atStart ? wedge.width - width / 2 - 1 : -width / 2 + 1
                                    width: 6
                                    height: parent.height
                                    radius: 2
                                    color: wedgeDrag.active || wedgeHover.hovered ? "#fde68a" : "transparent"
                                    HoverHandler { id: wedgeHover; cursorShape: Qt.SizeHorCursor }
                                    ToolTip.visible: wedgeHover.hovered && !wedgeDrag.active
                                    ToolTip.delay: 400
                                    ToolTip.text: wedge.t === null ? "" : qsTr("%1, %2 s: drag to make it longer or shorter")
                                                                         .arg(wedge.t.type).arg(wedge.seconds.toFixed(2))
                                    DragHandler {
                                        id: wedgeDrag
                                        target: null
                                        yAxis.enabled: false
                                        onTranslationChanged: {
                                            const d = (wedge.atStart ? 1 : -1) * translation.x / strip.pxPerSecond
                                            wedge.liveDuration = Math.max(0.1, Math.min(5, wedges.host.duration, wedge.t.duration + d))
                                        }
                                        onActiveChanged: {
                                            if (active || wedge.t === null) return
                                            const seconds = wedge.liveDuration
                                            wedge.liveDuration = -1
                                            if (seconds > 0 && Math.abs(seconds - wedge.t.duration) > 1e-3)
                                                strip.runLater("clip.set-transition", { clip: wedges.host.id, type: wedge.t.type,
                                                                                        duration: seconds, at: wedge.modelData.at })
                                        }
                                    }
                                }
                            }
                        }

                        // Filters attached to the clip: a band along its top from where each starts, as long as it lasts
                        // (past the clip's end it goes on over what follows on the track). Click one to change it in the
                        // inspector, drag it along the clip, drag its ends to trim it; right-click to delete it.
                        Repeater {
                            id: attachedBands
                            // For the delegates, where `clip` is an Item's own property.
                            readonly property var host: clip.modelData
                            model: (clip.modelData.attached || []).length
                            delegate: Rectangle {
                                id: band
                                required property int index
                                readonly property var a: (attachedBands.host.attached || [])[index] || ({ id: "", start: 0, duration: 0, name: "" })
                                readonly property bool selected: strip.selectedClip === a.id
                                property real liveStart: a.start
                                property real liveDuration: a.duration
                                readonly property bool busy: bandMove.active || bandLeft.active || bandRight.active
                                objectName: "attachedFilter"
                                x: ((busy ? liveStart : a.start) - attachedBands.host.start) * strip.pxPerSecond
                                y: 1
                                z: 5
                                width: Math.max(6, (busy ? liveDuration : a.duration) * strip.pxPerSecond)
                                height: 10
                                radius: 3
                                color: busy ? "#e0527f" : selected ? "#cc3f6c" : "#a8325a"
                                border.color: selected ? "#f4f4f5" : "#fb7aa5"
                                border.width: 1
                                function reset() {
                                    liveStart = Qt.binding(() => a.start)
                                    liveDuration = Qt.binding(() => a.duration)
                                }
                                Label {
                                    x: 5
                                    width: parent.width - 8
                                    anchors.verticalCenter: parent.verticalCenter
                                    visible: parent.width > 40
                                    elide: Text.ElideRight
                                    font.pixelSize: 8
                                    color: "#fdf2f8"
                                    text: band.a.name
                                }
                                HoverHandler { id: bandHover }
                                ToolTip.visible: bandHover.hovered && !band.busy
                                ToolTip.delay: 400
                                ToolTip.text: qsTr("%1, attached to this clip. Click to change it, drag to move it, drag its ends to trim it")
                                                  .arg(band.a.name)
                                TapHandler {
                                    gesturePolicy: TapHandler.WithinBounds
                                    onTapped: strip.selectedClip = band.a.id
                                }
                                TapHandler {
                                    acceptedButtons: Qt.RightButton
                                    gesturePolicy: TapHandler.WithinBounds
                                    onPressedChanged: {
                                        if (!pressed) return
                                        strip.selectedClip = band.a.id
                                        attachedMenu.openFor(band.a)
                                    }
                                }
                                Item {
                                    anchors.fill: parent
                                    anchors.leftMargin: 4
                                    anchors.rightMargin: 4
                                    DragHandler {
                                        id: bandMove
                                        target: null
                                        yAxis.enabled: false
                                        onActiveChanged: {
                                            if (active) {
                                                strip.selectedClip = band.a.id
                                                return
                                            }
                                            const to = band.liveStart
                                            const changed = Math.abs(to - band.a.start) > 1e-6
                                            band.reset()
                                            if (changed) strip.runLater("clip.move", { clip: band.a.id, start: to })
                                        }
                                        onTranslationChanged: {
                                            const h = attachedBands.host
                                            const t = strip.snap(band.a.start + translation.x / strip.pxPerSecond, band.a.id)
                                            band.liveStart = Math.max(h.start, Math.min(h.start + h.duration - 0.01, t))
                                        }
                                    }
                                }
                                Rectangle {
                                    width: 4
                                    height: parent.height
                                    radius: 2
                                    color: bandLeft.active || bandLeftHover.hovered ? "#f4f4f5" : "transparent"
                                    HoverHandler { id: bandLeftHover; cursorShape: Qt.SizeHorCursor }
                                    DragHandler {
                                        id: bandLeft
                                        target: null
                                        yAxis.enabled: false
                                        onActiveChanged: {
                                            if (active) return
                                            const to = band.liveStart
                                            const changed = Math.abs(to - band.a.start) > 1e-6
                                            band.reset()
                                            if (changed) strip.runLater("clip.trim", { clip: band.a.id, edge: "start", to: to })
                                        }
                                        onTranslationChanged: {
                                            const h = attachedBands.host
                                            const end = band.a.start + band.a.duration
                                            let t = strip.snap(band.a.start + translation.x / strip.pxPerSecond, band.a.id)
                                            t = Math.max(h.start, Math.min(t, end - 0.05, h.start + h.duration - 0.01))
                                            band.liveStart = t
                                            band.liveDuration = end - t
                                        }
                                    }
                                }
                                Rectangle {
                                    width: 4
                                    height: parent.height
                                    anchors.right: parent.right
                                    radius: 2
                                    color: bandRight.active || bandRightHover.hovered ? "#f4f4f5" : "transparent"
                                    HoverHandler { id: bandRightHover; cursorShape: Qt.SizeHorCursor }
                                    DragHandler {
                                        id: bandRight
                                        target: null
                                        yAxis.enabled: false
                                        onActiveChanged: {
                                            if (active) return
                                            const to = band.a.start + band.liveDuration
                                            const changed = Math.abs(band.liveDuration - band.a.duration) > 1e-6
                                            band.reset()
                                            if (changed) strip.runLater("clip.trim", { clip: band.a.id, edge: "end", to: to })
                                        }
                                        onTranslationChanged: {
                                            const end = strip.snap(band.a.start + band.a.duration + translation.x / strip.pxPerSecond, band.a.id)
                                            band.liveDuration = Math.max(0.05, end - band.a.start)
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
      }
    }

    // The links: a band of little squares in the gap between linked clips on rows next to each other, or a
    // narrow column of them down to a row further on. Faint when one of them is unlinked (it can be linked
    // again from its menu). They follow a clip being moved or trimmed, as the linked clips do.
    Repeater {
        model: strip.linkBands
        delegate: Image {
            id: band
            required property var modelData
            objectName: "linkBand"
            readonly property bool live: strip.liveLink !== "" && modelData.link === strip.liveLink
            readonly property real fromTime: modelData.start + (live ? strip.liveShift + strip.liveStartShift : 0)
            readonly property real toTime: modelData.end + (live ? strip.liveShift + strip.liveEndShift : 0)
            readonly property bool adjacent: modelData.lower === modelData.upper + 1
            readonly property real bandLeft: Math.max(strip.header, strip.timeX(fromTime) + (adjacent ? 2 : 4))
            readonly property real bandRight: Math.min(strip.width, strip.timeX(toTime) - (adjacent ? 2 : 0))
            x: bandLeft
            y: strip.rowsTop + modelData.upper * strip.rowHeight + strip.rowHeight - 3
            z: 2
            width: adjacent ? Math.max(4, bandRight - bandLeft) : 6
            height: (modelData.lower - modelData.upper - 1) * strip.rowHeight + 6
            visible: bandRight > strip.header && bandLeft < strip.width
            opacity: modelData.broken ? 0.3 : 1
            // Little 2 px squares, light and dark.
            source: "qrc:/icons/link-checker.svg"
            sourceSize: Qt.size(4, 4)
            fillMode: Image.Tile
            smooth: false
            HoverHandler { id: bandHover }
            ToolTip.visible: bandHover.hovered
            ToolTip.delay: 400
            ToolTip.text: modelData.broken ? qsTr("Unlinked from its recording: it moves on its own. Right-click it to link it again")
                                           : qsTr("Linked: recorded together, so they move, trim and split together. Right-click a clip to unlink it")
        }
    }

    // Markers: a flag on the ruler and a faint line down the rows. Click a flag to move the playhead to it,
    // drag it along the ruler to move the marker, double-click it to rename it; right-click for more.
    Repeater {
        model: strip.project.markers
        delegate: Item {
            id: marker
            required property var modelData
            property real dragAt: -1 // while dragging: where it would land
            readonly property real at: dragAt >= 0 ? dragAt : modelData.at
            objectName: "marker-" + modelData.id
            x: strip.timeX(at)
            z: 2
            height: strip.height
            visible: strip.project.tracks.length > 0 && x >= strip.header - 1 && x <= strip.width

            Rectangle { y: strip.crumbHeight + strip.rulerHeight; width: 1; height: parent.height - y; color: "#38bdf8"; opacity: 0.4 }
            Rectangle {
                id: flag
                y: strip.crumbHeight + 1
                width: Math.min(flagLabel.implicitWidth, 110) + 8
                height: strip.rulerHeight - 2
                radius: 2
                color: flagMouse.containsMouse || marker.dragAt >= 0 ? "#075985" : "#0c4a6e"
                border.color: "#38bdf8"
                Label {
                    id: flagLabel
                    x: 4
                    width: parent.width - 8
                    anchors.verticalCenter: parent.verticalCenter
                    font.pixelSize: 10
                    color: "#e0f2fe"
                    elide: Text.ElideRight
                    text: marker.modelData.label !== "" ? marker.modelData.label : "⚑"
                }
                MouseArea {
                    id: flagMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    cursorShape: marker.dragAt >= 0 ? Qt.SizeHorCursor : Qt.PointingHandCursor
                    property real pressX: 0
                    onPressed: mouse => {
                        pressX = mapToItem(strip, mouse.x, 0).x
                        if (mouse.button === Qt.RightButton) markerMenu.openFor(marker.modelData, flag)
                    }
                    onPositionChanged: mouse => {
                        if (!pressed || !(pressedButtons & Qt.LeftButton)) return
                        const sx = mapToItem(strip, mouse.x, 0).x
                        if (marker.dragAt < 0 && Math.abs(sx - pressX) < 4) return
                        marker.dragAt = strip.snap(Math.max(0, marker.modelData.at + (sx - pressX) / strip.pxPerSecond), "")
                    }
                    onReleased: mouse => {
                        if (mouse.button !== Qt.LeftButton) return
                        if (marker.dragAt >= 0) {
                            const to = marker.dragAt
                            marker.dragAt = -1
                            if (Math.abs(to - marker.modelData.at) > 1e-6) strip.runLater("marker.set", { marker: marker.modelData.id, at: to })
                        } else {
                            strip.seekRequested(marker.modelData.at)
                        }
                    }
                    onDoubleClicked: mouse => { if (mouse.button === Qt.LeftButton) markerEditor.openFor(marker.modelData, flag) }
                    ToolTip.visible: containsMouse && marker.dragAt < 0
                    ToolTip.delay: 500
                    ToolTip.text: qsTr("%1 at %2. Click to go there, drag to move, double-click to rename, right-click for more")
                                      .arg(marker.modelData.label !== "" ? marker.modelData.label : qsTr("Marker"))
                                      .arg(strip.timeLabel(marker.modelData.at, 0.1))
                }
            }
        }
    }

    // Right-click a track's name.
    Menu {
        id: trackMenu
        objectName: "trackMenu"
        property var target: null
        function openFor(t, item) {
            target = t
            popup(item, 0, item.height)
        }
        MenuItem {
            text: qsTr("Close gaps")
            objectName: "closeGaps"
            onTriggered: strip.runLater("track.close-gaps", { track: trackMenu.target.id })
        }
        MenuSeparator {}
        MenuItem {
            objectName: "collapseTrack"
            text: trackMenu.target !== null && trackMenu.target.collapsed === true ? qsTr("Expand") : qsTr("Collapse")
            onTriggered: strip.runLater("track.set", { track: trackMenu.target.id, collapsed: trackMenu.target.collapsed !== true })
        }
        MenuItem {
            objectName: "collapseAll"
            text: qsTr("Collapse all tracks")
            onTriggered: strip.collapseAll(true)
        }
        MenuItem {
            objectName: "expandAll"
            text: qsTr("Expand all tracks")
            onTriggered: strip.collapseAll(false)
        }
        MenuSeparator {}
        // The strip lists the tracks in order, the one drawn at the back at the top: up is toward the back.
        MenuItem {
            text: qsTr("Move up")
            objectName: "trackUp"
            onTriggered: strip.runLater("track.move", { track: trackMenu.target.id, by: -1 })
        }
        MenuItem {
            text: qsTr("Move down")
            objectName: "trackDown"
            onTriggered: strip.runLater("track.move", { track: trackMenu.target.id, by: 1 })
        }
        MenuSeparator {}
        MenuItem {
            text: qsTr("Delete track")
            objectName: "deleteTrack"
            onTriggered: strip.runLater("track.delete", { track: trackMenu.target.id })
        }
    }

    // A tag that says what a drop or a link does.
    component HintLabel: Label {
        id: hintLabel
        property color tint: "#38bdf8"
        font.pixelSize: 10
        color: "#0b0b0d"
        leftPadding: 4
        rightPadding: 4
        background: Rectangle { color: hintLabel.tint; radius: 2 }
    }
    // A fine pixel checkerboard in `tint`: what joins clips (a transition between two of them).
    component Checker: Canvas {
        id: checker
        property color tint: "#38bdf8"
        onTintChanged: requestPaint()
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            // Dark and light 2 px squares, so it reads over the pictures on the clips.
            ctx.fillStyle = "#1b1b1f"
            ctx.fillRect(0, 0, width, height)
            ctx.fillStyle = checker.tint
            const w = Math.min(width, 4000)
            for (let y = 0; y < height; y += 2)
                for (let x = (y / 2) % 2 * 2; x < w; x += 4) ctx.fillRect(x, y, 2, 2)
        }
    }

    // A menu entry with its shortcut on the right.
    component KeyItem: MenuItem {
        id: keyItem
        property string keys: ""
        contentItem: Item {
            implicitWidth: itemName.implicitWidth + (keyItem.keys !== "" ? itemKeys.implicitWidth + 28 : 0)
            implicitHeight: itemName.implicitHeight
            opacity: keyItem.enabled ? 1 : 0.45
            Label {
                id: itemName
                anchors.verticalCenter: parent.verticalCenter
                text: keyItem.text
                font: keyItem.font
                color: keyItem.highlighted ? keyItem.palette.highlightedText : keyItem.palette.windowText
            }
            Label {
                id: itemKeys
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                text: keyItem.keys
                font: keyItem.font
                opacity: 0.6
                color: itemName.color
            }
        }
    }

    // Right-click a clip. Each entry is one undo step, the same as its shortcut.
    Menu {
        id: clipMenu
        objectName: "clipMenu"
        property var target: null  // the clip, as project.tracks lists it
        property var track: null
        // The clip as a video clip (project.clips: its transitions), or null.
        property var video: null
        readonly property bool media: target !== null && (target.plugin || "") === ""
        readonly property bool underPlayhead: target !== null && strip.position > target.start + 0.001
                                              && strip.position < target.start + target.duration - 0.001
        function openFor(c, t) {
            target = c
            track = t
            video = strip.project.clips.find(v => v.id === c.id) || null
            popup()
        }
        function act(name) {
            const n = name
            Qt.callLater(() => strip.clipAction(n))
        }
        KeyItem { objectName: "clipCut"; text: qsTr("Cut"); keys: "Ctrl+X"; onTriggered: clipMenu.act("cut") }
        KeyItem { objectName: "clipCopy"; text: qsTr("Copy"); keys: "Ctrl+C"; onTriggered: clipMenu.act("copy") }
        KeyItem {
            objectName: "clipPaste"
            text: qsTr("Paste at playhead"); keys: "Ctrl+V"
            enabled: strip.canPaste
            onTriggered: clipMenu.act("paste")
        }
        KeyItem { objectName: "clipDuplicate"; text: qsTr("Duplicate"); keys: "Ctrl+D"; onTriggered: clipMenu.act("duplicate") }
        MenuSeparator {}
        KeyItem { objectName: "clipDelete"; text: qsTr("Delete"); keys: "Del"; onTriggered: clipMenu.act("delete") }
        KeyItem {
            objectName: "clipRippleDelete"
            text: qsTr("Ripple delete"); keys: "Shift+Del"
            onTriggered: clipMenu.act("ripple-delete")
        }
        MenuSeparator {}
        KeyItem {
            objectName: "clipSplit"
            text: qsTr("Split at playhead"); keys: "S"
            enabled: clipMenu.underPlayhead
            onTriggered: clipMenu.act("split")
        }
        MenuItem {
            objectName: "clipSeparateAudio"
            text: qsTr("Separate audio")
            readonly property bool fits: clipMenu.media && clipMenu.track !== null && clipMenu.track.kind === "video"
                                         && clipMenu.target.audio === true && clipMenu.target.volume > 0
            visible: fits
            height: visible ? implicitHeight : 0
            onTriggered: clipMenu.act("separate-audio")
        }
        MenuItem {
            objectName: "clipLink"
            // Clips recorded together (the screen, what the speakers played, the webcams) are linked so they
            // stay in step; unlink one to move it on its own, and link it again later.
            readonly property bool hasLink: clipMenu.target !== null && (clipMenu.target.link || "") !== ""
            text: !hasLink ? "" : clipMenu.target.linked ? qsTr("Unlink from its recording") : qsTr("Link to its recording again")
            visible: hasLink
            height: visible ? implicitHeight : 0
            onTriggered: {
                const id = clipMenu.target.id, link = !clipMenu.target.linked
                strip.runLater("clip.set-link", { clip: id, linked: link })
            }
        }
        MenuItem {
            objectName: "clipPinTime"
            // Pinned, it keeps its time: it is not dragged, nor moved by edits that shift what follows.
            readonly property bool pinned: clipMenu.target !== null && clipMenu.target.timePinned === true
            text: pinned ? qsTr("Unpin from the timeline") : qsTr("Pin to the timeline")
            onTriggered: {
                const id = clipMenu.target.id, pin = !pinned
                strip.runLater("clip.pin", { clip: id, timeline: pin })
            }
        }
        MenuSeparator {}
        // Groups: fold part of the timeline into one element, and work inside it.
        MenuItem {
            objectName: "clipOpenGroup"
            readonly property bool fits: clipMenu.target !== null && clipMenu.target.plugin === "group"
            text: qsTr("Open group")
            visible: fits
            height: visible ? implicitHeight : 0
            onTriggered: strip.openGroupClip(clipMenu.target.id)
        }
        MenuItem {
            objectName: "clipRenameGroup"
            text: qsTr("Rename group…")
            visible: clipMenu.target !== null && clipMenu.target.plugin === "group"
            height: visible ? implicitHeight : 0
            onTriggered: groupNamer.openFor(clipMenu.target)
        }
        KeyItem {
            objectName: "clipUngroup"
            text: qsTr("Ungroup"); keys: "Ctrl+Shift+G"
            visible: clipMenu.target !== null && clipMenu.target.plugin === "group"
            height: visible ? implicitHeight : 0
            onTriggered: strip.ungroupClip(clipMenu.target.id)
        }
        KeyItem {
            objectName: "clipGroup"
            readonly property bool linked: clipMenu.target !== null && clipMenu.target.pinned === true
            text: linked ? qsTr("Group with its linked clips") : qsTr("Group")
            keys: strip.rangeIn >= 0 && strip.rangeOut > strip.rangeIn ? "" : "Ctrl+G"
            visible: clipMenu.track !== null && ["video", "audio", "overlay"].indexOf(clipMenu.track.kind) >= 0
                     && (clipMenu.target === null || clipMenu.target.plugin !== "group")
            height: visible ? implicitHeight : 0
            onTriggered: strip.groupClip(clipMenu.target.id)
        }
        KeyItem {
            objectName: "clipGroupRange"
            text: qsTr("Group the marked part (all tracks)"); keys: "Ctrl+G"
            visible: strip.rangeIn >= 0 && strip.rangeOut > strip.rangeIn
            height: visible ? implicitHeight : 0
            onTriggered: strip.groupRange(strip.rangeIn, strip.rangeOut)
        }
        MenuItem {
            objectName: "clipRemoveTransitions"
            text: qsTr("Remove transitions")
            readonly property bool fits: clipMenu.video !== null
                                         && ((clipMenu.video.transition || "") !== "" || (clipMenu.video.outSetting || "") !== "")
            visible: fits
            height: visible ? implicitHeight : 0
            onTriggered: clipMenu.act("remove-transitions")
        }
        MenuSeparator {}
        MenuItem { objectName: "clipPropertiesItem"; text: qsTr("Properties…"); onTriggered: clipMenu.act("properties") }
    }

    // Right-click a filter attached to a clip.
    Menu {
        id: attachedMenu
        objectName: "attachedMenu"
        property var target: null
        function openFor(a) {
            target = a
            popup()
        }
        MenuItem {
            objectName: "attachedDelete"
            text: qsTr("Delete filter")
            onTriggered: strip.runLater("clip.delete", { clip: attachedMenu.target.id })
        }
    }

    // Transitions between clips on different video tracks: the clip in front comes in over (or leaves to) the one
    // behind it. Each is drawn as a band joining the two, as long as the transition. Click it to select the clip.
    readonly property var transitionLinks: {
        const out = []
        const tracks = project.tracks
        const touching = (a, b) => a !== undefined && b !== undefined && Math.abs(a.start + a.duration - b.start) < 1e-6
        for (let r = 0; r < tracks.length; ++r) {
            if (tracks[r].kind !== "video") continue
            const clips = tracks[r].clips
            for (let k = 0; k < clips.length; ++k) {
                const c = clips[k]
                if ((c.plugin || "") !== "") continue
                const end = c.start + c.duration
                const spans = []
                const tin = c.transitionIn, tout = c.transitionOut
                if (tin && !touching(clips[k - 1], c)) spans.push({ from: c.start, to: c.start + tin.duration, type: tin.type })
                if (tout && !(touching(c, clips[k + 1]) && clips[k + 1].transitionIn))
                    spans.push({ from: end - tout.duration, to: end, type: tout.type })
                for (const s of spans) {
                    // The nearest video track behind it with a clip there.
                    for (let b = r - 1; b >= 0; --b) {
                        if (tracks[b].kind !== "video") continue
                        const under = tracks[b].clips.find(o => !o.plugin && o.start < s.to - 1e-6 && s.from < o.start + o.duration - 1e-6)
                        if (under === undefined) continue
                        out.push({ from: s.from, to: s.to, back: b, front: r, clip: c.id, type: s.type, name: c.name, under: under.name })
                        break
                    }
                }
            }
        }
        return out
    }
    Repeater {
        model: strip.transitionLinks
        delegate: Item {
            id: link
            required property var modelData
            objectName: "transitionLink"
            x: strip.timeX(modelData.from)
            // Across the gap over the clip in front; a line up to the clip behind when tracks lie between.
            y: strip.rowY(modelData.front) - 5
            width: Math.max(4, (modelData.to - modelData.from) * strip.pxPerSecond)
            height: 10
            z: 2
            visible: x + width >= strip.header && x <= strip.width
            Checker {
                anchors.fill: parent
                tint: "#fbbf24"
                opacity: linkHover.hovered ? 1 : 0.8
            }
            Rectangle {
                anchors.fill: parent
                color: "transparent"
                border.color: "#fbbf24"
                radius: 2
            }
            Rectangle {
                visible: link.modelData.front - link.modelData.back > 1
                x: 1
                width: 2
                height: strip.rowY(link.modelData.front) - strip.rowY(link.modelData.back + 1) + 2
                y: -height
                color: "#fbbf24"
            }
            HoverHandler { id: linkHover }
            ToolTip.visible: linkHover.hovered
            ToolTip.delay: 400
            ToolTip.text: qsTr("%1 between %2 and %3").arg(modelData.type).arg(modelData.name).arg(modelData.under)
            TapHandler { onTapped: strip.selectedClip = link.modelData.clip }
        }
    }

    // Right-click empty space on a track.
    Menu {
        id: spaceMenu
        objectName: "spaceMenu"
        property var track: null
        property real at: 0
        function openFor(t, seconds) {
            track = t
            at = seconds
            popup()
        }
        MenuItem {
            objectName: "pasteHere"
            text: qsTr("Paste here")
            enabled: strip.canPaste && spaceMenu.track !== null && strip.trackTakes(spaceMenu.track.kind, strip.pasteKind)
            onTriggered: {
                const id = spaceMenu.track.id, at = spaceMenu.at
                Qt.callLater(() => strip.pasteRequested(id, at))
            }
        }
        MenuItem {
            text: qsTr("Group the marked part (all tracks)")
            visible: strip.rangeIn >= 0 && strip.rangeOut > strip.rangeIn
            height: visible ? implicitHeight : 0
            onTriggered: strip.groupRange(strip.rangeIn, strip.rangeOut)
        }
        MenuItem {
            text: qsTr("Close gaps on this track")
            enabled: spaceMenu.track !== null && spaceMenu.track.kind !== "composite"
            onTriggered: strip.runLater("track.close-gaps", { track: spaceMenu.track.id })
        }
    }

    Menu {
        id: markerMenu
        property var target: null
        function openFor(m, item) {
            target = m
            popup(item, 0, item.height)
        }
        MenuItem { text: qsTr("Rename…"); onTriggered: markerEditor.openFor(markerMenu.target, null) }
        MenuItem { text: qsTr("Delete marker"); onTriggered: strip.runLater("marker.delete", { marker: markerMenu.target.id }) }
        MenuSeparator {}
        MenuItem {
            text: qsTr("Copy markers as YouTube chapters")
            onTriggered: strip.project.copyChapters()
        }
    }

    Popup {
        id: markerEditor
        objectName: "markerEditor"
        property string markerId: ""
        function openFor(m, item) {
            markerId = m.id
            markerName.text = m.label
            x = Math.max(0, Math.min(strip.width - width, strip.timeX(m.at)))
            y = strip.crumbHeight + strip.rulerHeight
            open()
            markerName.selectAll()
            markerName.forceActiveFocus()
        }
        padding: 4
        TextField {
            ToolTip.visible: hovered
            ToolTip.text: qsTr("The marker's name: it names the chapter, the marker frame and the YouTube chapter. Enter keeps it")
            id: markerName
            objectName: "markerName"
            width: 200
            placeholderText: qsTr("Marker name")
            onAccepted: {
                strip.runLater("marker.set", { marker: markerEditor.markerId, label: text })
                markerEditor.close()
            }
            Keys.onEscapePressed: markerEditor.close()
        }
    }

    // Where a drag from the sidebar would land: the track it goes on, or a line where a new one goes in;
    // the time; and for a transition, the clip's end it goes on.
    Item {
        objectName: "dropHint"
        anchors.fill: parent
        z: 5
        visible: strip.dropHint !== null
        readonly property var h: strip.dropHint || ({ ok: false, track: -1, newTrackAt: -1, at: 0, clip: "" })
        readonly property string label: h.label !== undefined ? h.label : ""
        Rectangle {
            visible: parent.h.ok && parent.h.track >= 0 && parent.h.clip === ""
            x: strip.header
            y: strip.rowY(parent.h.track)
            width: strip.width - strip.header
            height: strip.rowH(parent.h.track)
            color: parent.h.layer === true ? "#22fb7aa5" : "#2238bdf8"
            border.color: parent.h.layer === true ? "#fb7aa5" : "#38bdf8"
            HintLabel {
                x: 6
                y: 2
                visible: text !== ""
                text: parent.parent.label
                tint: parent.border.color
            }
        }
        Rectangle {
            objectName: "newTrackLine"
            visible: parent.h.ok && parent.h.newTrackAt >= 0
            width: strip.width
            y: strip.rowY(parent.h.newTrackAt) - 2
            height: 4
            radius: 2
            color: parent.h.layer === true ? "#fb7aa5" : "#38bdf8"
            HintLabel {
                x: strip.header + 6
                y: parent.y < 16 ? 4 : -height
                text: parent.parent.label !== "" ? parent.parent.label : qsTr("New track here")
                tint: parent.color
            }
        }
        Rectangle {
            visible: parent.h.ok && parent.h.clip === ""
            x: strip.timeX(parent.h.at) - 1
            width: 2
            height: parent.height
            color: "#38bdf8"
        }
        // A filter attached to the clip under it: where it starts and how long it lasts (past the clip's end it
        // goes on over what follows on the track).
        Rectangle {
            objectName: "attachHint"
            visible: parent.h.ok && parent.h.attach === true
            x: strip.timeX(parent.h.at)
            y: strip.rowY(parent.h.track) + 2
            width: Math.max(6, (parent.h.length || 0) * strip.pxPerSecond)
            height: 10
            radius: 3
            color: "#ccfb7aa5"
            border.color: "#fdf2f8"
            HintLabel {
                y: -height - 2
                text: parent.parent.label
                tint: "#fb7aa5"
            }
        }
        // A transition between two overlapping clips: the band that joins them, as long as the overlap.
        Item {
            objectName: "overlapHint"
            visible: parent.h.ok && parent.h.overlap === true
            readonly property var h: parent.h
            x: strip.timeX(h.hintFrom || 0)
            y: strip.rowY(h.track || 0) - 6
            width: Math.max(6, ((h.hintTo || 0) - (h.hintFrom || 0)) * strip.pxPerSecond)
            height: 12
            Checker {
                anchors.fill: parent
                tint: "#38bdf8"
                opacity: 0.85
            }
            Rectangle {
                anchors.fill: parent
                color: "transparent"
                border.color: "#38bdf8"
                border.width: 2
                radius: 3
            }
            HintLabel {
                y: -height - 2
                text: parent.parent.label
                tint: "#38bdf8"
            }
        }
        // The end of the clip a transition or motion goes on.
        Rectangle {
            visible: parent.h.ok && parent.h.clip !== "" && parent.h.attach !== true && parent.h.overlap !== true
            readonly property real len: Math.min(parent.h.clipDuration / 2, 1)
            x: strip.timeX(parent.h.edge === "start" ? parent.h.clipStart : parent.h.clipStart + parent.h.clipDuration - len)
            y: strip.rowY(parent.h.track) + 2
            width: Math.max(6, len * strip.pxPerSecond)
            height: Math.max(4, strip.rowH(parent.h.track) - 4)
            radius: 4
            color: "#5538bdf8"
            border.color: "#38bdf8"
            border.width: 2
        }
    }

    // Playhead.
    Rectangle {
        x: strip.timeX(strip.position) - 1
        y: strip.crumbHeight
        width: 2
        height: parent.height - y
        z: 3
        color: "#f59e0b"
        visible: strip.project.tracks.length > 0 && x >= strip.header - 1
    }

    // The two zooms, over the track names: time (↔) and track height (↕). Click one to put it back to 1:1;
    // the wheel over one zooms that way.
    component ZoomChip: Rectangle {
        id: chip
        property string mark: ""
        property string value: ""
        property bool atOne: true
        property string tip: ""
        signal reset()
        signal wheeled(real steps)
        width: 56
        height: 16
        radius: 3
        color: chipArea.containsMouse ? "#3f3f46" : "transparent"
        border.color: atOne ? "transparent" : "#52525b"
        Label {
            anchors.centerIn: parent
            font.pixelSize: 10
            color: chip.atOne ? "#8a8a90" : "#e4e4e7"
            text: chip.mark + " " + chip.value
        }
        MouseArea {
            id: chipArea
            anchors.fill: parent
            hoverEnabled: true
            onClicked: chip.reset()
            onWheel: wheel => chip.wheeled((wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.angleDelta.x) / 120)
            ToolTip.visible: containsMouse
            ToolTip.delay: 400
            ToolTip.text: chip.tip
        }
    }
    Row {
        objectName: "zoomChips"
        x: 3
        y: strip.crumbHeight + 1
        z: 4
        spacing: 2
        visible: strip.project.tracks.length > 0
        ZoomChip {
            objectName: "timeZoomChip"
            mark: "↔"
            atOne: strip.zoom <= 1.001
            value: atOne ? "1:1" : strip.zoom.toFixed(strip.zoom < 10 ? 1 : 0) + "×"
            tip: qsTr("Time zoom: Ctrl+wheel on the tracks, or = and -. Click for 1:1 (the whole timeline, 0)")
            onReset: strip.zoomToFit()
            onWheeled: steps => strip.zoomAt(Math.pow(1.2, steps), Math.max(strip.header, Math.min(strip.width, strip.timeX(strip.position))))
        }
        ZoomChip {
            objectName: "heightZoomChip"
            mark: "↕"
            atOne: Math.abs(strip.rowScale - 1) < 0.01
            value: atOne ? "1:1" : Math.round(strip.rowScale * 100) + "%"
            tip: qsTr("Track height: Alt+wheel on the tracks, or Alt+= and Alt+-. Click for 1:1 (Alt+0)")
            onReset: strip.resetHeight()
            onWheeled: steps => strip.zoomRows(Math.pow(1.2, steps))
        }
    }

    // While a group is open: the way back out (each name closes the groups inside it), and a note that only its
    // tracks are shown.
    Rectangle {
        objectName: "groupCrumbs"
        visible: strip.openGroup !== null
        width: strip.width
        height: strip.crumbHeight
        z: 4
        color: "#1d3a2a"
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: "#2b6e45" }
        Row {
            x: 6
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4
            Repeater {
                model: strip.openGroups.length + 1
                delegate: Row {
                    id: crumb
                    required property int index
                    readonly property bool last: index === strip.openGroups.length
                    spacing: 4
                    Label {
                        visible: crumb.index > 0
                        text: "›"
                        color: "#6ee7a0"
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: crumb.index === 0 ? qsTr("Timeline") : "▣ " + (strip.openGroups[crumb.index - 1] || { name: "" }).name
                        font.bold: crumb.last
                        font.underline: crumbArea.containsMouse && !crumb.last
                        color: crumb.last ? "#f4f4f5" : "#a7f3c5"
                        MouseArea {
                            id: crumbArea
                            anchors.fill: parent
                            hoverEnabled: !crumb.last
                            enabled: !crumb.last
                            cursorShape: Qt.PointingHandCursor
                            // Back out to this level: close the groups opened inside it.
                            onClicked: {
                                const close = strip.openGroups.length - crumb.index
                                for (let i = 0; i < close; ++i) strip.closeGroup(false)
                            }
                        }
                    }
                }
            }
        }
        Label {
            anchors.verticalCenter: parent.verticalCenter
            anchors.right: closeGroupButton.left
            anchors.rightMargin: 10
            font.pixelSize: 10
            color: "#a7f3c5"
            text: qsTr("Inside a group: only its tracks are shown")
        }
        Button {
            id: closeGroupButton
            objectName: "closeGroupButton"
            anchors.right: parent.right
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            height: parent.height - 4
            padding: 2
            leftPadding: 8
            rightPadding: 8
            font.pixelSize: 11
            text: qsTr("Close group")
            onClicked: strip.closeGroup(false)
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Fold these tracks back into the group (Ctrl+Shift+E)")
        }
    }

    // The rows' scroll bar, when they are taller than the strip.
    Rectangle {
        objectName: "rowsScrollBar"
        visible: strip.maxScrollY > 0
        z: 4
        x: strip.width - width - 1
        y: strip.rowsTop
        width: 6
        height: strip.height - strip.rowsTop
        radius: 3
        color: "#22ffffff"
        Rectangle {
            readonly property real total: strip.maxScrollY + parent.height
            width: parent.width
            radius: 3
            height: Math.max(16, parent.height * parent.height / Math.max(1, total))
            y: (parent.height - height) * (strip.maxScrollY > 0 ? strip.scrollY / strip.maxScrollY : 0)
            color: barArea.pressed || barArea.containsMouse ? "#a1a1aa" : "#71717a"
            MouseArea {
                id: barArea
                anchors.fill: parent
                anchors.margins: -3
                hoverEnabled: true
                property real pressY: 0
                property real pressScroll: 0
                onPressed: mouse => { pressY = mapToItem(strip, 0, mouse.y).y; pressScroll = strip.scrollY }
                onPositionChanged: mouse => {
                    if (!pressed) return
                    const room = parent.parent.height - parent.height
                    const dy = mapToItem(strip, 0, mouse.y).y - pressY
                    strip.scrollY = strip.clampScrollY(pressScroll + (room > 0 ? dy / room * strip.maxScrollY : 0))
                }
            }
        }
    }

    // Rename a group from its menu.
    Popup {
        id: groupNamer
        objectName: "groupNamer"
        property string clipId: ""
        function openFor(c) {
            clipId = c.id
            groupName.text = c.name
            x = Math.max(0, Math.min(strip.width - width, strip.timeX(c.start)))
            y = strip.rowsTop
            open()
            groupName.selectAll()
            groupName.forceActiveFocus()
        }
        padding: 4
        TextField {
            id: groupName
            objectName: "groupName"
            width: 200
            placeholderText: qsTr("Group name")
            ToolTip.visible: hovered
            ToolTip.text: qsTr("The group's name, shown on it and on the way out of it. Enter keeps it")
            onAccepted: {
                strip.runLater("group.set", { clip: groupNamer.clipId, name: text })
                groupNamer.close()
            }
            Keys.onEscapePressed: groupNamer.close()
        }
    }
}
