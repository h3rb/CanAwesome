# 0037 Mouse actions on their own track

- Status: Accepted
- Date: 2026-12-18

## Context

Since [[decisions/0024 Cursor drawn by the editor|0024]] the editor drew a recording's cursor as part of its video clip, with the settings in that clip's params. Friend asked for the mouse actions to be a track of their own, linked with the screen footage, that scales, rotates and moves with the footage it came with even when unlinked (one reason to unlink is to slide the cursor in time), and for the cursor's, the click highlight's and the right-click indicator's colour and shape to be settable. The cursor also drew only from the clip's slot and keyframe scale and move: it ignored rotation, stretch, corners, transitions, crop and flip.

## Decision

- **A mouse clip** (plugin `mouse`) on a track of kind `mouse` holds a recording's mouse actions. Its media is the recording and it is timed as a media clip (`in`, `speed`, `freeze`; `core::mediaTimed`), so trims stop at the recording's ends and a freeze frame holds the cursor still. Only mouse clips go on mouse tracks.
- **Made with the screen clip.** `clip.add` of a recording with an input log adds the mouse clip, linked, on a mouse track just above (a new one when that has no room; the pictures over it keep their slots). Duplicate copies it with its look; paste makes a fresh one. Projects from before get theirs on open (`core::addMissingMouseClips`), the screen clip's cursor params moving across. The screen clip keeps `mouseTrack: true`, so a mouse clip deleted on purpose stays deleted; `clip.add-mouse` brings it back.
- **Drawn over its screen clip, linked or not.** `core::mouseHosts` lists the video clips showing its recording, those sharing its link first. At each moment it is drawn over the first of them on screen, else over the first as placed at its nearest moment, else over the whole canvas. `render::placeMouse` builds that clip's layer exactly as the compositor does (slot, keyframes, transition, fit, stretch, crop, shape) and maps points through `render::LayerMap` (the compositor's square-to-quad, now shared), so rotation, corner warps and flips carry the cursor along; a point cropped away is not drawn. The cursor's size follows the picture's, and its shapes turn with it.
- **Looks.** `CursorStyle` gains shapes (pointer: arrow, hand, dot, ring, crosshair; click and right-click marks: ring, ripple, burst, square, dot, mouse) and right clicks (`rightClicks`, `rightClickColor`, `rightClickShape`), drawn by `plugins::appendCursorShapes` from a `CursorPlacement`. Right clicks are on by default, as a small mouse with the right button lit in blue, so they read differently from clicks at a glance.

## Alternatives

- **Keep the cursor on the video clip and add a transform there:** no way to slide it in time, hide or mute it alone, or see clicks on the timeline.
- **A plain media clip on a mouse track:** every media path (decoding, the mix, thumbnails, waveforms) would have had to learn to skip it; a plugin clip is skipped by them already.
- **Store the screen clip's id on the mouse clip:** ids change with splits, cuts and freezes; the recording and the link survive them.

## Limits

- Mouse clips are not taken into groups.
- A flipped picture moves the cursor to the mirrored place but does not mirror its shape.
- With two screen clips of one recording on screen at once, the cursor follows the one recorded with it (or the lower track's first).
