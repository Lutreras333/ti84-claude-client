# Parts list

Status: planned build; parts not yet bought or verified on hardware.

Read [WIRING.md](WIRING.md) first. The calculator's serial driver
(`srldrvce`) supports USB CDC-ACM, FTDI and PL2303 devices only. The
CP2102/CH340 bridge chip on a classic ESP32 devkit is none of these, so a
classic devkit's USB port cannot be the calculator link. Pick option A or B.

## Option A: native-USB ESP32 (fewer parts)

| Item | Approx. | Notes |
|---|---|---|
| ESP32-S3 dev board | $10 | Its native USB port enumerates as CDC-ACM, which srldrvce opens. An ESP32-S2 or C3 board also works. Some S3 boards have two USB-C ports, one native USB and one UART bridge; the calculator must get the native one. |
| Mini-USB OTG adapter, mini-B male to USB-A female | $3 | Plugs into the calculator's port and switches it to USB host. Must say OTG, not a plain extension. |
| USB-A to USB-C data cable | $2 | From the OTG adapter to the board's native USB port. |

## Option B: classic ESP32 plus an FTDI adapter

| Item | Approx. | Notes |
|---|---|---|
| ESP32 devkit (WROOM-32) | $8 | Its onboard CP2102/CH340 port is used for flashing from the PC only. |
| FT232RL USB-serial breakout, jumper set to 3.3 V | $5 | srldrvce supports FTDI. This board carries the calculator link, wired to the devkit's UART0 pins. |
| Mini-USB OTG adapter as above | $3 | |
| USB cable matching the FT232 board's connector | $2 | |
| Jumper wires | $2 | TX, RX and GND between the FT232 and the devkit. |

## Either option

| Item | Approx. | Notes |
|---|---|---|
| 5 V supply for the ESP32: small power bank or wall adapter | varies | Planned from the start. The calculator's port is not assumed to power an ESP32 through Wi-Fi bursts. |
| 470-1000 uF electrolytic capacitor, 6.3 V or more | $2 | Optional smoothing across 5 V and GND. |

Already on hand: the calculator, a phone for the hotspot, and the
calculator's usual mini-USB cable for transferring the program from the PC.
