# Getting started with CanAwesome

CanAwesome records your screen, microphones, computer sound and webcam, and edits the recording on a timeline with callouts, zooms, captions and transitions. Everything runs on your computer: nothing is uploaded.

This guide covers Windows 10 and 11.

## Install

Pick one:

- **Installer**: run `CanAwesome-<version>-windows-x64-setup.exe` and start CanAwesome from the Start menu. Settings, autosaves, plugins and speech models are kept in `%APPDATA%\CanAwesome`.
- **Portable**: unzip `CanAwesome-<version>-windows-x64-portable.zip` anywhere (a USB stick works) and run `CanAwesome.exe`. Nothing is installed, and everything the app keeps is in the `data` folder next to it. The window title ends in "(portable)".

Until releases are signed, Windows SmartScreen may warn that the app is unrecognised. Choose **More info › Run anyway** if you got the file from the project's releases page.

## Record

The **Record** tab is where a video starts.

The tab is in sections: **Screen Capture** (what to record and how fast) and **Recording** (computer audio, what happens when you press Record and when you stop, instant replay, where it saves) on the left, and **Peripherals** (microphones and webcams, side by side) on the right. In a narrow window Peripherals moves under the rest. The window never opens bigger than the screen it is on, so all of this fits a 1920 × 1080 display.

1. **Source**: a whole display, a region of it (drag a rectangle), a single window, or none (sound and webcam only). While the Record tab is open, a chosen region shows on its display with everything outside it dimmed (**Dim outside** turns that off), and a chosen window has a blue line round it (**Outline it** turns that off). Clicks go through both, they stay under CanAwesome's own window, and they never show in recordings or screenshots.
2. **Frame rate**: 30, 60 or 120 fps. A warning appears when you ask for more than the display refreshes; 120 fps needs a 120 Hz display.
3. **Audio Sources** (under Peripherals, on the left, A to Z): tick any number. Each one is recorded on its own track, so you can fix or mute one later.
4. **Computer audio** records what the speakers play, on its own track. **Webcams** (under Peripherals, beside the microphones) lists every camera plugged in; tick one or more to record them with the screen, in the same file. When the recording goes on the timeline (or you add it with Add media…), each camera is copied into a file of its own beside it ("<name> webcam.mkv", then "<name> webcam 2.mkv"), and placed on a video track of its own above the screen, in the bottom right corner, the next one to its left. Move, resize or reshape them like any clip. Several webcams on one USB port or hub may not have the bandwidth to run together: one that cannot start is left out, the message under the Record button says which and why, and the rest still record. Plugging it into another USB port usually fixes it.
5. **Save to** and the format: `mkv` keeps each microphone's name on its track, `mp4` plays in more apps. Both survive a crash mid-recording.
6. Choose where recordings are saved in **Save to**, across the top. Press **Record**, in the strip along the bottom. The strip shows what will be recorded: the screen (named by its display, window or region), each ticked microphone and webcam, and computer audio. Click one to have it start off: it records black or silence until you switch it on, so its track keeps time. The shortcut sits above the Record button. The Recording section has the rest: the **Count down Timer** (on by default, 1 to 10 seconds, 3 to start with), **Instant Replay Mode** with how much to keep, what happens to the window while recording (**Keep this window open**, the default, **Control deck** or **Minimize**), and **When I stop**: add the recording to the end of the timeline (the default) or the beginning, save it to the Collected Media only, or insert it at the cursor frame on the Editor tab. At the beginning or the cursor, what is already there moves later to make room. While recording, the strip has Stop, Pause, Marker and the clock, and each source switches off and on with a click, as on the control deck. Each microphone and computer audio button has a level meter and a volume slider inside it, at its right: the meter shows what it hears (amber when loud, red near clipping), and the slider runs from silent at the bottom to twice as loud at the top, the mark in the middle being as captured; a double-click puts it back there. The meters also move before you press Record, at the volume set, so you can check each microphone and computer audio first. Nothing is kept while they do; the devices are let go when you leave the Record tab, minimize the window, or leave it alone for ten minutes. If the screen or a webcam drops frames (the computer could not keep up), its button says how many in red, between its icon and its name. The arrow at the strip's top right folds the window down to the strip alone, with no title bar or tabs: drag its background to move it. The arrow opens it out again at the size it had. The Record and Editor tabs each keep their own window size; a project keeps its Editor size, and Preferences can keep both sizes from one run to the next (**Remember Editor Size**, **Remember Current Recording Panel Size**).

While recording, **Pause** holds the recording still and **Go on** carries on; the file plays straight through the pause.

### The control deck

With **Control deck** picked, the window goes away (from the taskbar too) and a small bar you can drag anywhere takes its place until you stop; then the window comes back. It stays on top, and out of the recording. It has a button for each source being recorded: the screen (named by the display, window or region), each microphone, computer audio and each webcam. Click one to switch it off: from then on it records silence, or black for the screen and webcams, so every track keeps time. Click it again to switch it on. Each microphone and computer audio also has a volume slider under its button, from silent to twice as loud; the mark in the middle is as captured, and a double-click puts it back there. It changes the recording from that moment on. Next come **Pause** (then **Record** to carry on) and **Stop and edit**, which stops and opens the recording on the Editor tab. The last button brings the full window back. On a screen too narrow for one line, the source buttons move to a second line; **Preferences › Control deck › Always on two lines** keeps it that way on any screen.

In instant replay the deck has a clapperboard instead, which saves the last stretch, with how long ago the last save was and what saved it. Beside it, **Click**, **Ctrl+Shift+F9** and **Agent** show what can save a replay; the one that saved the last is lit, and Ctrl+Shift+F9 is greyed out when another app holds it. After a save it shows how long until the next can be made (**Delay next**). Nothing saves a replay by itself yet. **Stop** ends the replay, keeping the last stretch if none was saved.

**Ctrl+Shift+R** starts and stops recording from any app. The notification-area icon turns red while recording, and its menu can stop it too. When you stop, the recording is added to the end of the timeline (you can turn that off).

While recording, press **Marker** or **Ctrl+Shift+F8** from any app to mark a moment worth coming back to, such as a bug as it happens. The markers go on the timeline with the recording, named Marker 1, Marker 2 and so on, so you can jump to them and rename them. They're saved next to the recording as it goes (`<recording>.markers.json`), so they come back when you add the file again, even after a crash.

### Instant replay

To catch a moment you didn't know was coming, such as a bug or a great play, tick **Instant Replay Mode**, pick how much it keeps (15 seconds, 30 seconds, 1 minute or 2 minutes), then press **Start** (in this mode the Record button says Start, and the strip says in blue that only the last stretch is kept). CanAwesome records as usual but keeps only that last stretch, in memory, so it can run all session without filling the disk. When something worth keeping happens, press **Save Replay to Timeline** (the clapperboard beside Start) or **Ctrl+Shift+F9** from any app. The stretch is saved as "Replay" with the date and time in your recordings folder and placed as **Save Replay will** says (in Instant Replay Mode, that is what **When I stop** is called), each time you press it, without leaving the Record tab. Recording goes on, so you can save again later.

**Delay next** (5 seconds to start with) is the least time between one save and the next: change it a second at a time with the arrows or the arrow keys, or type a number. Until it has passed, the clapperboard is dimmed and shows the seconds left over it.

**Stop** ends it. If you stop without having saved a replay, CanAwesome keeps the last stretch anyway: it is saved as a replay, put on the timeline (at the end when **Save Replay will** says Collected Media) and opened on the Editor tab. Anything before that stretch was never recorded. If you saved at least one replay, Stop keeps nothing more.

A replay starts on the last keyframe before the stretch, so it can run up to a second or two longer than you picked. Webcam, microphones and computer audio are kept too; cursor data for auto-zoom is not.

### The face lamp

A window of plain light that lights your face for the webcam. Under **While recording** on the Record tab, tick **Show Face Lamp** to have it open when you press Record, or press **Configure** to open it now. It is **left out of the recording**, even when you record the display it is on (Windows 10 version 2004 or later).

- **Place it:** drag it by its title bar to any display and resize it. The button at its top right (or **F11**) fills the display, and brings the window back. Full screen, point at the top right corner, or touch the top of the screen, for a button that goes back to a window and an **X** that closes the lamp.
- **Set the light:** drag over it. Left and right change the hue, up and down the intensity. **Allow XY Dragging to Change** in its right-click menu picks what a drag does: **Hue and Saturation**, **Hue and Intensity** or **Intensity** alone.
- **Right-click** (or hold a finger on it) for the rest. **Change color...** has light bulbs from candle to daylight, full colors, and any red, green and blue; **Shape** makes it a circle, a ring, or a square that fills the window; **Play looping...** plays a GIF or a video over and over without its sound, in place of the light (the intensity still dims it, and choosing a color stops it); **Reset to Default** goes back to 2200 K white.
- **Keep Open** (on to start with) leaves the lamp open after the recording ends. With it off, the lamp closes then.

If you press Record with **Show Face Lamp** not ticked and the lamp already open, it stays open. CanAwesome remembers the lamp's display, place and size, whether it was full screen, and its light.

### Teleprompter

Read your script while you record. Under **Teleprompter** on the Record tab, press **Load…** to open a script: plain text (`.txt`) or Markdown (`.md`, shown without its formatting marks). Tick **Show the teleprompter** for a window that stays on top of everything and is **left out of the recording**, even when you record the display it is on (Windows 10 version 2004 or later).

- **Scroll while recording** (on by default): the teleprompter shows the count down, starts scrolling when recording starts, pauses with it and stops with it.
- **Rehearsal Run** practises the read without recording: it counts down (when **Count down Timer** is on), scrolls from the top and times you. The time of the last full read stays on the window's bar.
- In the window: **Space** (or **B**) plays and pauses, **Up** and **Down** change the speed, **Page Up** and **Page Down** jump a screen, **Home** goes back to the top, and **Ctrl+plus** and **Ctrl+minus** change the text size. The wheel scrolls by hand while paused. Drag the window by its text, and resize it from a corner. The bar at the bottom shows while paused or when the pointer is over the window. Most presentation remotes and foot pedals send these keys, so they work when the teleprompter window has focus.
- **Full screen:** press **F11**, or the button next to the window's close button, to fill the display the window is on. Press either again, or **Escape**, to go back to a window where it was. To use another display, drag the window there first.
- **Mirror** and **Flip** are on the window's bar. **Mirror** reverses left and right for a beam-splitter glass, and **Flip** turns the text upside down for a glass that reflects a screen lying below it.
- **Prompter hardware:** a prompter with a screen of its own that Windows sees as a monitor, such as the Elgato Prompter or Prompter XL (USB-C), is used the first time: the teleprompter opens full screen there, mirrored. Glass prompters that sit over a monitor, tablet or phone you already have (for example, Neewer or Glide Gear models) can't be detected. Drag the window to that display, press **F11** and turn on **Mirror** yourself. Software prompters on another device need nothing from CanAwesome. *Prompter hardware support is untested: we don't have these devices. If you do, please tell us how it works (see the README).*

Where the window sits, whether it is full screen, its speed, text size and mirroring, and the script itself are **saved in the project file**. A new project starts from the **preferred** settings: press **Save as Preferred** to make the current ones the starting point for every project (it asks first, because it replaces the ones saved before).

The choices on this tab are remembered for next time. If you plug in a microphone or camera, press **Refresh**, at the right end of the Peripherals heading.

If the app or the computer stops while recording, the next start offers to repair the file. It keeps everything up to the last second or so.

## Edit

The **Editor** tab has, from the top: the toolbar, the picture, the **inspector**, the timeline (one row per track) and the transport (Play, mute, frame steps).

- **Add media…** brings in video and sound files; each goes on a track of its own. You can also drop files on the preview, or start with **Open project…**.
- **Select** a clip by clicking it. Its settings appear in the inspector, the bar between the picture and the timeline. The inspector stays in place when nothing is selected, so the picture does not move.
- **Trim** by dragging a clip's left or right edge. **Move** it by dragging, also onto another track. Clips snap to each other and to the playhead; the **Snap** button under the timeline turns that off and on.
- **Split** with **S** at the playhead: the selected clip, or every track when nothing is selected. **Delete** removes the selected clip, and **Shift+Delete** also closes the gap it leaves.
- **Right-click a clip** for Cut, Copy, Paste, Duplicate, Delete, Ripple delete, Split at playhead, Separate audio, Remove transitions and **Properties** (what the clip is, and its start and length to type in). Right-click empty space on a track to paste there.
- **Copy, cut and paste** with Ctrl+C, Ctrl+X and Ctrl+V (a copy at the playhead on its track), **Ctrl+D** duplicates a clip right after itself, and **Alt+Left / Alt+Right** nudge it a frame (with Shift, a second).
- **Mark a part** with **I** and **O** at the playhead (Alt+X clears it). **Cut range** (Ctrl+Shift+X) takes it out of every track and closes the gap, **Loop** (L) plays it over and over, and Export can export only that part.
- **Insert time…** puts a gap into every track at the playhead, and everything later moves later.
- **Tracks**: the eye hides a track and the speaker mutes it. Double-click a track's name to rename it; right-click it to close its gaps, move it up or down, or delete it.
- **Markers**: **Ctrl+M** adds one at the playhead (Ctrl+Left and Ctrl+Right jump between them). Click a marker to go there, drag it to move it, double-click to rename it, and right-click to delete it or **Copy markers as YouTube chapters**.
- **Media (N)…** lists every file in the project, how many clips use it, and whether it is missing. **Add at playhead** puts one on the timeline again; **Remove** takes an unused one out.
- **Guides** draws lines over the picture to frame shots by: thirds, safe areas, and the vertical 9:16 and square 1:1 crops. They are never exported.
- **Undo** and **Redo** (Ctrl+Z, Ctrl+Y) cover every change. **History** (Ctrl+H) lists everything done to the project, undos and redos too, and is saved in the project file.
- Zoom the timeline with **=** and **-**, and **0** fits it all.
- Zoom the **canvas view** with the mouse wheel over the picture, or the **−** and **+** buttons at its bottom right (Ctrl+Shift+= and Ctrl+Shift+-), from 10% to 800%. Zoomed out, you see the pasteboard around the frame: callouts, pictures and clips can wait there, dimmed, and are not exported until they move onto the frame. Drag off the frame or with the middle button to move the view; click the percentage (Ctrl+Shift+1) to fit the frame again. This changes only what you see, never the video.
- **Frame** in the toolbar sets the project's size: HD, 720p, 1440p, 4K, vertical 9:16, square, 4:5, ultrawide, or a custom size. Export makes that size by default. A frame of another shape than 16:9 is that shape taken out of the canvas (**Custom size…** also sets where); the rest of the canvas is pasteboard, dimmed and not exported, and guides follow the frame.

Press **F1** (or **Shortcuts**) for every keyboard shortcut. Any of them can be changed: **Change keys…** in that list, or in Preferences, then pick what to change, press **Learn** and press the new key. A key that already did something else moves to the new job, and the page says which. **Export…** saves your keys to a file to share; **Reset all** brings back the built-in ones. Every button and box says what it does when you hover over it.

**Preferences** (top right) sets how buttons look: **Icon and label**, or **Icon only**, which fits the toolbar in one row. Buttons that show a state, such as **Agents: on**, **Loop ✓** and **Media (3)…**, keep their label either way.

### Sound

A selected clip with sound shows, in the inspector:

- **Volume**, **Fade in** and **Fade out**. **Normalize** sets the volume so the loudest moment is just under full scale.
- **Duck**: turns this clip down while other sound plays, such as music under a voice-over.
- **Noise**: takes steady background noise (fans, hum, hiss) out, kept, reduced or removed.
- **Voice**: makes speech clearer: rumble out, boominess down, consonants forward.
- **Cut pauses…** finds the pauses in the clip's speech, says how many and how long, and cuts them out of every track on your OK.
- **Separate audio** puts a video's sound on an audio track of its own, to move or trim apart from the picture.

Waveforms show on the timeline. The export limits loud peaks instead of clipping them, and can bring the whole mix to a set loudness.

### Callouts, annotations and blur

Each of these is added at the playhead for 3 seconds, on a track of its own, and can be dragged on the preview:

- **Callout** (C): a speech bubble with your text and a pointer.
- **Annotate**: step numbers (N), highlights (H), arrows (A) and blur (B), which pixelates whatever is under it, and a **Title** or **Lower third** (a name and role along the bottom).

### Zoom and the cursor

- **Zoom** (Z) adds a zoom clip: drag its box on the preview to choose what fills the frame. Zooms that touch pan from one to the next.
- A recording made with CanAwesome knows where you clicked. Select it and press **Auto zoom** to zoom in on each click.
- A recording's mouse actions (the cursor, clicks and right clicks) arrive on a **mouse track** of their own, just above the recording, linked to it: moving, trimming, splitting or deleting one does the same to the other. The cursor stays on its recording wherever that is moved, scaled, turned or cropped, even after you unlink the two to slide the mouse actions in time. Clicks show as yellow ticks and right clicks as blue ticks along the mouse clip.
- The cursor is drawn smoothly, with a mark at each click and right click. Select the mouse clip, or its recording, for **Cursor**, **Smooth**, **Clicks**, **Right clicks**, **Highlight**, **Spotlight** and **Click sound**. Hide or mute the mouse track to leave the cursor or its click sounds out. Deleted by mistake? `clip.add-mouse` brings it back.
- **Key callouts** shows the keyboard shortcuts pressed in a recording (such as Ctrl + S) as key caps, and the buttons pressed on an Xbox or other XInput game controller (A, B, LT, D-pad ↑). Buttons pressed less than a quarter second apart show together as a combo, such as "A B LT". With two or more controllers, each is labelled P1, P2 and so on. Typing is never recorded.
- **Pointer ▾**, **Clicks ▾** and **Right clicks ▾** set each one's shape and colour. The pointer can be an arrow, a pointing hand, a dot, a ring or a crosshair; a click or right click can show a ring, a ripple, a burst, a square, a dot or a small mouse with that button lit. The pointer and the click mark can also be a picture of your own (PNG or animated GIF).

### Motion

A selected video clip has **Motion** settings: position, size, opacity and rotation. Set them at different points of the clip (**Key** adds a keyframe at the playhead, and the arrows beside it jump between keyframes) and the clip moves between them, smoothly, steadily or in jumps (**Ease**). **Presets** has a slow zoom in or out and a pan left or right over the whole clip.

On the preview, click a picture to select it (the same as clicking its clip on the timeline). Then:

- Drag it to move it.
- Drag a corner or an edge to stretch it. Hold **Ctrl** to keep its shape, or **Shift** to pull just that corner, so it is no longer square (a picture on a wall, in perspective).
- Drag the round handle above it to turn it (**Shift**: in 15° steps).
- Hold **Alt** and drag a rectangle over it to crop to that rectangle.

**Changes: whole clip** (the default) applies each of these to the clip from start to end; an animated clip keeps its animation and moves along with the change. **Changes: keyframe** sets it at the playhead only, adding a keyframe there. **Reset** puts the picture back as it was placed (in keyframe mode, only the keyframe at the playhead).

Its picture can also be changed:

- **Flip**: mirror it left to right (a webcam as in a mirror) or turn it upside down.
- **Shape**: rounded corners, or a circle from its middle (a webcam bubble; crop it to choose what is in the circle). **Border** draws a line round it, following its shape.
- **Background**: makes a green or blue backdrop see-through, so the tracks below show behind the person.
- **Crop…** cuts away its edges, and **Colour…** sets brightness, contrast and saturation.
- **Speed** plays it faster or slower (the clips after it on its track move with it; the sound changes pitch), and **Freeze frame** holds the picture at the playhead for 2 seconds.

Pictures (PNG, JPEG, WebP, BMP, TIFF and animated GIF) work the same way: add one with **Add media…** and it goes on a track of its own, above the video, in a corner. Its see-through parts stay see-through, so a logo shows without a box round it, and an animated GIF plays over and over for as long as its clip. Place, size, turn and animate it with Motion.

### The sidebar: Media and Modifiers

The sidebar on the right has two tabs. The **»** button at its top folds it to a strip of icons; click an icon to open it there again.

- **Media** holds the project's recordings and anything you stage for later: video, pictures, music and sound, captions (.srt), fonts and 3D models (.obj). Drop files on it, or use **Add files…**. Staging a file does not put it on the timeline.
- **Modifiers** holds what changes the video: transitions, entrances and exits, templates, zoom and motion, fades, looks, filters, particles, titles and annotations, the composite divider, and sound effects for clips with sound (see [audio-editor.md](audio-editor.md#effects-on-timeline-clips)). Type in **Find a modifier** to narrow the list. Click a section's name to fold it.

Drag anything from the sidebar to where you want it:

- **On the timeline**, a blue line with "New track here" shows where a new track will go, or a box shows the clip or edge it will land on. A transition dropped near a clip's start or end goes there.
- **On the picture**, it is tried for real while you hold the button: you see it in the picture and on the timeline. Letting go keeps it at that spot, as one step to undo.
- **Back over the sidebar**, the item shows a red "no" ring and letting go does nothing. **Esc** also calls a drag off.

Double-click an item to add it at the playhead instead.

### The composite divider

The **Composite divider** (Modifiers › Layers) is a row across the timeline. Everything above it is put together first; filters and fades below it act on the whole finished picture, for example a fade to black over every track at once. There is one divider a project, and it cannot be hidden.

### Transitions

A selected video clip has **In** and **Out** transitions: dissolve, fade through black, slide, push and zoom.

The **Transitions** sections in Modifiers have many more, from the classic dissolves, wipes and irises to stylized ones (film burn, VHS tracking, glitch, CRT power off and others). Drop one on a clip's start or end on the timeline. Each is a clip transition with an effect over the change; its length is up to 5 seconds and never longer than the clip.

**Entrances and exits** animate a clip's picture in at its start or out at its end, flat or in 3D: drop in, drop out, slide through, drift in, paper fall, paper pile, roll in and out like a scroll, and fold and unfold.

**Your own transitions…** opens a folder where each `.json` file is one more transition:

```json
{
  "name": "My wobble",
  "group": "Yours",
  "tip": "Shown when you hover over it.",
  "type": "dissolve",
  "duration": 0.8,
  "code": "void mainImage(out vec4 o, in vec2 f) { vec2 uv = f / iResolution.xy; o = pic(uv + vec2(sin(uv.y * 30.0) * 0.02 * bell(), 0.0)); }"
}
```

`type` is the clip transition under it (`dissolve`, `fade`, `slide`, `push` or `zoom`), `duration` its usual length in seconds. `code` is a ShaderToy-style effect over the change, which can use `tp()` (0 to 1 through the transition), `bell()` (0 to 1 and back), `pic(uv)` (the picture), `hash` and `vnoise`, and `iParams.xyz` from `p1`, `p2` and `p3`. Instead of `code`, `effect` can name one of the built-in effects. The list reads the folder when it opens.

### Templates

**Templates** (Modifiers) put several clips in set places: a webcam overlay or bubble, the webcam beside the screen, two, three or four webcams, the screen with two webcams, split screens, picture in picture, comic-book panels in the style of the 1960s and 1970s, a comic strip and a quad film split. Drop one on the picture: the clips under the playhead fill its places, bottom track first.

With the template clip selected, the places show on the picture. Drag a place to move it, drag its corner to size it, and drag the edge two places share to move both. Click a place's label to choose which track fills it. The inspector sets the style, the background colour or picture, the gap between places and, for comics, the dot colour; **Fit clips again** puts the clips back in their places. Templates expect 16:9 clips; others are cropped to fit.

### 3D models

Drop a 3D model (.obj) from Media on the picture to show it spinning there. Select it to set its spin speed, tilt, size and colour, and a **Move** to slide it from where it starts to a second spot (drag the end handle on the picture).

### Captions

- **Caption** (T) adds a caption at the playhead. **Captions… › Open .srt…** brings in a SubRip file; **Save .srt…** writes one.
- **Transcribe** turns speech into captions on your computer: the selected clip, or with nothing selected every clip with sound. With a part marked (I and O), only that part. The first time, **Get speech model** downloads the speech model (142 MB) once.
- **Ignore for transcriptions**, on a clip with sound, leaves it out (music, game sound, a second microphone). It says "no sound heard" when the clip is silent.
- **Export…** has a **Captions** choice: drawn into the picture, saved beside the video as an .srt file (which players and sites can turn on and off), both, or neither.
- A transcribed caption shows its words. Pick some and press **Cut out** to remove them from the video, closing the gap.
- **Captions… › Cut filler words…** finds "um", "uh" and the like in transcribed captions and, on your OK, cuts them out of every track.
- **Captions… › Caption style** sets their size, place (bottom or top), box and colour.

### Effects and particles

- **Effects** adds a filter clip at the playhead. **Looks** are ready-made (Retro TV, Worn VHS tape, Film noir, Cyberpunk glitch, Comic book, Underwater and more); the other submenus add one filter: colour (grayscale, sepia, hue, curves…), retro (CRT, VHS, 8-bit console, film), distortion (glitch, shake, wave, rain on glass…), blur (gaussian, zoom, motion, bokeh, tilt-shift), light (glow, flares, vignette), stylize (toon, edges, halftone, bezel) and chroma key.
- **Particles** adds dust, bokeh, rain, snow, fog, embers, smoke, confetti, fireflies, stars, data streams and more, from a preset or one kind at a time.
- Filter clips go on their own **Filters** tracks and can be moved, trimmed and split like any clip. Select one to change it on the right:
  - **Applies to**: everything below its track (like an adjustment layer), everything above it, only the one video track just below it, or the whole finished frame (captions included).
  - **Fade** eases the filters in and out at the clip's ends.
  - **Presets** swaps in a look or a particle preset (Undo brings yours back).
  - The chips are the filters, run left to right. **Add filter** adds one; **Run earlier** and **Run later** change the order; **Strength** blends each with the picture before it. Every setting has a tooltip, and double-clicking a slider resets it.
- Particles have **Amount**, **Size**, **Speed**, **Direction**, **Wander**, **Depth** (big blurred ones near you, small sharp ones far away), **Layers**, **Colour** and **Blend**: **Screen** or **Add** to glow over the picture, **Normal** to cover it.
- **Your own shader** (under **Custom**) runs GLSL you write or paste, in ShaderToy's form: a `mainImage(out vec4 fragColor, in vec2 fragCoord)` function that reads the picture with `texture(iChannel0, uv)`. **Edit code…** opens an editor with GLSL colouring: the preview follows the code each time it compiles, and errors show under it with their line numbers. **Settings 1 to 4** and **Colour** reach the shader as `iParams` and `iColor`, and **Picture** as `iChannel1`; a line such as `// p1: Wave count` in the code names a setting in the inspector. **Save as preset** keeps a shader in the data folder's `shaders`, where every project finds it under **Start from**; a `.glsl` in a folder under `plugins` shows there too, so shaders can be shared as extensions.
- **Picture heightmap** (under **Distort**) reads a picture you choose as a relief, light parts high and dark parts low: it bends the picture like textured glass and catches a glare from the side you set.
- **Depth of field (depth map)** (under **Blur**) blurs each point by its distance from the focus, read from a depth map: a greyscale picture of the shot, light near and dark far. **Make depth map from this frame** makes one on this computer from the picture under the playhead and puts it in the filter (the first time, **Get depth model** downloads the 27 MB model). For a moving shot, **Make depth video for this clip** makes one ten times a second over the filter clip, which plays along with it (about two-thirds of a second a frame on a fast PC). You can also choose a depth map made elsewhere, or a depth video as an animated GIF or a video file. **Focus**, **In focus** and **Blur** set where it is sharp and how soft the rest goes; **Bokeh highlights** blooms bright points into discs.
- **Face** effects follow faces: **Face blur** (pixelate or blur, for privacy), **Eye replacement** (a picture of yours on each eye, or googly eyes), **Big eyes** and **Lip colour**. Add one to a filter clip over the video, then press **Find faces**: it looks for faces on this computer, ten times a second, and the effect follows up to eight of them. Run it again after moving or trimming the video.
- Several filter clips at once stack: the higher track runs after the lower one, and whole-frame filters run last.

### The look

**Look** sets the video on a background with rounded corners and a shadow (midnight, ocean, sunset, forest, graphite, paper), or **full frame** for none.

## Export

Press **Export…** and choose:

- **Shape**: landscape 16:9, or vertical 9:16 or square 1:1, either cropped to fill the frame or whole with bars. **Follows the cursor** crops too, but moves with the recorded cursor like a camera operator: it holds still while the pointer moves about the middle and glides after it when it nears an edge. Where no recording with a cursor is on screen, the crop stays where it was.
- **Frame rate**: 30, 60 or 120 fps.
- **Codec**: H.264 plays everywhere; HEVC looks the same in about two thirds of the size, but some older players and sites cannot play it.
- **Quality**: smaller file, standard or high, or **Fit under a file size** for a chat or site with an upload limit. With that one, set **Largest file** (10 MB unless you change it) and the bitrate is picked so the whole video stays under it. A long video squeezed into a small size looks soft, so trim it or lower the size and frame rate first.
- **Motion blur**: blur what moves, as a camera would. Slower to export.
- **Captions**: in the picture, as a separate `.srt` file, both, or neither.
- **Loudness**: as mixed, or measured and brought to -14 LUFS (YouTube, Spotify), -16 (podcasts) or -23 (broadcast), so the site does not turn it down.
- **Part**: only the part marked with I and O, or the whole timeline.
- **Every shape**: to post one edit everywhere. After the shape you picked, CanAwesome saves the other two beside it, named with (16x9), (9x16) or (1x1). Cancel stops the rest.
- **Chapters** (when the timeline has markers): one file per part between markers, named after your file, a number and the marker, such as `Lesson - 02 Setting up.mp4`. The part before the first marker is the intro. With **Every shape** too, each chapter comes in every shape.

Then pick a file name. The export runs on the graphics card and the sound is mixed in. Besides MP4 and MKV video, the same dialog makes a **WAV** of the sound only, for a podcast or an audio editor, and animations without sound.

### Animations: GIF, animated PNG and WebP

An **animated GIF** plays anywhere a picture can go: chats, issues, docs and wikis. **Animated WebP** is smaller with full colour and plays in every current browser; **animated PNG** keeps full colour with no dithering, but is bigger and some chats show only its first frame. For all three:

- **Size**: the longer side, from 320 px to 1280 px, or the full size of the shape.
- **Frame rate**: 5 to 50 fps. 10 to 15 suits screen recordings; a GIF cannot show more than 50.
- **Plays**: over and over, or once, twice, 3, 5 or 10 times, then it stops on its last frame.
- **File size**: **Estimate** exports a few seconds from the middle with your settings and works out the whole file's size from them, so you can try settings before the real export.

A GIF has at most 256 colours, so it has more:

- **Colours**: the most a frame may use, 2 to 256. Screens of text and windows often look the same with 32 or 64, in a smaller file.
- **Palette**: **each frame its own** (the truest colour, picked from what changed in that frame), **one for the whole GIF** (steady colours from frame to frame and a smaller file; the frames wait in a temporary file beside the GIF until the last one is in) or **grays**.
- **Dithering**: how colours the palette lacks are made from dots of the ones it has. **None** is crisp and best for screens; **pattern** stays steady from frame to frame; **Floyd–Steinberg**, **Sierra Lite** and **Atkinson** give the smoothest gradients, photos and webcams. Colours the palette has are never dithered, so text stays clean either way.
- **Unchanged pixels**: left out, so each frame stores only what moved and the frame before shows through. A screen recording shrinks a lot. Frames that change nothing are always merged into the one before.
- **Counts as changed**: any change, or only changes bigger than a shade, a small change or a clear one. Ignoring small changes shrinks recordings of video or a noisy webcam, but too much leaves faint trails.

WebP has **Quality**: exact (lossless, best for text), high, standard or smaller.

### Pictures

- **Save frame…** saves the picture at the playhead as a PNG or JPEG, 1920 × 1080, as the export draws it.
- **Marker frames…** shows when the timeline has markers (Ctrl+M adds one at the playhead). It saves the picture at every marker as a PNG in a folder you pick, named in order after the marker: `01 Title screen.png`, `02 Settings menu.png` and so on. Use it for the steps of a how-to, store page screenshots or release notes.

## Save, recover and reopen

- **Save** (Ctrl+S) writes a `.canawesome` project. It stores where your media is both relative to the project and as a full path, so a project folder can be moved. If media has moved, a banner offers **Locate** for each missing file.
- CanAwesome asks before New, Open or closing the window throws away unsaved changes. The title shows a star (`*`) when there are any.
- Every change is also kept in an autosave journal. After a crash, the next start offers to recover the unsaved work, with its undo history. It may also offer the crash report it saved; nothing is sent anywhere.
- The start screen lists your recent projects.

## Plugins

Callouts, steps, highlights and arrows are plugins: small JavaScript programs that draw shapes and text, run in a sandbox with no access to your files or the network. **Plugins › Add or remove plugins…** adds one from a .zip file, a folder or a GitHub link, shows you what it is before installing it, and removes the ones you added. The Plugins menu then adds its clips at the playhead. Writing plugins: [docs/dev/plugins.md](../dev/plugins.md).

## AI agents

CanAwesome can be driven by an AI agent or a script on your computer: **Agents: off** in the toolbar (or **Preferences → Agents**) turns on a local socket for it, and `canawesome-cli mcp` connects an MCP client such as Claude. It is off until you turn it on, and only programs running as you on this computer can connect. Agents can also look at the timeline frame by frame and listen to it, and what they change is marked as theirs in the undo history.

For an agent to connect without any helper program, tick **Real-time socket for agents (MCP)** under **Preferences → Agents → Network Security**. CanAwesome is then an MCP server at `http://127.0.0.1:47800/mcp`; **Copy Claude Code command** copies the line that adds it to Claude Code. Only this computer can connect unless you list other addresses (WSL, another computer on your network); they always need the access token shown there. Commands: [docs/dev/commands.md](../dev/commands.md).
