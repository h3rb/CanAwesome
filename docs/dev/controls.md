# Control surfaces, MIDI and editing peripherals

Status: design, nothing built yet. Why: [decision 0034](../../2nd/decisions/0034%20Control%20surfaces%20and%20MIDI.md).

## Verdict

Build it, as **one input layer that every physical control goes through, the keyboard included**. A jog wheel, a MIDI fader, a Stream Deck key and the Space bar are all *controls*; a profile *binds* each control to an *action*; actions are command bus commands plus a small set of app actions (transport, navigation, view) that the bus does not have today. Devices never call the app directly.

The one strong recommendation: **read MIDI (libremidi) and raw HID (hidapi) inside the app, ship built-in profiles for a short list of devices, and reach the vendor-hosted devices (Stream Deck, Logitech MX Creative Console) through small bridge plugins that talk to the agent socket.** Do not link any vendor SDK into the app. Start with the layer and remappable keyboard shortcuts, because that alone fixes today's hard-coded shortcuts and every later device is then a driver plus a default profile.

## What exists today

- Edits go through `core::CommandBus` by name with JSON params ([commands.md](commands.md)). The agent socket exposes the bus as JSON-RPC ([decision 0019](../../2nd/decisions/0019%20Agent%20socket.md)).
- Transport and navigation (play, pause, step a frame, jump to an edit, mark in and out, nudge) are **not** bus commands. They are 50-odd `Shortcut` items in `Main.qml` calling QML functions, listed by hand in `ShortcutsDialog.qml`. Nothing outside the window can play, shuttle or step.
- The socket answers requests but never pushes anything, so an outside device cannot show the app's state (a lit Play key, a timecode).
- Plugins (API 1) are pure render functions in a sandbox with no I/O ([decision 0013](../../2nd/decisions/0013%20Plugin%20sandbox.md), [0029](../../2nd/decisions/0029%20Plugin%20API%201.md)). They cannot be device drivers, and should not become them in API 1.

## Architecture

```
 device I/O thread                         GUI thread
 ┌──────────────────────┐   ControlEvent   ┌────────────────────┐   Action   ┌──────────────────────┐
 │ Keyboard (Qt keys)   │ ───────────────▶ │ Binder             │ ─────────▶ │ ActionRegistry       │
 │ MIDI   (libremidi)   │   queued,        │  profile + context │            │  bus commands        │
 │ HID    (hidapi)      │   coalesced per  │  + layer + gesture │            │  app actions         │
 │ Socket (bridges)     │   frame          │  → action, params  │            │  (transport, view…)  │
 └──────────────────────┘                  └────────────────────┘            └──────────┬───────────┘
            ▲                                                                           │ state changes
            └────────────── Feedback (LEDs, displays, motor faders, key images) ◀───────┘
```

### Controls

Every driver turns its device into a list of controls of a few kinds. The binder only knows these kinds, never a device.

| Kind | Events | Examples |
|---|---|---|
| `button` | down, up (the binder derives press, hold, double, chord) | keys, pads, foot pedals, MCU buttons |
| `encoder` | relative ticks, with time | jog wheels, endless knobs, Stream Deck+ and MX dials, TourBox dial |
| `shuttle` | absolute position, springs back to centre | ShuttlePRO ring, Speed Editor in shuttle mode |
| `absolute` | value 0..1 (7, 14 or 32 bit) | faders, pots, touch strips, MIDI 2.0 controllers |
| `pressure` | value 0..1 while held | velocity and aftertouch on pads |
| `output` | LED (on, off, colour), text, image, motor position | Speed Editor LEDs, MCU LCD and faders, X-keys backlights, Stream Deck keys |

A control's address is stable across sessions and ports: `midi:<port name>#<n>/cc:<channel>:<number>`, `hid:<vid>:<pid>#<n>/jog`, `key:Ctrl+Shift+M`, `bridge:streamdeck/<device>/<key>`. `#n` tells two identical devices apart, by USB serial where there is one, else by order.

### Actions

`ActionRegistry` lists everything a control can do, each with a name, label, group, kind and params schema, in the bus's own `noun.verb` style:

- **Every bus command**, automatically. Params may use *context tokens* the app fills in when the action fires: `$playhead`, `$selection` (the selected clip), `$track`, `$in`, `$out`. A binding to `clip.split {"clip": "$selection", "at": "$playhead"}` works without the device knowing any ids.
- **App actions**, new, not undoable, registered beside the bus so the socket and MCP see them too: `transport.play`, `transport.pause`, `transport.toggle`, `transport.shuttle {rate}`, `transport.jog {frames}`, `playhead.step`, `playhead.jump {to: edit|marker, dir}`, `range.mark-in`, `range.mark-out`, `view.zoom`, `view.tab`, `selection.next`, `record.toggle`, `prompter.*` for the teleprompter. Today's QML shortcuts move onto these, so the keyboard, the CLI, the socket and every device share one path.
- **Continuous actions** take a value or a delta: `transport.shuttle`, `transport.jog`, `view.zoom`, and bus commands with one numeric param (`clip.set-audio volume`, `clip.set-keyframe scale`). The binding says which param the control drives and over what range.

Each action can report **state** (`transport.toggle` → playing; `record.toggle` → recording; a continuous action → its current value) so feedback has something to show.

### Bindings and profiles

A binding is: control + gesture (`press`, `release`, `hold ≥ ms`, `double`, `turn`, `move`) + optional layer → action + params + behaviour (repeat while held, step, invert, dead zone, acceleration) + feedback rule.

- **Layers** come from modifier controls: a device's Shift key, a foot pedal held, the keyboard's Alt. The Speed Editor and X-keys need these to be useful.
- **Contexts** pick which bindings are live: `everywhere`, `edit`, `record`, `recording` (a take is running), `prompter`, `text` (a text field has focus: letter keys type, devices still work), `dialog`. The most specific context wins and falls back to the next.
- **Profiles** are per device model, with built-in defaults that can't be edited (copy to change) and any number of user profiles. Stored as `canawesome-controls/1` JSON in the user's config folder, one file a profile, so they can be shared, put in a repository or handed out by a teacher. Not in the project file: controls belong to the person, not the edit.
- **Background**: by default a binding acts only while a CanAwesome window is in front, so a Speed Editor shared with another app does nothing in the wrong one. A binding can opt in to *also in the background*, which recording, marker and teleprompter controls need (the person is in the app they are recording). HID and MIDI devices can do this with no keyboard hook; the keyboard keeps only the existing global record shortcut.

### Jog, shuttle and acceleration

- **Coalesce to the frame clock.** Devices report up to 1000 times a second. The driver thread adds up ticks; the binder applies them once a displayed frame, latest seek wins, so a fast spin never floods the decoder. Latency budget: under 10 ms from report to action, one frame to picture.
- **Jog** moves `frames = ticks × step × (1 + k·v^p)`, where `v` is ticks a second over a short window. Slow turns are frame-exact; fast turns cover seconds. `k` and `p` are per binding, shown as a curve in the editor, with presets *Exact*, *Balanced* (default), *Fast*. While playing, jog nudges the playhead; with *scrub* on, sound plays at the jog's speed.
- **Shuttle** maps the ring's position to a rate table with a little hysteresis: ±¼, ½, 1, 2, 4, 8, 16×; back at centre it pauses. Reverse rates need smooth backward playback from the preview pipeline; until it has that, reverse shuttle steps back in jumps.
- **Relative MIDI encoders** come in three encodings (two's complement, sign bit, offset 64). Learn detects which from the first few messages; the editor lets the person override.
- **Undo for knobs**: a turn of a knob bound to an undoable command is one `beginGroup`/`endGroup`, closed 400 ms after the last tick, so "Undo Volume" undoes the whole turn.

### Feedback

- State changes in the action registry go to every output bound to them: the Play LED, the record LED, the layer LED, an MCU fader following the clip's volume, the MCU LCD showing the bound names and the timecode display showing the playhead.
- **The socket needs push.** Add `events.subscribe {topics}` and JSON-RPC notifications (`state.changed`, `playhead`, `selection`) so bridges can light keys and draw dials. Agents gain from it too. This is the one change outside the controls code that the bridges need.

### Threading and safety

- One I/O thread owns hidapi and libremidi; it posts `ControlEvent`s to the GUI thread, where the binder and the bus run, as the bus requires.
- Devices that vanish and return (sleep, unplug) keep their profile by address. A device that errors is closed and listed as *not responding*; the app never blocks on a device.
- Nothing from a device can install, delete files or reach the network: actions are the same list a person can click.

## Device access

| Path | Covers | Library | Licence | Notes |
|---|---|---|---|---|
| MIDI 1.0 and 2.0 | any MIDI controller, MCU and HUI surfaces | **libremidi** (C++20, header or compiled) | BSD 2-clause per FreeBSD's port; check `LICENSE.md` before adding | One API over Windows MIDI Services (UMP, MIDI 2.0), WinMM, ALSA sequencer and raw, PipeWire, JACK, CoreMIDI. Fits C++20. RtMidi (MIT-style) is the fallback, MIDI 1.0 only. |
| Windows MIDI Services | the Windows backend | via libremidi | MIT | Generally available in Windows 11 24H2 and 25H2 from February 2026, rolled out gradually. Multi-client, so a controller is no longer locked by the first app that opens it. Keep WinMM as the fallback where the service is missing. |
| Raw HID | ShuttlePRO/Xpress, Speed Editor, X-keys, Stream Deck direct (later) | **hidapi** | choice of GPL-3.0, BSD or its own permissive licence | Windows HID API and Linux hidraw. Linux needs a udev rule with `TAG+="uaccess"`; ship `70-canawesome-controls.rules` in the Linux package. |
| Keyboard | every key | Qt | — | Replaces the fixed `Shortcut` items. |
| Gamepads (later) | Xbox, PlayStation and other pads | SDL3 gamepad subsystem only | zlib | Qt 6 has no gamepad module. Sticks and triggers make a decent shuttle for people who already own one. |
| Bridges | Stream Deck, MX Creative Console, anything with its own host app | the agent socket | bridge's own | See below. |

All of these are compatible with GPL-3.0-or-later. Neither Qt nor the standard library offers MIDI or HID, so these are the only two new native dependencies, both fetched by CMake like Catch2.

## Devices

### Native (in-process driver and a built-in profile)

- **Contour ShuttlePRO v2 and ShuttleXpress.** Plain HID, no handshake: buttons, a 15-position shuttle ring, a jog wheel. Cheap, common in schools and archives, and simple enough to be the first HID device. Open-source readers exist to check the report layout against (`opencontourshuttle`, `ShuttleControlUSB`); confirm with a capture on real hardware.
- **Blackmagic Speed Editor.** Popular and well made: about 40 keys with LEDs, a heavy jog wheel with jog, shuttle and scroll modes. It talks HID but needs an authentication handshake before it reports anything; the handshake was worked out by Sylvain Munaut and published under Apache-2.0, which may be used in a GPL-3.0 program. Write our own from the published description and credit it. Risks: there is no official documentation, firmware could change it, and the vendor's own editor may hold the device at the same time (fine: CanAwesome acts only when in front unless told otherwise). Name it only to say what it works with.
- **X-keys** (P.I. Engineering). Documented HID reports from the maker, MIT reference library (SuperFlyTV `xkeys`), dozens of layouts including foot pedals and jog-shuttle units, backlit keys. One driver covers the range from the maker's report tables.
- **Generic MIDI** with learn. Any knob box, pad grid or keyboard: cheap, already owned by many animators and game makers.
- **Mackie Control (MCU) and HUI surfaces.** A de facto MIDI protocol that many surfaces speak: transport keys, a jog wheel, banks of eight motor faders and encoders with select, mute and solo, a two-line LCD and a timecode display. One driver gives tracks (volume, mute, hide) on faders, transport on keys and the playhead on the timecode display. Write the mapping from the surfaces' published implementation charts.

### Bridged (a small plugin in the vendor's app, talking to the agent socket)

- **Elgato Stream Deck**, including the Stream Deck+ dials. The vendor app owns the device; its SDK (`@elgato/streamdeck`, TypeScript on Node, MIT) runs plugins as separate processes. A *CanAwesome* Stream Deck plugin lists actions from `actions.list`, runs them over the socket, and lights keys from `events.subscribe`. Make it a separate repository under MIT, so the vendor marketplace's packaging and DRM rules (new plugins from January 2026) never touch the GPL app. This is also how the teleprompter's Stream Deck control should be done: `prompter.*` actions in the registry, one plugin.
- **Logitech MX Creative Console and Loupedeck.** Logitech has folded Loupedeck into the MX Creative Console and the *Logi Actions SDK* (C# on .NET 8; a Node.js SDK in alpha). Same bridge pattern, same socket, separate repository.
- Driving a Stream Deck directly over HID is possible (community libraries document it) but fights the vendor app for the device; keep it for people without that app, later.

### Keystroke (the vendor app sends keys; we ship presets)

- **TourBox** (Neo, Elite, Lite), **Monogram** and older **Palette** units, Xencelabs Quick Keys, gaming keypads: no public SDK found for TourBox; these are set up in their own apps to send keystrokes. Once shortcuts can be remapped, CanAwesome ships an importable preset for each vendor app and a *Peripheral keys* page listing safe keys to bind. Monogram's current state as a company could not be confirmed; do not depend on it.
- **USB foot pedals** sold as keyboards land here too; a pedal that sends `PageDown` already drives the teleprompter.

## Plugins, the bus, the socket and MCP

- **Drivers stay in the app** for now. Plugin API 1 is a pure render sandbox and should stay that way.
- **Device definitions as data**: a later, additive step lets a JSON file describe a simple HID or MIDI device (ids, which bytes or messages are which controls, the picture layout for the editor, a default profile). No code, no permission, so people can add a device without a release. Devices needing a handshake or a real protocol stay native.
- **Plugins gain actions**: an overlay plugin's params are reachable through bus commands already (`annotation.set`, `overlay.add`), so a knob can drive them. A plugin declaring its own named actions belongs in a later plugin API.
- **New commands**, on the bus and so on the socket and MCP: `actions.list`, `action.run {name, params}`, `controls.devices`, `controls.profiles`, `controls.profile-get`, `controls.profile-set`, `controls.bind`, `controls.learn {action}` (waits for the next control touched), `controls.simulate {control, event}` (injects an event: tests, and lets an agent check a profile without the hardware), `events.subscribe`. An agent can then do "put track volumes on my X-Touch faders" for the person.

## The mapping editor

Preferences → **Controls**, a full-window page, laid out for 1920×1080 with nothing wasted:

```
┌ Profile [Speed Editor – Editing ▾] [Copy] [Import] [Export]   Context: (Everywhere)(Edit)(Record)(Prompter)   Layer: [Base][Shift]   [● Learn] ┐
├───────────────┬──────────────────────────────────────────────────────────────┬──────────────────────────────────┤
│ DEVICES  260px│ THE DEVICE, drawn to scale (fills the middle)                │ BINDING  420px                   │
│ ● Keyboard    │  every control labelled with what it does in this context    │ Control: JOG wheel (encoder)     │
│ ● Speed Editor│  and layer; touched controls light up live; click to select  │ Gesture: [Turn][Press][Hold]     │
│ ● X-Touch One │  generic MIDI: a grid built from the controls seen so far    │ Action:  [transport.jog      🔍] │
│ ○ ShuttlePRO  │                                                              │ Step 1 frame  Curve [Balanced ▾] │
│   (unplugged) │                                                              │ ╭─ acceleration curve, live dot ╮│
│ + Add bridge  │                                                              │ Feedback: LED follows playing    │
├───────────────┴──────────────────────────────────────────────────────────────┴──────────────────────────────────┤
│ ACTIONS (search, grouped; drag onto a control)  │ CONFLICTS 2  │ EVENT MONITOR (collapsible: raw messages as they arrive) │
└──────────────────────────────────────────────────────────────────────────────────────────────────────────────────┘
```

- **Learn** both ways: pick an action and press *Learn*, then touch a control; or touch a control first and the right panel opens on it. MIDI learn detects button versus fader versus relative encoder from the first messages.
- **The keyboard is a device** in the same list, drawn as a keyboard. `ShortcutsDialog` becomes a read-only view generated from the active profile, so it can no longer drift from the real keys.
- **Conflicts** (one control bound twice in a context, a key that a text field needs) are listed at the bottom, never blocking.
- **Overlay in the editor**: holding a device's layer key shows a small heads-up card of what each control now does; jog and shuttle show their rate (`4×`) at the preview's corner for a second. Both can be turned off.
- **Plug in a known device** → a toast: *ShuttlePRO v2 connected, using the Editing profile. Customize…*.
- Test without hardware: the event monitor has *Simulate*, which calls `controls.simulate`.

## Who gains what, in order

| Audience | Uses | Most wanted |
|---|---|---|
| Educators | record lessons, step through, mark, caption | Stream Deck (record, pause, marker, prompter), foot pedal, then ShuttleXpress |
| Documentation specialists | long screen recordings, cut and caption | jog and shuttle for review (ShuttlePRO, Speed Editor), keys for split, ripple delete, marker |
| Animators | keyframes, motion, zoom, colour | knobs and dials on continuous params (MIDI knob boxes, MX dials, TourBox), MIDI 2.0 resolution later |
| Game makers | capture gameplay, instant replay, quick cuts | Stream Deck and gamepads for replay and markers, MIDI pads for triggers |

Ordered by how many people each step reaches: remappable keys and the action layer (everyone) → Stream Deck bridge (largest installed base, shared with the teleprompter) → generic MIDI with learn and the Contour Shuttles (cheap, common) → Speed Editor and MCU with full feedback → Logitech bridge, X-keys, gamepads → MIDI 2.0 and device definitions.

## Phases

Effort is in focused working days for one developer, assisted as the project is now, and assumes the hardware is on the desk.

| Phase | Builds | Effort |
|---|---|---|
| 1. Action layer and keys | `ActionRegistry` with app actions; QML shortcuts moved onto it; binder with contexts and layers; profiles as JSON; keyboard device; the Controls page with keyboard learn; generated shortcuts list; `actions.list`, `action.run`, `controls.*` | 8 to 10 |
| 2. MIDI and Shuttle | libremidi (Windows MIDI Services, WinMM, ALSA); generic MIDI learn incl. relative encoders; hidapi; ShuttlePRO v2 and ShuttleXpress driver, picture and profile; jog and shuttle engine with coalescing and curves; udev rule | 6 to 8 |
| 3. Push and Stream Deck | `events.subscribe` and notifications on the socket; MIT Stream Deck plugin (actions, key state, dials); teleprompter actions in it | 5 to 6 |
| 4. Speed Editor and MCU | Speed Editor handshake, keys, LEDs, jog modes; MCU/HUI driver with faders, LCD, timecode; motor fader feedback; knob undo grouping | 8 to 10 |
| 5. Wider | Logi Actions plugin; X-keys family; SDL3 gamepads; keystroke presets for TourBox and others; device definitions as data; MIDI 2.0 high resolution | 10 to 12 |

Phases 1 and 2 are the useful core (about three weeks). Hardware to buy for testing: a ShuttleXpress, a Speed Editor, a Behringer X-Touch One or similar MCU surface, a Stream Deck+ and any cheap MIDI knob box. Phase 1 fits 0.2; nothing here is needed for 0.1.

## Open

- Smooth reverse playback above 1× for the shuttle (preview pipeline).
- Read `libremidi`'s `LICENSE.md` and the Speed Editor handshake's licence before vendoring either.
- Whether built-in profiles copy each vendor's familiar layout or use one CanAwesome layout across devices. Recommendation: one layout, so a person moving between devices finds Play, Split and Mark in the same place.

## Sources

- Windows MIDI Services general availability: [Windows blog, 2026-02-17](https://blogs.windows.com/windowsexperience/2026/02/17/making-music-with-midi-just-got-a-real-boost-in-windows-11/), [project site](https://microsoft.github.io/MIDI), [repository](https://github.com/microsoft/midi)
- libremidi: [repository](https://github.com/celtera/libremidi), [FreeBSD port (licence)](https://www.freshports.org/audio/libremidi)
- hidapi licence: [Debian copyright file](https://sources.debian.org/src/hidapi/0.15.0-2/debian/copyright)
- Speed Editor handshake: [speed-editor-client README](https://pkg.go.dev/github.com/JamesBalazs/speed-editor-client), [Node.js implementation](https://github.com/rradomir/Speed-Editor-NodeJS)
- Contour Shuttle readers: [opencontourshuttle](https://awesome.ecosyste.ms/projects/github.com%2Fematech%2Fopencontourshuttle)
- X-keys: [SuperFlyTV xkeys (MIT)](https://github.com/SuperFlyTV/xkeys), [maker's SDKs](https://piengineering.com/pages/windows-sdks)
- Stream Deck SDK: [elgatosf/streamdeck](https://github.com/elgatosf/streamdeck), [Maker console (2026 marketplace rules)](https://maker.elgato.com/)
- Logi Actions SDK: [documentation](https://logitech.github.io/actions-sdk-docs)
- TourBox: [third-party support notes](https://commandpost.fcp.cafe/control-surfaces/tourbox/)
- Mackie Control behaviour: [Logic Pro control surfaces guide](https://support.apple.com/guide/logicpro-css/toc)
