# 0035 Teleprompter

Date: 2026-12-14. Status: accepted.

## Context

The owner asked for a Teleprompter section on the Record tab: load a script, show or hide a virtual teleprompter window, keep its place in the project file always, a **Save as Preferred** button that writes the app-wide preferences after the confirmation "Are you sure?  This will overwrite the current global preferences for the Teleprompter.", and a **Rehearsal Run**. They also asked whether teleprompter hardware (Elgato, Neewer, F8 Universal, TeleScroll) could be detected and chosen.

Research, 2026-12-14: the Elgato Prompter (9 inch) and Prompter XL (15.6 inch, 1080p) are screens of their own on one USB-C cable that Windows treats as an extra monitor (the first through DisplayLink). Neewer and F8-style prompters are beam-splitter glass over a monitor, tablet or phone the user already has, which Windows cannot tell from any other display. TeleScroll is prompter software, not a screen. Prompters with an HDMI monitor (for example, Glide Gear or Ikan models) show up as whatever monitor they contain.

## Decision

- A `TeleprompterWindow` (QML): frameless, always on top, excluded from capture with `SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)` (Windows 10 2004+; it says so when it cannot). It has a reading line a third of the way down, a speed from 1 to 10, a text size, Mirror and Flip on its bar for glass, and full screen on the display it is on (F11, or a button by its close button; amended 2026-12-14, see below). Keys cover play and pause, speed, paging and size, the keys presentation remotes and foot pedals send.
- It follows the recording when **Scroll while recording** is on: it shows the count down, scrolls from the start of recording, and pauses and stops with it. An instant replay session doesn't scroll it.
- **Prompter screens:** a display whose names contain "prompter" or "elgato" (`app/TeleprompterText.hpp`, `looksLikePrompter`) is where the teleprompter opens the first time (no project or preferred settings yet), full screen and mirrored. Any other display is reached by dragging the window there.
- **Amended 2026-12-14 (owner's review):** the Record tab's Display picker, Fill it, Mirror and Flip are gone. The window can be moved, so it goes full screen where it is (F11 or the button by its close button; Escape leaves). Mirror and Flip moved onto the window's bar.
- **Storage:** the settings live in the project file as `teleprompter` (`core::Project::teleprompter`), written without an undo step, and undo never puts an old value back. Moving the window marks the project modified only while the window is shown. The preferences (`[teleprompter] preferred` in the app settings) hold place and look, not the script.
- **Control surfaces:** Stream Deck, Logitech and MIDI control of the teleprompter come through the shared input layer and bridge plugins planned in PR 195, not through teleprompter-specific code.

## Consequences

- Prompter hardware support is untested (we have none), and the README asks for testers. Elgato detection depends on the monitor name Windows reports, which has not been seen on a real unit.
- Remote and pedal keys only reach the teleprompter while its window has focus, until the input layer can route them globally.
