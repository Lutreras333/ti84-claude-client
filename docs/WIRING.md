# Wiring plan

Status: planned, not yet verified on hardware.

## The constraint that shapes the layout

The calculator side uses the CE toolchain's `srldrvce` serial driver. It
supports exactly three USB device types: CDC-ACM, FTDI and PL2303. The
CP2102 and CH340 bridge chips on classic ESP32 devkits are none of these,
so the calculator cannot talk to a classic devkit's USB port. Two layouts
work.

## Option A: native-USB ESP32

```
TI-84 Plus CE           OTG adapter           cable            ESP32-S3 board
mini-USB port ────────► mini-B male to ─────► USB-A to ──────► native USB port
(USB host)              USB-A female          USB-C            (CDC-ACM)
```

An ESP32-S3, S2 or C3 board's native USB port enumerates as USB CDC-ACM,
which `srldrvce` opens as a CDC device. In Arduino, enable Tools > USB CDC
On Boot so `Serial` speaks this port. Boards with two USB-C ports have one
native USB and one UART bridge; the calculator must be on the native one.

## Option B: classic ESP32 plus an FT232 adapter

```
TI-84 Plus CE ──► OTG adapter ──► FT232 breakout     FT232     ESP32 devkit
                                  (USB side)         TX ─────► RX0 (GPIO3)
                                                     RX ◄───── TX0 (GPIO1)
                                                     GND ───── GND
```

`srldrvce` supports FTDI, so an FT232RL breakout carries the calculator
link. Set the breakout's voltage jumper to 3.3 V. The devkit's own USB port
is then used for flashing only. UART0 is shared with the onboard bridge
chip and boot messages: disconnect the FT232 wires while flashing from the
PC, and expect the ESP32's boot text to reach the calculator on reset.

## Host role

The OTG adapter grounds the ID pin of the calculator's mini-AB port, which
switches the calculator into USB host mode. Without it the calculator sits
in device mode and nothing enumerates.

## Power

Do not assume the calculator's port can feed an ESP32 with Wi-Fi on. An
ESP32 idles around 40-80 mA and spikes to roughly 300-500 mA during
transmit bursts. Power the ESP32 from its own 5 V supply (power bank or
wall adapter), with ground common to the serial link. The firmware enables
Wi-Fi modem sleep, which lowers average draw, not peaks. A 470-1000 uF
capacitor across 5 V and GND helps with spikes either way.

## Bring-up order

1. Pass the [bench test](BENCH-TEST.md) first, so Wi-Fi and the API are
   known good before the calculator enters the picture.
2. Build `CLAUDE.8xp` ([calculator/claude/README.md](../calculator/claude/README.md))
   and send it plus `clibs.8xg` to the calculator with TI Connect CE. On
   OS 5.5+ install arTIfiCE once.
3. Connect the chain for the chosen option. Power the ESP32 from its own
   supply.
4. Run `prgmCLAUDE`. The program prints "Bridge connected." when
   `srl_Open` succeeds, or "Serial open failed (error N)" when the USB
   device type is not supported.
5. Type a question and press enter.

## Controls on the calculator

| Key | Action |
|---|---|
| letter keys | Type (alpha layout printed on the case above each key) |
| `alpha` | Toggle letters / digits |
| `del` | Backspace |
| `enter` | Send prompt |
| `clear` | Clear the input line; press again on empty line to quit |
