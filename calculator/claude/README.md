# CLAUDE.8xp: calculator-side program

C program for the TI-84 Plus CE that turns the calculator into a chat
terminal for the ESP32 bridge.

Status: written, not yet compiled. The build steps below are the intended
procedure; no verified binary exists yet.

## Build (on the PC)

1. Install the [CE C toolchain](https://ce-programming.github.io/toolchain/).
2. In this folder run `make`.
3. Output: `bin/CLAUDE.8xp`.

## Install on the calculator

1. Send `bin/CLAUDE.8xp` to the calculator with TI Connect CE.
2. One time: also send `clibs.8xg` from
   [CE-Programming/libraries releases](https://github.com/CE-Programming/libraries/releases).
   The program uses the graphx, usbdrvce and srldrvce libraries from it.
3. OS 5.5 or newer: install [arTIfiCE](https://yvantt.github.io/arTIfiCE/)
   once, then launch the program through it. Older OSes run it directly.

## Notes

- The USB event handler in `src/main.c` follows the toolchain's
  `examples/library_examples/srldrvce/srl_echo` example (compared against
  upstream master on 3-Dec-2026).
- `srldrvce` supports USB CDC-ACM, FTDI and PL2303 devices only. A classic
  devkit's CP2102/CH340 bridge will not open; `srl_Open` failures are shown
  on screen with the error code. Hardware options:
  [docs/WIRING.md](../../docs/WIRING.md).
- Screen: a 40x25 character transcript (8x8 font) plus a 2-row input bar.
  Colors: yellow for bridge status, green for the user, white for Claude.
- The bridge does the heavy lifting (Wi-Fi, TLS, JSON, history). This
  program ships lines of text out and prints the bytes that come back.
