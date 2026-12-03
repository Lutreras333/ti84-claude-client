/*
 * CLAUDE — TI-84 Plus CE chat client for the ESP32 Claude bridge
 *
 * The calculator acts as USB host: plug the ESP32 devkit in through a
 * mini-USB OTG adapter and this program drives the board's CP210x/CH340
 * USB-serial chip at 115200 baud via the CE toolchain's srldrvce driver.
 *
 * Protocol (see firmware/ti84-claude-bridge/ti84-claude-bridge.ino):
 *   send:    one line of text = a prompt for Claude
 *   receive: '!' status lines (shown in yellow),
 *            Claude's reply framed between STX (0x02) and ETX (0x03).
 *
 * Keys: letters as printed on the case, [alpha] toggles letters/digits,
 *       [del] backspace, [enter] send, [clear] clear line / quit.
 *
 * Build: CE C toolchain (https://ce-programming.github.io/toolchain/), `make`.
 * Not yet compiled or run. The USB event handler follows the toolchain's
 * examples/library_examples/srldrvce/srl_echo example (compared against
 * upstream master on 3-Dec-2026).
 *
 * Bridge hardware note: srldrvce supports USB CDC-ACM, FTDI and PL2303
 * devices only. A classic devkit's CP2102/CH340 bridge is NOT supported;
 * use a native-USB ESP32 (S2/S3/C3 in CDC mode) or an FT232 adapter. See
 * docs/WIRING.md. srl_Open failures are reported on screen with the error
 * code.
 *
 * On-calc requirements: clibs.8xg installed; arTIfiCE on OS 5.5+.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <graphx.h>
#include <usbdrvce.h>
#include <srldrvce.h>
#include <ti/getcsc.h>

/* ------------------------------------------------------------ serial ---- */

static srl_device_t srl;
static bool srl_ready = false;
static int  srl_open_err = 0;   /* nonzero = last srl_Open error, shown once */
static uint8_t srl_buf[512];

static usb_error_t handle_usb_event(usb_event_t event, void *event_data,
                                    usb_callback_data_t *callback_data)
{
    usb_error_t err;

    /* Let the serial driver see every USB event first */
    err = srl_UsbEventCallback(event, event_data, callback_data);
    if (err != USB_SUCCESS)
        return err;

    /* Reset newly connected devices so they enumerate */
    if (event == USB_DEVICE_CONNECTED_EVENT &&
        !(usb_GetRole() & USB_ROLE_DEVICE)) {
        usb_ResetDevice((usb_device_t)event_data);
    }

    /* Open a newly enabled device as a serial port */
    if (event == USB_HOST_CONFIGURE_EVENT ||
        (event == USB_DEVICE_ENABLED_EVENT &&
         !(usb_GetRole() & USB_ROLE_DEVICE))) {
        usb_device_t device;
        srl_error_t serr;

        /* Already have a serial device: ignore the new one */
        if (srl_ready)
            return USB_SUCCESS;

        if (event == USB_HOST_CONFIGURE_EVENT) {
            device = usb_FindDevice(NULL, NULL, USB_SKIP_HUBS);
            if (device == NULL)
                return USB_SUCCESS;
        } else {
            device = (usb_device_t)event_data;
        }

        serr = srl_Open(&srl, device, srl_buf, sizeof srl_buf,
                        SRL_INTERFACE_ANY, 115200);
        if (serr != SRL_SUCCESS) {
            /* Unsupported device type or init failure; reported from the
             * main loop. srl_ready stays false so a later device can try. */
            srl_open_err = (int)serr;
            return USB_SUCCESS;
        }
        srl_ready = true;
    }

    if (event == USB_DEVICE_DISCONNECTED_EVENT && srl_ready &&
        (usb_device_t)event_data == srl.dev) {
        srl_Close(&srl);
        srl_ready = false;
    }

    return USB_SUCCESS;
}

/* ----------------------------------------------------------- console ---- */

#define FONT_W      8
#define FONT_H      8
#define COLS        40          /* 320 / 8 */
#define TRANS_ROWS  25          /* transcript area; input bar below */

#define C_BG        gfx_black
#define C_CLAUDE    gfx_white
#define C_USER      gfx_green
#define C_STATUS    gfx_yellow

static char    grid[TRANS_ROWS][COLS];
static uint8_t row_color[TRANS_ROWS];
static uint8_t cur_row, cur_col;
static uint8_t cur_color = C_STATUS;

static void draw_cell(uint8_t r, uint8_t c, char ch)
{
    gfx_SetTextFGColor(row_color[r]);
    gfx_SetTextXY(c * FONT_W, r * FONT_H);
    gfx_PrintChar(ch);
}

static void redraw_transcript(void)
{
    uint8_t r, c;
    gfx_SetColor(C_BG);
    gfx_FillRectangle(0, 0, 320, TRANS_ROWS * FONT_H);
    for (r = 0; r < TRANS_ROWS; r++)
        for (c = 0; c < COLS && grid[r][c]; c++)
            draw_cell(r, c, grid[r][c]);
}

static void console_newline(void)
{
    cur_col = 0;
    if (cur_row < TRANS_ROWS - 1) {
        cur_row++;
    } else {
        memmove(grid[0], grid[1], (size_t)(TRANS_ROWS - 1) * COLS);
        memmove(row_color, row_color + 1, TRANS_ROWS - 1);
    }
    memset(grid[cur_row], 0, COLS);
    row_color[cur_row] = cur_color;
    if (cur_row == TRANS_ROWS - 1)
        redraw_transcript();
}

static void console_putc(char ch)
{
    if (ch == '\n') {
        console_newline();
        return;
    }
    if (ch < ' ' || ch > '~')
        return;
    if (cur_col >= COLS)
        console_newline();
    grid[cur_row][cur_col] = ch;
    row_color[cur_row] = cur_color;
    draw_cell(cur_row, cur_col, ch);
    cur_col++;
}

static void console_print(const char *s)
{
    while (*s)
        console_putc(*s++);
}

/* --------------------------------------------------------- input bar ---- */

#define INPUT_MAX 74

static char    input[INPUT_MAX + 1];
static uint8_t input_len = 0;
static bool    alpha_mode = true;

static void redraw_input(void)
{
    const int y_sep = TRANS_ROWS * FONT_H;      /* 200 */
    uint8_t i;

    gfx_SetColor(gfx_white);
    gfx_HorizLine(0, y_sep + 1, 320);
    gfx_SetColor(C_BG);
    gfx_FillRectangle(0, y_sep + 3, 320, 240 - (y_sep + 3));

    /* mode indicator */
    gfx_SetTextFGColor(C_STATUS);
    gfx_SetTextXY(0, y_sep + 5);
    gfx_PrintChar(alpha_mode ? 'A' : '1');
    gfx_PrintChar('>');

    /* the typed prompt, wrapped over two rows (37 + 37 chars) */
    gfx_SetTextFGColor(gfx_white);
    for (i = 0; i < input_len && i < 74; i++) {
        uint8_t r = i / 37;
        uint8_t c = i % 37;
        gfx_SetTextXY((3 + c) * FONT_W, y_sep + 5 + r * (FONT_H + 2));
        gfx_PrintChar(input[i]);
    }
    /* cursor */
    if (input_len < 74) {
        uint8_t r = input_len / 37;
        uint8_t c = input_len % 37;
        gfx_SetTextXY((3 + c) * FONT_W, y_sep + 5 + r * (FONT_H + 2));
        gfx_PrintChar('_');
    }
}

/* --------------------------------------------------------- keymaps ------ */
/* TI-OS alpha layout: the letter printed above each key on the case.       */

static const char ALPHA_MAP[0x40] = {
    [sk_Math]   = 'A', [sk_Apps]  = 'B', [sk_Prgm]   = 'C',
    [sk_Recip]  = 'D', [sk_Sin]   = 'E', [sk_Cos]    = 'F',
    [sk_Tan]    = 'G', [sk_Power] = 'H', [sk_Square] = 'I',
    [sk_Comma]  = 'J', [sk_LParen]= 'K', [sk_RParen] = 'L',
    [sk_Div]    = 'M', [sk_Log]   = 'N', [sk_7]      = 'O',
    [sk_8]      = 'P', [sk_9]     = 'Q', [sk_Mul]    = 'R',
    [sk_Ln]     = 'S', [sk_4]     = 'T', [sk_5]      = 'U',
    [sk_6]      = 'V', [sk_Sub]   = 'W', [sk_Store]  = 'X',
    [sk_1]      = 'Y', [sk_2]     = 'Z',
    [sk_0]      = ' ',                    /* space on [0], like TI-OS   */
    [sk_3]      = '\'',                   /* theta key -> apostrophe    */
    [sk_DecPnt] = ':', [sk_Chs]   = '?', [sk_Add]    = '"',
};

static const char NUM_MAP[0x40] = {
    [sk_0] = '0', [sk_1] = '1', [sk_2] = '2', [sk_3] = '3', [sk_4] = '4',
    [sk_5] = '5', [sk_6] = '6', [sk_7] = '7', [sk_8] = '8', [sk_9] = '9',
    [sk_DecPnt] = '.', [sk_Div] = '/', [sk_Mul] = '*', [sk_Sub] = '-',
    [sk_Add] = '+', [sk_LParen] = '(', [sk_RParen] = ')',
    [sk_Comma] = ',', [sk_Chs] = '-', [sk_Power] = '^',
};

/* ------------------------------------------------------------ actions --- */

static void send_prompt(void)
{
    cur_color = C_USER;
    if (cur_col)
        console_newline();
    console_print("You: ");
    console_print(input);
    console_putc('\n');

    srl_Write(&srl, input, input_len);
    srl_Write(&srl, "\n", 1);

    input_len = 0;
    input[0] = '\0';
    redraw_input();
}

static bool in_reply = false;

static void process_rx_byte(uint8_t b)
{
    if (b == 0x02) {                       /* STX: Claude reply starts */
        cur_color = C_CLAUDE;
        if (cur_col)
            console_newline();
        console_print("Claude: ");
        in_reply = true;
        return;
    }
    if (b == 0x03) {                       /* ETX: reply finished */
        console_putc('\n');
        in_reply = false;
        return;
    }
    cur_color = in_reply ? C_CLAUDE : C_STATUS;
    console_putc((char)b);
}

/* --------------------------------------------------------------- main --- */

int main(void)
{
    bool announced = false;

    memset(grid, 0, sizeof grid);
    memset(row_color, C_STATUS, sizeof row_color);
    cur_row = cur_col = 0;

    gfx_Begin();
    gfx_FillScreen(C_BG);
    gfx_SetMonospaceFont(FONT_W);
    gfx_SetTextBGColor(C_BG);
    gfx_SetTextTransparentColor(0xEE);     /* unused index: text is opaque */

    cur_color = C_STATUS;
    console_print("TI-84 CLAUDE CLIENT\n");
    console_print("Waiting for ESP32 bridge...\n");
    redraw_input();

    if (usb_Init(handle_usb_event, NULL, srl_GetCDCStandardDescriptors(),
                 USB_DEFAULT_INIT_FLAGS) != USB_SUCCESS) {
        console_print("USB init failed. Any key exits.\n");
        while (!os_GetCSC())
            ;
        usb_Cleanup();
        gfx_End();
        return 1;
    }

    for (;;) {
        uint8_t key;

        usb_HandleEvents();

        if (srl_ready && !announced) {
            cur_color = C_STATUS;
            console_print("Bridge connected.\n");
            announced = true;
        } else if (!srl_ready && announced) {
            cur_color = C_STATUS;
            console_print("Bridge disconnected.\n");
            announced = false;
        }

        if (srl_open_err) {
            char msg[COLS + 1];
            cur_color = C_STATUS;
            sprintf(msg, "Serial open failed (error %d).\n", srl_open_err);
            console_print(msg);
            console_print("USB bridge type not supported?\n");
            srl_open_err = 0;
        }

        /* drain incoming serial data */
        if (srl_ready) {
            uint8_t data[64];
            int n = srl_Read(&srl, data, sizeof data);
            if (n > 0) {
                int i;
                for (i = 0; i < n; i++)
                    process_rx_byte(data[i]);
            }
        }

        /* keyboard */
        key = os_GetCSC();
        if (!key)
            continue;

        if (key == sk_Enter) {
            if (input_len && srl_ready)
                send_prompt();
            else if (input_len && !srl_ready) {
                cur_color = C_STATUS;
                console_print("No bridge - plug in the ESP32.\n");
            }
        } else if (key == sk_Del) {
            if (input_len) {
                input[--input_len] = '\0';
                redraw_input();
            }
        } else if (key == sk_Clear) {
            if (input_len) {
                input_len = 0;
                input[0] = '\0';
                redraw_input();
            } else {
                break;                      /* quit */
            }
        } else if (key == sk_Alpha) {
            alpha_mode = !alpha_mode;
            redraw_input();
        } else if (key < 0x40) {
            char ch = alpha_mode ? ALPHA_MAP[key] : NUM_MAP[key];
            if (ch && input_len < INPUT_MAX) {
                input[input_len++] = ch;
                input[input_len] = '\0';
                redraw_input();
            }
        }
    }

    if (srl_ready)
        srl_Close(&srl);
    usb_Cleanup();
    gfx_End();
    return 0;
}
