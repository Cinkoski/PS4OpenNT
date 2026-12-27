/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * console.c - UEFI console on the UART: Simple Text Output (UTF-8 + VT100/xterm
 * escape sequences), Simple Text Input (VT100/xterm key sequences parsed from
 * a receive ring) and a Serial I/O handle for the same port.
 *
 * Handle layout (matches what LiberNT's bootloader/uefi/serial.c expects):
 *   console: ACPI(PNP0501,0)/Uart(115200,8,N,1)/VenMsg(VT-UTF8)  TextIn+TextOut+DP
 *   serial:  ACPI(PNP0501,0)/Uart(115200,8,N,1)                   SerialIo+DP
 * The UART node on the console path makes UefiSerialIsConsole() true, so FwPrint
 * does not mirror console text to the serial port a second time. The ACPI
 * PNP0501 UID 0 node marks the SerialIo port as COM1, so LiberNT uses it for
 * its debug log instead of banging I/O port 0x3F8 directly.
 */
#include "stub.h"

EFI_SIMPLE_TEXT_INPUT_PROTOCOL g_conin;
EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL g_conout;
EFI_HANDLE g_con_handle;

/* ------------------------------------------------------- device paths ---- */
typedef struct __attribute__((packed)) {
    EFI_DEVICE_PATH h;
    UINT32 HID, UID;
} dp_acpi_t;

typedef struct __attribute__((packed)) {
    EFI_DEVICE_PATH h;
    UINT32 Reserved;
    UINT64 BaudRate;
    UINT8 DataBits, Parity, StopBits;
} dp_uart_t;

typedef struct __attribute__((packed)) {
    EFI_DEVICE_PATH h;
    EFI_GUID Guid;
} dp_vendor_t;

static struct __attribute__((packed)) {
    dp_acpi_t acpi;
    dp_uart_t uart;
    dp_vendor_t term;
    EFI_DEVICE_PATH end;
} con_dp;

static struct __attribute__((packed)) {
    dp_acpi_t acpi;
    dp_uart_t uart;
    EFI_DEVICE_PATH end;
} ser_dp;

#define PNP0501 0x050141D0u     /* EISA_PNP_ID(0x0501) */

static void dp_hdr(EFI_DEVICE_PATH *n, UINT8 type, UINT8 sub, UINT16 len)
{
    n->Type = type;
    n->SubType = sub;
    n->Length[0] = (UINT8)len;
    n->Length[1] = (UINT8)(len >> 8);
}

static void dp_fill_acpi_uart(dp_acpi_t *a, dp_uart_t *u, UINT64 baud)
{
    dp_hdr(&a->h, DP_ACPI, DP_ACPI_HID, sizeof *a);
    a->HID = PNP0501;
    a->UID = 0;
    dp_hdr(&u->h, DP_MESSAGING, DP_MSG_UART, sizeof *u);
    u->Reserved = 0;
    u->BaudRate = baud;
    u->DataBits = 8;
    u->Parity = NoParity;
    u->StopBits = OneStopBit;
}

/* ------------------------------------------------------- receive ring ---- */
#define RX_SIZE 256u            /* power of two */
#define CSI_MAX 16u             /* longest CSI sequence accepted */

static UINT8 rx[RX_SIZE];
static UINT32 rx_head, rx_tail; /* free-running */
static UINT64 pend_tsc;         /* when an incomplete sequence was first seen */
static int skip_lf;             /* last key was '\r': swallow a following '\n' */

/* Drains the UART into the ring. Stops when the ring is full, leaving further
 * bytes in the UART FIFO, so nothing already received is ever overwritten. */
void con_poll(void)
{
    while (rx_tail - rx_head < RX_SIZE) {
        int c = uart_getc();
        if (c < 0)
            break;
        rx[rx_tail++ & (RX_SIZE - 1)] = (UINT8)c;
    }
}

static UINT8 rx_at(UINT32 i)
{
    return rx[(rx_head + i) & (RX_SIZE - 1)];
}

static UINT64 esc_ticks(void)
{
    return (g_tsc_hz ? g_tsc_hz : 1600000000ULL) / 20;     /* 50 ms */
}

static int csi_key(EFI_INPUT_KEY *k, UINT8 final, UINT32 p)
{
    switch (final) {
    case 'A': k->ScanCode = SCAN_UP; return 1;
    case 'B': k->ScanCode = SCAN_DOWN; return 1;
    case 'C': k->ScanCode = SCAN_RIGHT; return 1;
    case 'D': k->ScanCode = SCAN_LEFT; return 1;
    case 'H': k->ScanCode = SCAN_HOME; return 1;
    case 'F': k->ScanCode = SCAN_END; return 1;
    case 'P': case 'Q': case 'R': case 'S':
        k->ScanCode = (UINT16)(SCAN_F1 + (final - 'P'));
        return 1;
    case '~':
        switch (p) {
        case 1: case 7: k->ScanCode = SCAN_HOME; return 1;
        case 2: k->ScanCode = SCAN_INSERT; return 1;
        case 3: k->ScanCode = SCAN_DELETE; return 1;
        case 4: case 8: k->ScanCode = SCAN_END; return 1;
        case 5: k->ScanCode = SCAN_PAGE_UP; return 1;
        case 6: k->ScanCode = SCAN_PAGE_DOWN; return 1;
        case 11: case 12: case 13: case 14: case 15:
            k->ScanCode = (UINT16)(SCAN_F1 + (p - 11));
            return 1;
        case 17: case 18: case 19: case 20: case 21:
            k->ScanCode = (UINT16)(SCAN_F1 + 5 + (p - 17));
            return 1;
        case 23: k->ScanCode = SCAN_F11; return 1;
        case 24: k->ScanCode = SCAN_F12; return 1;
        }
        return 0;
    }
    return 0;
}

/* ESC at rx_at(0); n bytes buffered. Same return convention as parse_one. */
static int parse_esc(EFI_INPUT_KEY *k, UINT32 n)
{
    UINT32 i, p = 0, np = 0;
    UINT8 c;

    if (n < 2)
        return 0;
    c = rx_at(1);
    if (c == 'O') {                         /* SS3: ESC O x */
        if (n < 3)
            return 0;
        c = rx_at(2);
        if (c == 'M') {
            k->UnicodeChar = CHAR_CARRIAGE_RETURN;
            return 3;
        }
        if (c == 'P' || c == 'Q' || c == 'R' || c == 'S' || c == 'A' || c == 'B' || c == 'C' || c == 'D' ||
            c == 'H' || c == 'F')
            return csi_key(k, c, 0) ? 3 : -3;
        return -3;
    }
    if (c != '[') {                         /* ESC ESC, Alt+key, ...: plain Escape */
        k->ScanCode = SCAN_ESC;
        return 1;
    }
    if (n < 3)
        return 0;
    if (rx_at(2) == '[') {                  /* Linux console: ESC [ [ A..E = F1..F5 */
        if (n < 4)
            return 0;
        c = rx_at(3);
        if (c >= 'A' && c <= 'E') {
            k->ScanCode = (UINT16)(SCAN_F1 + (c - 'A'));
            return 4;
        }
        return -4;
    }
    for (i = 2; i < n && i < CSI_MAX; i++) {
        c = rx_at(i);
        if (c >= '0' && c <= '9') {
            if (np == 0 && p < 1000)
                p = p * 10 + (UINT32)(c - '0');
        } else if (c == ';') {
            np++;
        } else if (c >= 0x40 && c <= 0x7E) {
            return csi_key(k, c, p) ? (int)i + 1 : -((int)i + 1);
        } else if (c < 0x20 || c > 0x7E) {
            return -(int)i;                 /* broken sequence: drop it, keep this byte */
        }
    }
    return i >= CSI_MAX ? -(int)i : 0;
}

/* Decodes the key at the ring head (n > 0 bytes buffered).
 * Returns >0 = key length, <0 = drop that many bytes, 0 = incomplete. */
static int parse_one(EFI_INPUT_KEY *k, UINT32 n)
{
    UINT8 c = rx_at(0);
    UINT32 need, cp, i;

    k->ScanCode = SCAN_NULL;
    k->UnicodeChar = 0;
    if (c == 0x1B)
        return parse_esc(k, n);
    if (c == 0)
        return -1;
    if (c == '\n' && skip_lf)
        return -1;
    if (c == '\r' || c == '\n') {
        k->UnicodeChar = CHAR_CARRIAGE_RETURN;
        return 1;
    }
    if (c == 0x7F || c == 0x08) {
        k->UnicodeChar = CHAR_BACKSPACE;
        return 1;
    }
    if (c < 0x80) {
        k->UnicodeChar = c;
        return 1;
    }
    /* UTF-8 */
    if (c >= 0xC2 && c <= 0xDF)
        need = 1, cp = c & 0x1F;
    else if (c >= 0xE0 && c <= 0xEF)
        need = 2, cp = c & 0x0F;
    else if (c >= 0xF0 && c <= 0xF4)
        need = 3, cp = c & 0x07;
    else
        return -1;
    for (i = 1; i <= need; i++) {
        if (i >= n)
            return 0;
        c = rx_at(i);
        if ((c & 0xC0) != 0x80)
            return -(int)i;
        cp = cp << 6 | (c & 0x3F);
    }
    if (cp > 0xFFFF || (cp >= 0xD800 && cp <= 0xDFFF) || (need == 2 && cp < 0x800))
        cp = '?';                           /* not representable in UCS-2 */
    k->UnicodeChar = (CHAR16)cp;
    return (int)need + 1;
}

/* Finds the next complete key without consuming it. Garbage is discarded and
 * an incomplete sequence turns into Escape (or is dropped) after 50 ms. */
static UINT32 peek_key(EFI_INPUT_KEY *k)
{
    for (;;) {
        UINT32 n = rx_tail - rx_head;
        int r;
        UINT64 now;

        if (!n) {
            pend_tsc = 0;
            return 0;
        }
        r = parse_one(k, n);
        if (r > 0) {
            pend_tsc = 0;
            return (UINT32)r;
        }
        if (r < 0) {
            rx_head += (UINT32)-r;
            skip_lf = 0;
            pend_tsc = 0;
            continue;
        }
        now = rdtsc();
        if (!pend_tsc) {
            pend_tsc = now ? now : 1;
            return 0;
        }
        if (now - pend_tsc < esc_ticks())
            return 0;
        if (rx_at(0) == 0x1B) {
            /* pend_tsc stays expired, so a later peek reports the same key. */
            k->ScanCode = SCAN_ESC;
            k->UnicodeChar = 0;
            return 1;
        }
        pend_tsc = 0;
        rx_head++;                          /* truncated UTF-8 lead byte */
        skip_lf = 0;
    }
}

static EFI_STATUS EFIAPI ci_reset(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, BOOLEAN Ext)
{
    UINT32 i;

    (void)This;
    (void)Ext;
    con_poll();
    for (i = 0; i < 4096 && uart_getc() >= 0; i++)
        ;
    rx_head = rx_tail;
    pend_tsc = 0;
    skip_lf = 0;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI ci_read_key(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, EFI_INPUT_KEY *Key)
{
    UINT32 len;

    (void)This;
    if (!Key)
        return EFI_INVALID_PARAMETER;
    con_poll();
    len = peek_key(Key);
    if (!len)
        return EFI_NOT_READY;
    skip_lf = rx_at(0) == '\r';
    rx_head += len;
    pend_tsc = 0;
    DBG2("ConIn: key scan %u char 0x%x\n", Key->ScanCode, Key->UnicodeChar);
    return EFI_SUCCESS;
}

static void EFIAPI ci_wait_notify(EFI_EVENT Event, void *Context)
{
    EFI_INPUT_KEY k;

    (void)Context;
    con_poll();
    if (peek_key(&k))
        efi_signal_event(Event);
}

/* -------------------------------------------------------- text output ---- */
static SIMPLE_TEXT_OUTPUT_MODE con_mode;
static int attr_sent;           /* con_mode.Attribute has been sent to the terminal */
static int cursor_known;        /* the terminal cursor is at CursorColumn/CursorRow */

static void put_str(const char *s)
{
    while (*s)
        uart_putc((UINT8)*s++);
}

static void put_dec(UINT32 v)
{
    char b[12];
    int n = 0;

    do
        b[n++] = (char)('0' + v % 10);
    while ((v /= 10));
    while (n)
        uart_putc((UINT8)b[--n]);
}

static void put_utf8(UINT32 c)
{
    if (c < 0x80) {
        uart_putc((UINT8)c);
    } else if (c < 0x800) {
        uart_putc((UINT8)(0xC0 | c >> 6));
        uart_putc((UINT8)(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        uart_putc((UINT8)(0xE0 | c >> 12));
        uart_putc((UINT8)(0x80 | ((c >> 6) & 0x3F)));
        uart_putc((UINT8)(0x80 | (c & 0x3F)));
    } else {
        uart_putc((UINT8)(0xF0 | c >> 18));
        uart_putc((UINT8)(0x80 | ((c >> 12) & 0x3F)));
        uart_putc((UINT8)(0x80 | ((c >> 6) & 0x3F)));
        uart_putc((UINT8)(0x80 | (c & 0x3F)));
    }
}

/* ASCII stand-in for a code point, 0 if there is none. */
static char ascii_of(UINT32 c)
{
    if (c >= 0x20 && c < 0x7F)
        return (char)c;
    if (c == 0xA0)
        return ' ';
    if (c >= 0x2500 && c <= 0x257F) {       /* box drawing */
        switch (c) {
        case 0x2500: case 0x2501: case 0x2504: case 0x2505: case 0x2508: case 0x2509:
        case 0x254C: case 0x254D: case 0x2550: case 0x2574: case 0x2576: case 0x2578:
        case 0x257A: case 0x257C: case 0x257E:
            return '-';
        case 0x2502: case 0x2503: case 0x2506: case 0x2507: case 0x250A: case 0x250B:
        case 0x254E: case 0x254F: case 0x2551: case 0x2575: case 0x2577: case 0x2579:
        case 0x257B: case 0x257D: case 0x257F:
            return '|';
        }
        return '+';
    }
    if (c >= 0x2580 && c <= 0x25A1)        /* block elements, shades, squares */
        return '#';
    switch (c) {
    case 0x2190: case 0x25C0: case 0x25C2: case 0x25C4: return '<';
    case 0x2191: case 0x25B2: case 0x25B4: return '^';
    case 0x2192: case 0x25B6: case 0x25B8: case 0x25BA: return '>';
    case 0x2193: case 0x25BC: case 0x25BE: return 'v';
    case 0x2194: return '-';
    case 0x2195: return '|';
    case 0x2022: case 0x25CF: return '*';
    case 0x2013: case 0x2014: return '-';
    case 0x2018: case 0x2019: return '\'';
    case 0x201C: case 0x201D: return '"';
    }
    return 0;
}

static UINT32 mode_rows(INT32 mode)
{
    return mode == 1 ? 50 : 25;
}

#define COLS 80

/* Next code point of a UTF-16 string; lone surrogates become U+FFFD. */
static UINT32 next_cp(const CHAR16 **sp)
{
    const CHAR16 *s = *sp;
    UINT32 c = *s++;

    if (c >= 0xD800 && c <= 0xDBFF && *s >= 0xDC00 && *s <= 0xDFFF)
        c = 0x10000 + ((c - 0xD800) << 10) + (*s++ - 0xDC00u);
    else if (c >= 0xD800 && c <= 0xDFFF)
        c = 0xFFFD;
    *sp = s;
    return c;
}

static EFI_STATUS EFIAPI co_output_string(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, CHAR16 *String)
{
    const CHAR16 *s = String;
    UINT32 rows = mode_rows(con_mode.Mode);

    (void)This;
    if (!String)
        return EFI_INVALID_PARAMETER;
    while (*s) {
        UINT32 c = next_cp(&s);

        switch (c) {
        case '\r':
            uart_putc('\r');
            con_mode.CursorColumn = 0;
            continue;
        case '\n':
            uart_putc('\n');
            if ((UINT32)con_mode.CursorRow + 1 < rows)
                con_mode.CursorRow++;
            continue;
        case CHAR_BACKSPACE:
            if (con_mode.CursorColumn > 0) {
                uart_putc('\b');
                con_mode.CursorColumn--;
            }
            continue;
        }
        if (c < 0x20 || (c >= 0x7F && c < 0xA0))
            continue;                       /* other control characters are not displayable */
        if (g_ascii) {
            char a = ascii_of(c);
            uart_putc((UINT8)(a ? a : '?'));
        } else {
            put_utf8(c);
        }
        if (++con_mode.CursorColumn >= COLS) {
            /* The terminal is now in its pending-wrap state; resync on the next move. */
            con_mode.CursorColumn = 0;
            if ((UINT32)con_mode.CursorRow + 1 < rows)
                con_mode.CursorRow++;
            cursor_known = 0;
        }
    }
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI co_test_string(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, CHAR16 *String)
{
    const CHAR16 *s = String;

    (void)This;
    if (!String)
        return EFI_INVALID_PARAMETER;
    while (*s) {
        UINT32 c = next_cp(&s);
        if (c == 0xFFFD && s[-1] >= 0xD800 && s[-1] <= 0xDFFF)
            return EFI_UNSUPPORTED;
        if (g_ascii && c >= 0x20 && !ascii_of(c))
            return EFI_UNSUPPORTED;
    }
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI co_query_mode(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Mode, UINTN *Cols, UINTN *Rows)
{
    (void)This;
    if (Mode >= (UINTN)con_mode.MaxMode)
        return EFI_UNSUPPORTED;
    if (!Cols || !Rows)
        return EFI_INVALID_PARAMETER;
    *Cols = COLS;
    *Rows = mode_rows((INT32)Mode);
    return EFI_SUCCESS;
}

static void send_attr(void)
{
    static const UINT8 ansi[8] = {0, 4, 2, 6, 1, 5, 3, 7};     /* EFI (BGR order) -> ANSI (RGB order) */
    UINT32 a = (UINT32)con_mode.Attribute;

    put_str("\x1b[0;");
    put_dec((a & 8 ? 90 : 30) + ansi[a & 7]);
    uart_putc(';');
    put_dec(40 + ansi[(a >> 4) & 7]);
    uart_putc('m');
    attr_sent = 1;
}

static EFI_STATUS EFIAPI co_set_attribute(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Attribute)
{
    (void)This;
    if (Attribute & ~(UINTN)0x7F)
        return EFI_UNSUPPORTED;
    if (attr_sent && (UINTN)con_mode.Attribute == Attribute)
        return EFI_SUCCESS;
    con_mode.Attribute = (INT32)Attribute;
    send_attr();
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI co_clear_screen(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This)
{
    (void)This;
    put_str("\x1b[2J\x1b[H");
    con_mode.CursorColumn = 0;
    con_mode.CursorRow = 0;
    cursor_known = 1;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI co_set_cursor(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Col, UINTN Row)
{
    (void)This;
    if (Col >= COLS || Row >= mode_rows(con_mode.Mode))
        return EFI_UNSUPPORTED;
    /* bmui positions every character; skip the sequence when it is a no-op. */
    if (cursor_known && (UINTN)con_mode.CursorColumn == Col && (UINTN)con_mode.CursorRow == Row)
        return EFI_SUCCESS;
    put_str("\x1b[");
    put_dec((UINT32)Row + 1);
    uart_putc(';');
    put_dec((UINT32)Col + 1);
    uart_putc('H');
    con_mode.CursorColumn = (INT32)Col;
    con_mode.CursorRow = (INT32)Row;
    cursor_known = 1;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI co_enable_cursor(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, BOOLEAN Visible)
{
    (void)This;
    put_str(Visible ? "\x1b[?25h" : "\x1b[?25l");
    con_mode.CursorVisible = Visible ? TRUE : FALSE;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI co_set_mode(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Mode)
{
    if (Mode >= (UINTN)con_mode.MaxMode)
        return EFI_UNSUPPORTED;
    con_mode.Mode = (INT32)Mode;
    return co_clear_screen(This);
}

static EFI_STATUS EFIAPI co_reset(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, BOOLEAN Ext)
{
    (void)Ext;
    con_mode.Attribute = 0x07;              /* EFI_LIGHTGRAY on EFI_BLACK */
    send_attr();
    co_enable_cursor(This, TRUE);
    return co_set_mode(This, 0);
}

/* ---------------------------------------------------------- Serial I/O ---- */
#define SER_SETTABLE (EFI_SERIAL_DATA_TERMINAL_READY | EFI_SERIAL_REQUEST_TO_SEND | \
                      EFI_SERIAL_HARDWARE_LOOPBACK_ENABLE | EFI_SERIAL_SOFTWARE_LOOPBACK_ENABLE | \
                      EFI_SERIAL_HARDWARE_FLOW_CONTROL_ENABLE)
#define SER_DEFAULT_BAUD    115200
#define SER_DEFAULT_TIMEOUT 1000000     /* us per character */
#define SER_DEFAULT_FIFO    16

static EFI_SERIAL_IO_PROTOCOL ser;
static EFI_SERIAL_IO_MODE ser_mode;
static EFI_HANDLE ser_handle;
static UINT32 ser_control;

static EFI_STATUS EFIAPI ser_set_attributes(EFI_SERIAL_IO_PROTOCOL *This, UINT64 Baud, UINT32 Fifo, UINT32 Timeout,
                                            UINT32 Parity, UINT8 DataBits, UINT32 StopBits)
{
    (void)This;
    if (!Baud)
        Baud = SER_DEFAULT_BAUD;
    if (!Fifo)
        Fifo = SER_DEFAULT_FIFO;
    if (!Timeout)
        Timeout = SER_DEFAULT_TIMEOUT;
    if (Baud > 115200 || 115200 % Baud || Fifo > 64 || Timeout > 100000000 ||
        (Parity != DefaultParity && Parity != NoParity) || (DataBits && DataBits != 8) ||
        (StopBits != DefaultStopBits && StopBits != OneStopBit))
        return EFI_INVALID_PARAMETER;
    uart_set_baud(Baud);
    ser_mode.BaudRate = Baud;
    ser_mode.ReceiveFifoDepth = Fifo;
    ser_mode.Timeout = Timeout;
    ser_dp.uart.BaudRate = Baud;
    con_dp.uart.BaudRate = Baud;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI ser_reset(EFI_SERIAL_IO_PROTOCOL *This)
{
    (void)This;
    uart_init();
    uart_set_baud(ser_mode.BaudRate);
    ser_control = EFI_SERIAL_DATA_TERMINAL_READY | EFI_SERIAL_REQUEST_TO_SEND;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI ser_set_control(EFI_SERIAL_IO_PROTOCOL *This, UINT32 Control)
{
    (void)This;
    if (Control & ~(UINT32)SER_SETTABLE)
        return EFI_UNSUPPORTED;
    ser_control = Control;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI ser_get_control(EFI_SERIAL_IO_PROTOCOL *This, UINT32 *Control)
{
    UINT32 c = ser_control | EFI_SERIAL_CLEAR_TO_SEND | EFI_SERIAL_DATA_SET_READY | EFI_SERIAL_CARRIER_DETECT;

    (void)This;
    if (!Control)
        return EFI_INVALID_PARAMETER;
    con_poll();
    if (rx_head == rx_tail)
        c |= EFI_SERIAL_INPUT_BUFFER_EMPTY;
    if (uart_tx_empty())
        c |= EFI_SERIAL_OUTPUT_BUFFER_EMPTY;
    *Control = c;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI ser_write(EFI_SERIAL_IO_PROTOCOL *This, UINTN *Size, void *Buffer)
{
    const UINT8 *p = Buffer;
    UINTN i;

    (void)This;
    if (!Size || (*Size && !Buffer))
        return EFI_INVALID_PARAMETER;
    for (i = 0; i < *Size; i++)
        uart_putc(p[i]);
    if (*Size)
        cursor_known = 0;               /* raw bytes may have moved the terminal cursor */
    return EFI_SUCCESS;
}

/* Reads raw bytes (shared with ConIn: bytes read here are not seen as keys). */
static EFI_STATUS EFIAPI ser_read(EFI_SERIAL_IO_PROTOCOL *This, UINTN *Size, void *Buffer)
{
    UINT8 *p = Buffer;
    UINTN got = 0;
    UINT64 timeout = tsc_us(ser_mode.Timeout);

    (void)This;
    if (!Size || (*Size && !Buffer))
        return EFI_INVALID_PARAMETER;
    while (got < *Size) {
        UINT64 t0 = rdtsc();

        con_poll();
        while (rx_head == rx_tail && rdtsc() - t0 < timeout) {
            cpu_relax();
            con_poll();
        }
        if (rx_head == rx_tail)
            break;
        p[got++] = rx[rx_head++ & (RX_SIZE - 1)];
        pend_tsc = 0;
        skip_lf = 0;
    }
    if (got < *Size) {
        *Size = got;
        return EFI_TIMEOUT;
    }
    return EFI_SUCCESS;
}

/* ---------------------------------------------------------------- init ---- */
void con_init(void)
{
    static const EFI_GUID vt_utf8 = GUID_VT_UTF8;
    EFI_STATUS st;

    rx_head = rx_tail = 0;
    pend_tsc = 0;
    skip_lf = 0;
    attr_sent = 0;
    cursor_known = 0;

    memset(&con_mode, 0, sizeof con_mode);
    con_mode.MaxMode = 2;                   /* 0: 80x25, 1: 80x50 */
    con_mode.Attribute = 0x07;
    con_mode.CursorVisible = TRUE;

    g_conout.Reset = co_reset;
    g_conout.OutputString = co_output_string;
    g_conout.TestString = co_test_string;
    g_conout.QueryMode = co_query_mode;
    g_conout.SetMode = co_set_mode;
    g_conout.SetAttribute = co_set_attribute;
    g_conout.ClearScreen = co_clear_screen;
    g_conout.SetCursorPosition = co_set_cursor;
    g_conout.EnableCursor = co_enable_cursor;
    g_conout.Mode = &con_mode;

    g_conin.Reset = ci_reset;
    g_conin.ReadKeyStroke = ci_read_key;
    g_conin.WaitForKey = NULL;
    st = efi_create_event(EVT_NOTIFY_WAIT, TPL_NOTIFY, ci_wait_notify, NULL, &g_conin.WaitForKey);
    if (EFI_ERROR(st))
        kprintf("ERROR: con: WaitForKey event: %s\n", st_str(st));

    dp_fill_acpi_uart(&con_dp.acpi, &con_dp.uart, SER_DEFAULT_BAUD);
    dp_hdr(&con_dp.term.h, DP_MESSAGING, 10 /* vendor */, sizeof con_dp.term);
    memcpy(&con_dp.term.Guid, &vt_utf8, sizeof vt_utf8);
    dp_hdr(&con_dp.end, DP_END, DP_END_ENTIRE, sizeof con_dp.end);

    dp_fill_acpi_uart(&ser_dp.acpi, &ser_dp.uart, SER_DEFAULT_BAUD);
    dp_hdr(&ser_dp.end, DP_END, DP_END_ENTIRE, sizeof ser_dp.end);

    memset(&ser_mode, 0, sizeof ser_mode);
    ser_mode.ControlMask = SER_SETTABLE | EFI_SERIAL_CLEAR_TO_SEND | EFI_SERIAL_DATA_SET_READY |
                           EFI_SERIAL_CARRIER_DETECT | EFI_SERIAL_INPUT_BUFFER_EMPTY | EFI_SERIAL_OUTPUT_BUFFER_EMPTY;
    ser_mode.Timeout = SER_DEFAULT_TIMEOUT;
    ser_mode.BaudRate = SER_DEFAULT_BAUD;
    ser_mode.ReceiveFifoDepth = SER_DEFAULT_FIFO;
    ser_mode.DataBits = 8;
    ser_mode.Parity = NoParity;
    ser_mode.StopBits = OneStopBit;
    ser_control = EFI_SERIAL_DATA_TERMINAL_READY | EFI_SERIAL_REQUEST_TO_SEND;

    ser.Revision = EFI_SERIAL_IO_PROTOCOL_REVISION;
    ser.Reset = ser_reset;
    ser.SetAttributes = ser_set_attributes;
    ser.SetControl = ser_set_control;
    ser.GetControl = ser_get_control;
    ser.Write = ser_write;
    ser.Read = ser_read;
    ser.Mode = &ser_mode;

    g_con_handle = NULL;
    st = efi_install_protocol(&g_con_handle, (EFI_GUID *)&gTextInGuid, 0, &g_conin);
    if (!EFI_ERROR(st))
        st = efi_install_protocol(&g_con_handle, (EFI_GUID *)&gTextOutGuid, 0, &g_conout);
    if (!EFI_ERROR(st))
        st = efi_install_protocol(&g_con_handle, (EFI_GUID *)&gDevicePathGuid, 0, &con_dp);
    if (EFI_ERROR(st))
        kprintf("ERROR: con: console handle: %s\n", st_str(st));

    ser_handle = NULL;
    st = efi_install_protocol(&ser_handle, (EFI_GUID *)&gSerialIoGuid, 0, &ser);
    if (!EFI_ERROR(st))
        st = efi_install_protocol(&ser_handle, (EFI_GUID *)&gDevicePathGuid, 0, &ser_dp);
    if (EFI_ERROR(st))
        kprintf("ERROR: con: serial handle: %s\n", st_str(st));

    g_st.ConsoleInHandle = g_con_handle;
    g_st.ConIn = &g_conin;
    g_st.ConsoleOutHandle = g_con_handle;
    g_st.ConOut = &g_conout;
    g_st.StandardErrorHandle = g_con_handle;
    g_st.StdErr = &g_conout;
    table_crc(&g_st.Hdr, sizeof g_st);
    DBG("con: console handle %p, serial handle %p\n", g_con_handle, ser_handle);
}
