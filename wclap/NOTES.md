# LibreArp

WCLAP of [LibreArp](https://librearp.gitlab.io) 2.5 by the LibreArp contributors (GPL-3.0-or-later). Not an official build.

Build: `scripts/build-port.sh ../librearp` in `circuit-forge`.

## What was changed

- The silent mono input and output are left out, LibreArp only makes notes.
- The editor runs in the page with a processor of its own and sends the pattern when it was edited. `wclap/sync.h` describes it.
- The events of an edited pattern are built on the main thread. The audio thread only takes them and never waits for the editor. The original
  builds them on the audio thread, under a lock.
- The audio thread allocates no memory: the held keys and the MIDI buffer are kept, and events are no longer copied.
- Pattern files are picked and downloaded by the browser. A file that isn't a pattern is refused, the original crashes or clears the pattern.
- Loading a pattern clears the selection, whose notes may not exist any more.
- Values out of range in a state or a file are limited, and a loop without a length plays nothing.
- A key that was passed on, in the non-playing mode "Passthrough" or bypassed, gets its note off even if LibreArp has started playing in the
  meantime. In the original the note hangs. All other notes are the original's.
- A loop that was dragged together at the first beat can be dragged open again. Choices in the menus can't be overwritten by a playing song.
- The search for updates is left out, its switch is disabled.

## What to know

- LibreArp needs held notes, a pattern, and a host that sends its notes on to an instrument.
- The global settings are kept for the next session if the host gives the plugin a folder. "Smooth scrolling" is on again whenever the editor
  opens, as in the original.
- In the non-playing mode "Pattern" the pattern follows the computer's clock, as in the original.
- Not tested: in a DAW and in openDAW.
