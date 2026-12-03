# Bench test: chat with Claude before any wiring exists

The bridge speaks the same serial protocol to the Arduino Serial Monitor as
it will to the calculator. So the first milestone is: flash the ESP32, open
the Serial Monitor, and have a conversation. No calculator or adapter is
involved.

## One-time setup (PC side)

1. Install the Arduino IDE (2.x) from arduino.cc.
2. Add ESP32 board support: File > Preferences > Additional boards manager
   URLs, add
   `https://espressif.github.io/arduino-esp32/package_esp32_index.json`,
   then Tools > Board > Boards Manager, search **esp32** (by Espressif),
   install.
3. Install the JSON library: Tools > Manage Libraries, search
   **ArduinoJson** (by Benoit Blanchon), install version 7.x.
4. Open `firmware/ti84-claude-bridge/ti84-claude-bridge.ino`.
5. In the same folder, copy `secrets.h.example` to `secrets.h` and fill in:
   - the phone hotspot's name and password (turn the hotspot on),
   - an Anthropic API key from [console.anthropic.com](https://console.anthropic.com).
6. Tools > Board: pick the board you have. Classic devkit: "ESP32 Dev
   Module". ESP32-S3: "ESP32S3 Dev Module", and enable Tools > USB CDC On
   Boot. Tools > Port: the COM port that appears when the board is plugged
   in. If none appears, install the CP210x or CH340 driver for the board.
7. Note for later: the bench test works on any ESP32 board, but only some
   boards can talk to the calculator afterwards. See [WIRING.md](WIRING.md)
   before buying.

## Flash and talk

1. Turn on the phone hotspot.
2. Click Upload. Some boards need the BOOT button held during
   "Connecting...".
3. Open the Serial Monitor. Set 115200 baud and line ending "Newline".
4. Expected boot sequence:

   ```
   !BOOT ti84-claude-bridge v1
   !WIFI connecting to MyPhone
   !WIFI OK 172.20.10.4
   !READY type a question, or /status /reset /model haiku|sonnet
   ```

5. Type `what is the derivative of x^3?` and press Enter:

   ```
   !QUERY claude-haiku-4-5
   The derivative of x^3 is 3x^2, by the power rule: d/dx x^n = n*x^(n-1).
   !DONE in=112 out=31
   ```

   The reply streams in live. Follow-ups keep the conversation
   (`and at x=2?`).

6. Try the commands: `/status`, `/model sonnet`, `/model haiku`, `/reset`.

When this transcript works, the Wi-Fi and API side is done. The remaining
work is the calculator link.

## Troubleshooting

| Symptom | Likely cause / fix |
|---|---|
| No COM port appears | USB cable is charge-only (swap it), or missing CP210x/CH340 driver |
| Garbage characters in monitor | Baud mismatch. Set the monitor to 115200 |
| `!WIFI FAIL` | Hotspot off, wrong SSID/password, or the hotspot name has non-ASCII characters (rename it). On iPhone enable "Maximize Compatibility"; it forces 2.4 GHz, which classic ESP32s need |
| `!ERR tls connect failed` | Connected to the hotspot but no internet. Check the phone has data |
| `!ERR http=401 authentication_error` | API key wrong or revoked. Recheck `secrets.h` |
| `!ERR http=429` | Rate limited. Wait a minute |
| `!ERR http=500` / `529` | Server busy. Retry |
| Board reboots mid-reply (`!BOOT` again) | Power dip. Use a better USB cable or port |
| Nothing happens when typing | Serial Monitor line ending must be "Newline" |

## Cost

A typical exchange is a few hundred tokens. On `claude-haiku-4-5` that
costs a fraction of a cent. `claude-sonnet-5` costs more per token.
