/*
 * TI-84 CLAUDE CLIENT — ESP32 bridge firmware
 *
 * The ESP32 sits between a TI-84 Plus CE (over its USB-serial port) and the
 * Claude API (over the phone-hotspot WiFi). The exact same serial protocol is
 * spoken to the Arduino Serial Monitor, so the whole bridge can be bench-
 * tested with no calculator attached — see docs/BENCH-TEST.md.
 *
 * Serial protocol, 115200 baud, line-oriented:
 *   calculator -> ESP32
 *     <any line of text>\n     ask Claude (kept as conversation history)
 *     /reset\n                 forget the conversation
 *     /status\n                report model, wifi, heap, turn count
 *     /model haiku|sonnet\n    switch model
 *     /reboot\n                restart the ESP32
 *   ESP32 -> calculator
 *     !<status line>\n         boot/wifi/error/info lines (plain text)
 *     0x02 ...text... 0x03     Claude's reply, streamed as plain ASCII,
 *                              framed by STX/ETX bytes
 *
 * Requirements (Arduino IDE):
 *   - Board package: "esp32" by Espressif. Board entry matches the hardware:
 *     "ESP32 Dev Module" for a classic devkit (FT232 wiring option), or
 *     "ESP32S3 Dev Module" with Tools > USB CDC On Boot enabled for a
 *     native-USB S3 board. Either way the calculator link is Serial at
 *     115200. See docs/WIRING.md for why the board choice matters.
 *   - Library: ArduinoJson 7.x by Benoit Blanchon
 *   - Copy secrets.h.example -> secrets.h and fill it in. NEVER commit it.
 */

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include "secrets.h"

// ---------------------------------------------------------------- config ---
static const char *MODEL_HAIKU  = "claude-haiku-4-5"; // fast + cheap default
static const char *MODEL_SONNET = "claude-sonnet-5";  // smarter, pricier

#define BAUD_RATE          115200
#define MAX_TOKENS         512          // reply cap; calculator screen is small
#define HISTORY_MAX_CHARS  4000         // rolling conversation memory
#define MAX_TURNS          12
#define PROMPT_MAX         512
#define API_HOST           "api.anthropic.com"
#define API_PORT           443
#define STREAM_TIMEOUT_MS  30000UL

#define CH_STX             0x02         // start of Claude reply
#define CH_ETX             0x03         // end of Claude reply

static const char SYSTEM_PROMPT[] =
    "You are Claude, answering on a TI-84 Plus CE calculator screen fed by an "
    "ESP32 bridge. The screen fits 40 columns of plain text. Keep answers "
    "short and direct - usually under 500 characters. Plain ASCII only: no "
    "markdown, no emoji, no special typography. Write math in calculator "
    "style, e.g. x^2, sqrt(x), 3/4, pi.";

// ----------------------------------------------------------------- state ---
struct Turn {
    String role;
    String content;
};
static Turn history[MAX_TURNS];
static int  turnCount = 0;

static String currentModel = MODEL_HAIKU;
// claude-sonnet-5 runs adaptive thinking unless explicitly disabled, which
// adds latency + cost before the first visible character. On a calculator we
// want text immediately, so thinking is switched off whenever Sonnet is used.
static bool   thinkingOff  = false;

static WiFiClientSecure tls;

// --------------------------------------------------------------- history ---
static size_t historyChars() {
    size_t total = 0;
    for (int i = 0; i < turnCount; i++) total += history[i].content.length();
    return total;
}

static void dropOldestPair() {
    int n = (turnCount >= 2) ? 2 : turnCount;
    for (int i = n; i < turnCount; i++) history[i - n] = history[i];
    turnCount -= n;
    for (int i = turnCount; i < MAX_TURNS; i++) history[i].content = "";
}

static void pushTurn(const char *role, const String &content) {
    if (turnCount == MAX_TURNS) dropOldestPair();
    history[turnCount].role    = role;
    history[turnCount].content = content;
    turnCount++;
    while (historyChars() > HISTORY_MAX_CHARS && turnCount > 2) dropOldestPair();
}

static void popLastTurn() {
    if (turnCount > 0) {
        turnCount--;
        history[turnCount].content = "";
    }
}

// -------------------------------------------------- ASCII sanitizer -------
// The calculator only renders printable ASCII. Map the common typographic
// UTF-8 sequences to ASCII lookalikes and drop everything else.
static String sanitizeAscii(const char *utf8) {
    String out;
    const uint8_t *p = (const uint8_t *)utf8;
    while (*p) {
        uint8_t b = *p;
        if (b < 0x80) {
            if (b == '\t') out += ' ';
            else if (b == '\n' || (b >= 0x20 && b < 0x7F)) out += (char)b;
            p++;
        } else if (b == 0xC2 && p[1] == 0xA0) {          // nbsp
            out += ' '; p += 2;
        } else if (b == 0xE2 && p[1] == 0x80) {
            uint8_t c = p[2];
            if (c == 0x98 || c == 0x99) out += '\'';      // curly single quotes
            else if (c == 0x9C || c == 0x9D) out += '"';  // curly double quotes
            else if (c == 0x93 || c == 0x94) out += '-';  // en/em dash
            else if (c == 0xA6) out += "...";             // ellipsis
            p += 3;
        } else {
            // skip the whole multi-byte character
            if      (b >= 0xF0) p += 4;
            else if (b >= 0xE0) p += 3;
            else if (b >= 0xC0) p += 2;
            else                p += 1;
        }
    }
    return out;
}

// ------------------------------------------------------ low-level reads ---
// -1 = timeout, -2 = connection closed
static int timedRead(uint32_t timeoutMs) {
    uint32_t start = millis();
    while (millis() - start < timeoutMs) {
        if (tls.available()) return tls.read();
        if (!tls.connected() && !tls.available()) return -2;
        delay(1);
    }
    return -1;
}

static bool readLineRaw(String &line, uint32_t timeoutMs) {
    line = "";
    for (;;) {
        int b = timedRead(timeoutMs);
        if (b < 0) return false;
        if (b == '\n') return true;
        if (b != '\r' && line.length() < 1024) line += (char)b;
    }
}

static long readChunkSize() {
    String l;
    if (!readLineRaw(l, STREAM_TIMEOUT_MS)) return -1;
    if (l.isEmpty() && !readLineRaw(l, STREAM_TIMEOUT_MS)) return -1;
    return strtol(l.c_str(), nullptr, 16);
}

static void skipChunkTrailer() {
    // consume the CRLF that follows each chunk payload
    int b;
    do { b = timedRead(2000); } while (b >= 0 && b != '\n');
}

static bool readHeaders(int &status, bool &chunked, long &contentLength) {
    String l;
    if (!readLineRaw(l, STREAM_TIMEOUT_MS)) return false;
    int sp = l.indexOf(' ');
    status = (sp > 0) ? l.substring(sp + 1).toInt() : 0;
    chunked = false;
    contentLength = -1;
    while (readLineRaw(l, STREAM_TIMEOUT_MS)) {
        if (l.isEmpty()) return true;
        String low = l;
        low.toLowerCase();
        if (low.startsWith("transfer-encoding:") && low.indexOf("chunked") >= 0)
            chunked = true;
        else if (low.startsWith("content-length:"))
            contentLength = low.substring(15).toInt();
    }
    return false;
}

static String readWholeBody(bool chunked, long contentLength, size_t cap) {
    String out;
    if (chunked) {
        for (;;) {
            long n = readChunkSize();
            if (n <= 0) break;
            for (long i = 0; i < n; i++) {
                int b = timedRead(STREAM_TIMEOUT_MS);
                if (b < 0) return out;
                if (out.length() < cap) out += (char)b;
            }
            skipChunkTrailer();
        }
    } else {
        long remaining = (contentLength >= 0) ? contentLength : (long)cap;
        while (remaining-- > 0) {
            int b = timedRead(2000);
            if (b < 0) break;
            if (out.length() < cap) out += (char)b;
        }
    }
    return out;
}

// ------------------------------------------------------------- API call ---
static String buildRequestBody() {
    JsonDocument doc;
    doc["model"]      = currentModel;
    doc["max_tokens"] = MAX_TOKENS;
    doc["stream"]     = true;
    doc["system"]     = SYSTEM_PROMPT;
    if (thinkingOff) doc["thinking"]["type"] = "disabled";
    JsonArray msgs = doc["messages"].to<JsonArray>();
    for (int i = 0; i < turnCount; i++) {
        JsonObject m = msgs.add<JsonObject>();
        m["role"]    = history[i].role;
        m["content"] = history[i].content;
    }
    String body;
    serializeJson(doc, body);
    return body;
}

// One SSE "data:" line -> maybe some streamed text or metadata.
static void handleSseLine(const String &line, bool &started, bool &done,
                          bool &errored, String &reply, String &stopReason,
                          long &tokensIn, long &tokensOut, String &apiError) {
    if (!line.startsWith("data:")) return;   // skip "event:" lines and blanks
    String payload = line.substring(5);
    payload.trim();
    if (payload.isEmpty()) return;

    JsonDocument doc;
    if (deserializeJson(doc, payload) != DeserializationError::Ok) return;
    const char *type = doc["type"] | "";

    if (!strcmp(type, "content_block_delta")) {
        const char *dtype = doc["delta"]["type"] | "";
        if (!strcmp(dtype, "text_delta")) {
            String clean = sanitizeAscii(doc["delta"]["text"] | "");
            if (!started) { Serial.write(CH_STX); started = true; }
            Serial.print(clean);
            if (reply.length() < 3000) reply += clean;
        }
    } else if (!strcmp(type, "message_start")) {
        tokensIn = doc["message"]["usage"]["input_tokens"] | -1L;
    } else if (!strcmp(type, "message_delta")) {
        const char *sr = doc["delta"]["stop_reason"] | "";
        if (*sr) stopReason = sr;
        long outTok = doc["usage"]["output_tokens"] | -1L;
        if (outTok >= 0) tokensOut = outTok;
    } else if (!strcmp(type, "message_stop")) {
        done = true;
    } else if (!strcmp(type, "error")) {
        apiError = String(doc["error"]["message"] | "unknown mid-stream error");
        errored = true;
    }
}

static bool streamSse(bool chunked, String &reply, String &stopReason,
                      long &tokensIn, long &tokensOut, String &apiError) {
    String line;
    bool started = false, done = false, errored = false, closed = false;

    while (!done && !errored && !closed) {
        long remaining = -1;
        if (chunked) {
            remaining = readChunkSize();
            if (remaining <= 0) break;   // 0 = final chunk, <0 = closed/timeout
        }
        while (!done && !errored && (!chunked || remaining > 0)) {
            int b = timedRead(STREAM_TIMEOUT_MS);
            if (b < 0) {
                closed = true;
                if (b == -1) { errored = true; apiError = "stream timeout"; }
                break;
            }
            if (chunked) remaining--;
            if (b == '\n') {
                handleSseLine(line, started, done, errored, reply, stopReason,
                              tokensIn, tokensOut, apiError);
                line = "";
            } else if (b != '\r' && line.length() < 8192) {
                line += (char)b;
            }
        }
        if (chunked && !closed && !done && !errored) skipChunkTrailer();
    }

    if (started) { Serial.write(CH_ETX); Serial.println(); }
    return started && !errored && !reply.isEmpty();
}

static void reportApiError(int status, const String &body) {
    String errType = "http_error", errMsg = "";
    JsonDocument doc;
    if (deserializeJson(doc, body) == DeserializationError::Ok) {
        errType = String(doc["error"]["type"] | "http_error");
        errMsg  = String(doc["error"]["message"] | "");
    }
    Serial.print("!ERR http=");
    Serial.print(status);
    Serial.print(" ");
    Serial.print(errType);
    if (!errMsg.isEmpty()) { Serial.print(": "); Serial.print(errMsg); }
    Serial.println();
    if      (status == 401) Serial.println("!HINT check ANTHROPIC_API_KEY in secrets.h");
    else if (status == 404) Serial.println("!HINT model id not found - firmware out of date?");
    else if (status == 429) Serial.println("!HINT rate limited - wait a bit and retry");
    else if (status >= 500) Serial.println("!HINT server busy - just retry");
}

static void askClaude(const String &prompt) {
    pushTurn("user", prompt);
    String body = buildRequestBody();

    Serial.print("!QUERY ");
    Serial.println(currentModel);

    if (!tls.connect(API_HOST, API_PORT)) {
        Serial.println("!ERR tls connect failed (wifi ok? internet on hotspot?)");
        popLastTurn();
        return;
    }

    tls.print(String("POST /v1/messages HTTP/1.1\r\n") +
              "Host: " API_HOST "\r\n" +
              "x-api-key: " + ANTHROPIC_API_KEY + "\r\n" +
              "anthropic-version: 2023-06-01\r\n" +
              "content-type: application/json\r\n" +
              "connection: close\r\n" +
              "content-length: " + body.length() + "\r\n\r\n");
    tls.print(body);

    int  status = 0;
    bool chunked = false;
    long contentLength = -1;
    if (!readHeaders(status, chunked, contentLength)) {
        Serial.println("!ERR no response (timeout)");
        tls.stop();
        popLastTurn();
        return;
    }

    if (status != 200) {
        String errBody = readWholeBody(chunked, contentLength, 2048);
        tls.stop();
        reportApiError(status, errBody);
        popLastTurn();
        return;
    }

    String reply, stopReason, apiError;
    long tokensIn = -1, tokensOut = -1;
    bool ok = streamSse(chunked, reply, stopReason, tokensIn, tokensOut, apiError);
    tls.stop();

    if (!ok) {
        if (!apiError.isEmpty()) {
            Serial.print("!ERR ");
            Serial.println(apiError);
        } else {
            Serial.println("!ERR empty reply");
        }
        popLastTurn();
        return;
    }

    pushTurn("assistant", reply);

    Serial.print("!DONE");
    if (tokensIn  >= 0) { Serial.print(" in=");  Serial.print(tokensIn); }
    if (tokensOut >= 0) { Serial.print(" out="); Serial.print(tokensOut); }
    Serial.println();
    if (stopReason == "max_tokens")
        Serial.println("!NOTE reply hit the length cap - say 'continue' for more");
}

// ------------------------------------------------------------------ wifi ---
static void connectWiFi() {
    WiFi.mode(WIFI_STA);
    // Modem sleep keeps average current low enough for calculator bus power.
    WiFi.setSleep(true);
    // If the calculator browns out during WiFi bursts, also cap radio power —
    // the phone hotspot is inches away:
    // WiFi.setTxPower(WIFI_POWER_11dBm);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    Serial.print("!WIFI connecting to ");
    Serial.println(WIFI_SSID);
    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) delay(200);
    if (WiFi.status() == WL_CONNECTED) {
        Serial.print("!WIFI OK ");
        Serial.println(WiFi.localIP());
    } else {
        Serial.println("!WIFI FAIL check hotspot name/password in secrets.h");
    }
}

// -------------------------------------------------------------- commands ---
static void handleCommand(const String &cmd) {
    if (cmd == "/reset") {
        turnCount = 0;
        for (int i = 0; i < MAX_TURNS; i++) history[i].content = "";
        Serial.println("!RESET conversation cleared");
    } else if (cmd == "/status") {
        Serial.print("!STATUS model=");
        Serial.print(currentModel);
        Serial.print(" wifi=");
        Serial.print(WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0);
        Serial.print("dBm heap=");
        Serial.print(ESP.getFreeHeap());
        Serial.print(" turns=");
        Serial.println(turnCount);
    } else if (cmd == "/model haiku") {
        currentModel = MODEL_HAIKU;
        thinkingOff  = false;
        Serial.print("!MODEL ");
        Serial.println(currentModel);
    } else if (cmd == "/model sonnet") {
        currentModel = MODEL_SONNET;
        thinkingOff  = true;   // see note at the top: keep replies instant
        Serial.print("!MODEL ");
        Serial.println(currentModel);
    } else if (cmd == "/reboot") {
        Serial.println("!REBOOT");
        delay(100);
        ESP.restart();
    } else {
        Serial.println("!ERR unknown command (/reset /status /model haiku|sonnet /reboot)");
    }
}

static void handleLine(String line) {
    line.trim();
    if (line.isEmpty()) return;
    if (line[0] == '/') {
        // The calculator keypad types capitals only; commands are
        // case-insensitive.
        String cmd = line;
        cmd.toLowerCase();
        handleCommand(cmd);
        return;
    }
    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("!ERR no wifi - is the phone hotspot on?");
        return;
    }
    askClaude(line);
}

// -------------------------------------------------------------- lifecycle --
void setup() {
    Serial.begin(BAUD_RATE);
    delay(200);
    Serial.println();
    Serial.println("!BOOT ti84-claude-bridge v1");
    connectWiFi();
    // Skipping cert validation keeps the sketch simple; the only secret in
    // transit is the API key to a host we chose. For belt-and-braces, pin the
    // root CA with tls.setCACert(...) instead.
    tls.setInsecure();
    Serial.println("!READY type a question, or /status /reset /model haiku|sonnet");
}

void loop() {
    static String line;
    static uint32_t lastWifiRetry = 0;

    while (Serial.available()) {
        char c = (char)Serial.read();
        if (c == '\r') continue;
        if (c == '\n') {
            handleLine(line);
            line = "";
        } else if (line.length() < PROMPT_MAX) {
            line += c;
        }
    }

    if (WiFi.status() != WL_CONNECTED && millis() - lastWifiRetry > 10000) {
        lastWifiRetry = millis();
        WiFi.reconnect();
    }
}
