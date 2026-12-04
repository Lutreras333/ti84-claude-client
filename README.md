# TI-84 Claude Client

This is the client for a real TI-84 Plus CE. A separate DIY device, not a TI-84, lives in
[ti84-ai](https://github.com/Lutreras333/ti84-ai).

Claude on a TI-84 Plus CE graphing calculator. The goal: type a question on
the calculator keypad and read the answer as it streams onto the calculator
screen, over a phone hotspot.

**Status: in progress, not yet running.** The ESP32 firmware, the calculator
program and the serial protocol between them are written. Nothing has been
compiled or run on hardware yet. This page will say so, with a photo, when a
full question-and-answer round trip works.

The calculator cannot reach Wi-Fi on its own, so an ESP32 dev board acts as a
bridge: the calculator drives the ESP32 over USB serial, and the ESP32 joins
the hotspot and streams from the Claude API.

## Architecture

```
 ┌──────────────┐  USB (OTG)   ┌─────────┐  WiFi    ┌────────────┐  HTTPS   ┌────────────┐
 │ TI-84 Plus CE│◄────────────►│  ESP32  │◄────────►│Phone hotspot│◄───────►│ Claude API │
 │  prgmCLAUDE  │  serial text │ bridge  │          │            │          │ (Anthropic)│
 └──────────────┘   115200 bd  └─────────┘          └────────────┘          └────────────┘
```

Two programs, one wire:

| Side | Code | What it does |
|---|---|---|
| **Calculator**: [calculator/claude/](calculator/claude/) | C, built with the [CE toolchain](https://ce-programming.github.io/toolchain/) | Acts as USB **host** through an OTG adapter (`usbdrvce` + `srldrvce`), renders a 40-column color streaming chat transcript with `graphx`, and maps the keypad to text entry (letters as printed on the case, `alpha` toggles digits) |
| **Bridge**: [firmware/ti84-claude-bridge/](firmware/ti84-claude-bridge/) | Arduino C++ on an ESP32 | Joins the phone hotspot, calls the Claude Messages API with `stream: true` over TLS, parses the SSE stream, keeps a rolling conversation history, and strips replies down to the plain ASCII the calculator can render |

### Serial protocol

Line-oriented text at **115200 baud**. The Arduino Serial Monitor speaks the
same protocol as the calculator, so the cloud half can be bench-tested with
no calculator attached ([docs/BENCH-TEST.md](docs/BENCH-TEST.md)).

| Direction | Framing |
|---|---|
| calculator to ESP32 | one line = one prompt; slash commands `/reset`, `/status`, `/model haiku\|sonnet`, `/reboot` (case-insensitive; the keypad types capitals) |
| ESP32 to calculator | Claude's reply streamed between **STX** (`0x02`) and **ETX** (`0x03`) bytes; `!`-prefixed status lines (boot, Wi-Fi, errors, token counts) travel outside the frame |

## Hardware

The calculator's serial driver (`srldrvce`) supports USB CDC-ACM, FTDI and
PL2303 devices only. A classic devkit's CP2102/CH340 USB port cannot be the
calculator link. Two layouts work:

- **Option A:** a native-USB ESP32 (S3, S2 or C3), whose USB port
  enumerates as CDC-ACM.
- **Option B:** any classic ESP32 plus an FT232 USB-serial adapter wired to
  its UART0 pins.

Either way the calculator is the USB host, through a mini-B OTG adapter,
and the ESP32 gets its own 5 V supply; the calculator's port is not assumed
to power it. Diagrams and details: [docs/WIRING.md](docs/WIRING.md). Parts:
[docs/SHOPPING.md](docs/SHOPPING.md).

## Build & flash

**ESP32 bridge** (walkthrough: [docs/BENCH-TEST.md](docs/BENCH-TEST.md)):

1. Arduino IDE with the `esp32` board package and **ArduinoJson 7.x**. Pick
   the board entry matching the hardware; on an S3, enable USB CDC On Boot.
2. Copy `firmware/ti84-claude-bridge/secrets.h.example` to `secrets.h` and
   fill in the hotspot credentials and an Anthropic API key. `secrets.h` is
   gitignored; the key lives only on the ESP32.
3. Upload, open the Serial Monitor at 115200 baud, ask a question.

**Calculator program** (walkthrough:
[calculator/claude/README.md](calculator/claude/README.md)):

1. Install the [CE C toolchain](https://ce-programming.github.io/toolchain/)
   and run `make` in `calculator/claude/`.
2. Send the built `CLAUDE.8xp` plus the C libraries (`clibs.8xg`, from
   [CE-Programming/libraries](https://github.com/CE-Programming/libraries/releases))
   to the calculator with TI Connect CE.
3. On OS 5.5+ install [arTIfiCE](https://yvantt.github.io/arTIfiCE/) once,
   then run `prgmCLAUDE`.

## Controls

| Key | Action |
|---|---|
| letter keys | Type (alpha layout printed on the case) |
| `alpha` | Toggle letters / digits |
| `del` | Backspace |
| `enter` | Send prompt to Claude |
| `clear` | Clear input; press again on empty line to quit |

## Roadmap

- [ ] **M0: bench test.** Flash the ESP32 and chat with Claude from the Serial
      Monitor, no calculator involved.
- [ ] **M1: calculator online.** Prompts typed on the keypad, replies
      streaming onto the calculator screen.
- [ ] **M2: polish.** Transcript scrollback, word wrap, battery tuning.

A box gets ticked when it has been done on the hardware, with a photo or a
log in this repo.

## Models & cost

Default model is `claude-haiku-4-5`. A typical exchange is a few hundred
tokens and costs a fraction of a cent. `/model sonnet` switches to
`claude-sonnet-5` for harder questions; the firmware turns off extended
thinking on Sonnet so the reply starts streaming at once.

## Known limits

- **TLS without certificate verification.** The firmware connects to the
  Claude API with `setInsecure()`: encryption without a server-identity
  check, chosen to keep the sketch simple
  ([ti84-claude-bridge.ino](firmware/ti84-claude-bridge/ti84-claude-bridge.ino)).
  The practical risk: a man-in-the-middle on the network path could read
  the API key. Pinning the API's root CA with `setCACert()` is the next
  firmware change.
- **The calculator program has not been built yet.** Until `CLAUDE.8xp` has
  been produced by the CE toolchain and run, the build steps above are the
  intended procedure, not a verified one.
