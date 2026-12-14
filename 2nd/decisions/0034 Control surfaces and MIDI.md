# 0034 Control surfaces and MIDI

- Status: Proposed
- Date: 2026-12-14

## Context

People want to edit with physical controls: jog and shuttle units, editing keyboards, Stream Decks, dial consoles and MIDI controllers. Today the keyboard shortcuts are fixed `Shortcut` items in QML, transport (play, step, shuttle) is not a command anywhere outside the window, and the agent socket cannot push state to anything. Plugins ([[decisions/0013 Plugin sandbox|0013]], [[decisions/0029 Plugin API 1|0029]]) are a pure render sandbox and cannot read devices. The teleprompter needs remote keys and Stream Deck control as well. Full design: `docs/dev/controls.md`.

## Decision

- **One input layer for every control, the keyboard included.** Drivers turn devices into controls of a few kinds (button, encoder, shuttle, absolute, pressure, output). A binder applies the active profile, context and layer and runs an *action*.
- **Actions** are every [[decisions/0017 Command bus|command bus]] command (with context tokens such as `$playhead` and `$selection`) plus new, non-undoable app actions for transport, navigation and view, registered so the socket and MCP see them. Today's QML shortcuts move onto them.
- **In-process drivers** for MIDI through libremidi (Windows MIDI Services, WinMM, ALSA) and raw HID through hidapi. First devices: generic MIDI with learn, Contour ShuttlePRO v2 and ShuttleXpress, then the Blackmagic Speed Editor, Mackie Control surfaces and X-keys.
- **Bridges, not SDKs**: devices owned by a vendor app (Stream Deck, Logitech MX Creative Console) get a small plugin for that app, in its own MIT-licensed repository, talking to the [[decisions/0019 Agent socket|agent socket]]. The socket gains `events.subscribe` and notifications so bridges can show state.
- **Keystroke presets** for devices with no SDK (TourBox, Monogram, foot pedals).
- **Profiles** are per device model and per user, `canawesome-controls/1` JSON in the config folder, never in the project file. Bindings act only while CanAwesome is in front unless marked *also in the background* (recording, markers, teleprompter).
- **Jog input is coalesced to the frame clock** with a per-binding acceleration curve; a knob turn on an undoable command is one undo step.

## Alternatives

- **Link vendor SDKs into the app.** Their licences and runtimes (Node, .NET, marketplace DRM) do not belong inside a GPL-3.0 C++ app, and each would tie a release to a vendor's.
- **Keystrokes only** (let every vendor app send shortcuts). No jog acceleration, no absolute faders, no feedback, and every device depends on its vendor's app.
- **Device drivers as plugins now.** Plugin API 1 has no I/O by design; opening it for drivers is a security change for little gain at this stage. Declarative device definitions (data, no code) are the planned middle ground.
- **RtMidi** instead of libremidi: older and MIDI 1.0 only, but kept as a fallback.

## Consequences

- Two new native dependencies (libremidi, hidapi), both GPL-compatible. Linux needs a udev rule for hidraw.
- The Speed Editor depends on a community-published handshake (Apache-2.0) with no vendor documentation; firmware could break it.
- Effort: about three weeks for the action layer, remappable keys, MIDI and the Contour devices; about six more for the Stream Deck bridge, Speed Editor, Mackie Control and the rest. Target 0.2.
