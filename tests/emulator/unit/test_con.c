/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: console.c
/*
 * test_con.c - UART console (console.c): Simple Text Output bytes, Simple Text
 * Input key decoding, WaitForKey, the console/SerialIo handles and Serial I/O.
 */
#include "shim.h"

static EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *co;
static EFI_SIMPLE_TEXT_INPUT_PROTOCOL *ci;

static void show(const char *what, const char *p, UINTN n)
{
    fprintf(stderr, "  %s: \"", what);
    for (UINTN i = 0; i < n; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c >= 0x20 && c < 0x7F && c != '\\')
            fputc(c, stderr);
        else
            fprintf(stderr, "\\x%02x", c);
    }
    fprintf(stderr, "\"\n");
}

static void check_out(const char *exp, UINTN n, int line)
{
    unit_checks++;
    if (unit_out_len != n || memcmp(unit_out, exp, n)) {
        unit_failures++;
        fprintf(stderr, "%s:%d: console output mismatch\n", __FILE__, line);
        show("expected", exp, n);
        show("got     ", unit_out, unit_out_len);
    }
}
#define CHECK_OUT(s) check_out(s, sizeof(s) - 1, __LINE__)

/* Runs OutputString on a fresh output buffer. */
static void out(const CHAR16 *s)
{
    unit_out_reset();
    CHECK_ST(co->OutputString(co, (CHAR16 *)s), EFI_SUCCESS);
}

static void push(const char *s)
{
    unit_in_push(s, strlen(s));
}

static void check_key(UINT16 scan, CHAR16 ch, int line)
{
    EFI_INPUT_KEY k = {0xFFFF, 0xFFFF};
    EFI_STATUS st = ci->ReadKeyStroke(ci, &k);

    unit_checks++;
    if (st != EFI_SUCCESS || k.ScanCode != scan || k.UnicodeChar != ch) {
        unit_failures++;
        fprintf(stderr, "%s:%d: key: %s scan 0x%x char 0x%x, expected scan 0x%x char 0x%x\n", __FILE__, line,
                st_str(st), k.ScanCode, k.UnicodeChar, scan, ch);
    }
}
#define KEY(scan, ch) check_key(scan, ch, __LINE__)
#define NO_KEY() do { EFI_INPUT_KEY _k; CHECK_ST(ci->ReadKeyStroke(ci, &_k), EFI_NOT_READY); } while (0)

/* Feeds one complete sequence and expects exactly one key from it. */
static void seq(const char *in, UINT16 scan, CHAR16 ch, int line)
{
    push(in);
    check_key(scan, ch, line);
    EFI_INPUT_KEY k;
    EFI_STATUS st = ci->ReadKeyStroke(ci, &k);
    unit_checks++;
    if (st != EFI_NOT_READY) {
        unit_failures++;
        fprintf(stderr, "%s:%d: leftover key after sequence: scan 0x%x char 0x%x\n", __FILE__, line, k.ScanCode,
                k.UnicodeChar);
    }
}
#define SEQ(in, scan, ch) seq(in, scan, ch, __LINE__)

static void sleep_ms(unsigned ms)
{
    UINT64 t0 = rdtsc();
    while (rdtsc() - t0 < g_tsc_hz / 1000 * ms)
        ;
}

/* ------------------------------------------------------------ output ---- */
static void test_output(void)
{
    g_ascii = 0;
    out(u"Hello\r\n");
    CHECK_OUT("Hello\r\n");
    out(u"a\nb");
    CHECK_OUT("a\nb");                      /* no CR is added */
    out(u"\u00e9\u20ac");
    CHECK_OUT("\xc3\xa9\xe2\x82\xac");
    out(u"\xd83d\xde00!");                  /* U+1F600 as a surrogate pair */
    CHECK_OUT("\xf0\x9f\x98\x80!");
    out(u"\xd800" u"A\xdc00");              /* lone surrogates */
    CHECK_OUT("\xef\xbf\xbd" "A\xef\xbf\xbd");
    out(u"x\x01\x1b\ty");                   /* other controls are dropped */
    CHECK_OUT("xy");
    out(u"\u2554\u2550\u2557");
    CHECK_OUT("\xe2\x95\x94\xe2\x95\x90\xe2\x95\x97");
    out(u"");
    CHECK_OUT("");
    CHECK_ST(co->OutputString(co, NULL), EFI_INVALID_PARAMETER);

    g_ascii = 1;
    out(u"\u2554\u2550\u2557\u2551\u255a\u255d\u2500\u2502\u253c\u251c\u2588\u2591\u2593");
    CHECK_OUT("+-+|++-|++###");
    out(u"\u2191\u2193\u2190\u2192\u25b2\u25bc\u25c4\u25ba\u2022\u00a0\u00e9\u4e2d\xd83d\xde00\xd800z");
    CHECK_OUT("^v<>^v<>* ????z");
    out(u"plain ASCII ~\r\n");
    CHECK_OUT("plain ASCII ~\r\n");

    CHECK_ST(co->TestString(co, u"abc\r\n"), EFI_SUCCESS);
    CHECK_ST(co->TestString(co, u"\u2550\u2588"), EFI_SUCCESS);
    CHECK_ST(co->TestString(co, u"\u00e9"), EFI_UNSUPPORTED);
    g_ascii = 0;
    CHECK_ST(co->TestString(co, u"\u00e9\u4e2d\xd83d\xde00"), EFI_SUCCESS);
    CHECK_ST(co->TestString(co, u"a\xdc00"), EFI_UNSUPPORTED);
    CHECK_ST(co->TestString(co, NULL), EFI_INVALID_PARAMETER);
}

static void test_screen(void)
{
    UINTN c = 0, r = 0;

    /* Mode */
    CHECK_EQ(co->Mode->MaxMode, 2);
    CHECK_ST(co->QueryMode(co, 0, &c, &r), EFI_SUCCESS);
    CHECK_EQ(c, 80);
    CHECK_EQ(r, 25);
    CHECK_ST(co->QueryMode(co, 1, &c, &r), EFI_SUCCESS);
    CHECK_EQ(c, 80);
    CHECK_EQ(r, 50);
    CHECK_ST(co->QueryMode(co, 2, &c, &r), EFI_UNSUPPORTED);
    CHECK_ST(co->QueryMode(co, 0, NULL, &r), EFI_INVALID_PARAMETER);

    /* ClearScreen / SetCursorPosition / cursor tracking */
    unit_out_reset();
    CHECK_ST(co->ClearScreen(co), EFI_SUCCESS);
    CHECK_OUT("\x1b[2J\x1b[H");
    CHECK_EQ(co->Mode->CursorColumn, 0);
    CHECK_EQ(co->Mode->CursorRow, 0);
    out(u"abc");
    CHECK_EQ(co->Mode->CursorColumn, 3);
    out(u"\b");
    CHECK_OUT("\b");
    CHECK_EQ(co->Mode->CursorColumn, 2);
    unit_out_reset();
    CHECK_ST(co->SetCursorPosition(co, 10, 5), EFI_SUCCESS);
    CHECK_OUT("\x1b[6;11H");
    CHECK_EQ(co->Mode->CursorColumn, 10);
    CHECK_EQ(co->Mode->CursorRow, 5);
    unit_out_reset();
    CHECK_ST(co->SetCursorPosition(co, 10, 5), EFI_SUCCESS);
    CHECK_OUT("");                          /* already there */
    out(u"x");
    unit_out_reset();
    CHECK_ST(co->SetCursorPosition(co, 11, 5), EFI_SUCCESS);
    CHECK_OUT("");                          /* text output moved it there */
    CHECK_ST(co->SetCursorPosition(co, 0, 0), EFI_SUCCESS);
    unit_out_reset();
    CHECK_ST(co->SetCursorPosition(co, 80, 0), EFI_UNSUPPORTED);
    CHECK_ST(co->SetCursorPosition(co, 0, 25), EFI_UNSUPPORTED);
    CHECK_OUT("");
    CHECK_EQ(co->Mode->CursorColumn, 0);
    CHECK_ST(co->SetCursorPosition(co, 79, 24), EFI_SUCCESS);
    CHECK_OUT("\x1b[25;80H");
    out(u"\r\n");
    CHECK_EQ(co->Mode->CursorColumn, 0);
    CHECK_EQ(co->Mode->CursorRow, 24);      /* scrolled: stays on the last row */

    /* Line wrap leaves the terminal cursor unknown: the next move is always sent. */
    CHECK_ST(co->SetCursorPosition(co, 0, 3), EFI_SUCCESS);
    CHAR16 line[81];
    for (int i = 0; i < 80; i++)
        line[i] = u'x';
    line[80] = 0;
    out(line);
    CHECK_EQ(co->Mode->CursorColumn, 0);
    CHECK_EQ(co->Mode->CursorRow, 4);
    unit_out_reset();
    CHECK_ST(co->SetCursorPosition(co, 0, 4), EFI_SUCCESS);
    CHECK_OUT("\x1b[5;1H");

    /* SetMode */
    unit_out_reset();
    CHECK_ST(co->SetMode(co, 1), EFI_SUCCESS);
    CHECK_OUT("\x1b[2J\x1b[H");
    CHECK_EQ(co->Mode->Mode, 1);
    CHECK_ST(co->SetCursorPosition(co, 0, 49), EFI_SUCCESS);
    CHECK_ST(co->SetMode(co, 2), EFI_UNSUPPORTED);
    CHECK_EQ(co->Mode->Mode, 1);
    CHECK_ST(co->SetMode(co, 0), EFI_SUCCESS);
    CHECK_ST(co->SetCursorPosition(co, 0, 49), EFI_UNSUPPORTED);

    /* SetAttribute: EFI colours are BGR, ANSI ones RGB */
    unit_out_reset();
    CHECK_ST(co->SetAttribute(co, 0x1F), EFI_SUCCESS);      /* white on blue */
    CHECK_OUT("\x1b[0;97;44m");
    CHECK_EQ(co->Mode->Attribute, 0x1F);
    unit_out_reset();
    CHECK_ST(co->SetAttribute(co, 0x1F), EFI_SUCCESS);
    CHECK_OUT("");                          /* unchanged */
    unit_out_reset();
    CHECK_ST(co->SetAttribute(co, 0x0E), EFI_SUCCESS);      /* yellow on black */
    CHECK_OUT("\x1b[0;93;40m");
    unit_out_reset();
    CHECK_ST(co->SetAttribute(co, 0x41), EFI_SUCCESS);      /* blue on red */
    CHECK_OUT("\x1b[0;34;41m");
    unit_out_reset();
    CHECK_ST(co->SetAttribute(co, 0x72), EFI_SUCCESS);      /* green on light gray */
    CHECK_OUT("\x1b[0;32;47m");
    unit_out_reset();
    CHECK_ST(co->SetAttribute(co, 0x07), EFI_SUCCESS);
    CHECK_OUT("\x1b[0;37;40m");
    unit_out_reset();
    CHECK_ST(co->SetAttribute(co, 0x80), EFI_UNSUPPORTED);
    CHECK_ST(co->SetAttribute(co, 0x100), EFI_UNSUPPORTED);
    CHECK_OUT("");
    CHECK_EQ(co->Mode->Attribute, 0x07);

    /* EnableCursor */
    unit_out_reset();
    CHECK_ST(co->EnableCursor(co, FALSE), EFI_SUCCESS);
    CHECK_OUT("\x1b[?25l");
    CHECK_EQ(co->Mode->CursorVisible, 0);
    unit_out_reset();
    CHECK_ST(co->EnableCursor(co, TRUE), EFI_SUCCESS);
    CHECK_OUT("\x1b[?25h");
    CHECK_EQ(co->Mode->CursorVisible, 1);

    /* Reset */
    CHECK_ST(co->SetAttribute(co, 0x1F), EFI_SUCCESS);
    CHECK_ST(co->SetMode(co, 1), EFI_SUCCESS);
    unit_out_reset();
    CHECK_ST(co->Reset(co, FALSE), EFI_SUCCESS);
    CHECK_OUT("\x1b[0;37;40m\x1b[?25h\x1b[2J\x1b[H");
    CHECK_EQ(co->Mode->Mode, 0);
    CHECK_EQ(co->Mode->Attribute, 0x07);
}

/* ------------------------------------------------------------- input ---- */
static void test_keys(void)
{
    EFI_INPUT_KEY k;

    CHECK_ST(ci->ReadKeyStroke(ci, NULL), EFI_INVALID_PARAMETER);
    NO_KEY();

    /* plain characters */
    SEQ("a", 0, 'a');
    SEQ("Z", 0, 'Z');
    SEQ(" ", 0, ' ');
    SEQ("\t", 0, CHAR_TAB);
    SEQ("\n", 0, CHAR_CARRIAGE_RETURN);
    push("\n\n");
    KEY(0, CHAR_CARRIAGE_RETURN);
    KEY(0, CHAR_CARRIAGE_RETURN);
    NO_KEY();
    SEQ("\r\n", 0, CHAR_CARRIAGE_RETURN);   /* CRLF is one Enter */
    push("\r\r");
    KEY(0, CHAR_CARRIAGE_RETURN);
    KEY(0, CHAR_CARRIAGE_RETURN);
    NO_KEY();
    push("\nq");                            /* LF arriving later still belongs to the CR */
    KEY(0, 'q');
    NO_KEY();
    SEQ("\r", 0, CHAR_CARRIAGE_RETURN);
    SEQ("\x7f", 0, CHAR_BACKSPACE);
    SEQ("\x08", 0, CHAR_BACKSPACE);
    SEQ(" \0", 0, ' ');
    unit_in_push("\0b", 2);                 /* NUL bytes are ignored */
    KEY(0, 'b');
    NO_KEY();

    /* UTF-8 */
    SEQ("\xc3\xa9", 0, 0xE9);
    SEQ("\xe2\x82\xac", 0, 0x20AC);
    SEQ("\xf0\x9f\x98\x80", 0, '?');        /* outside the BMP */
    SEQ("\xff" "c", 0, 'c');                /* invalid byte dropped */
    SEQ("\xc3" "A", 0, 'A');                /* broken sequence dropped, next byte kept */
    push("\xe2\x82");                       /* split across two reads */
    NO_KEY();
    push("\xac");
    KEY(0, 0x20AC);
    NO_KEY();

    /* CSI cursor keys and xterm/VT220 forms */
    SEQ("\x1b[A", SCAN_UP, 0);
    SEQ("\x1b[B", SCAN_DOWN, 0);
    SEQ("\x1b[C", SCAN_RIGHT, 0);
    SEQ("\x1b[D", SCAN_LEFT, 0);
    SEQ("\x1b[H", SCAN_HOME, 0);
    SEQ("\x1b[F", SCAN_END, 0);
    SEQ("\x1b[1;5A", SCAN_UP, 0);           /* modifiers ignored */
    SEQ("\x1b[1;2D", SCAN_LEFT, 0);
    SEQ("\x1b[P", SCAN_F1, 0);
    SEQ("\x1b[S", SCAN_F1 + 3, 0);
    SEQ("\x1bOA", SCAN_UP, 0);
    SEQ("\x1bOB", SCAN_DOWN, 0);
    SEQ("\x1bOC", SCAN_RIGHT, 0);
    SEQ("\x1bOD", SCAN_LEFT, 0);
    SEQ("\x1bOH", SCAN_HOME, 0);
    SEQ("\x1bOF", SCAN_END, 0);
    SEQ("\x1bOP", SCAN_F1, 0);
    SEQ("\x1bOQ", SCAN_F1 + 1, 0);
    SEQ("\x1bOR", SCAN_F1 + 2, 0);
    SEQ("\x1bOS", SCAN_F1 + 3, 0);
    SEQ("\x1bOM", 0, CHAR_CARRIAGE_RETURN); /* keypad Enter */
    SEQ("\x1b[1~", SCAN_HOME, 0);
    SEQ("\x1b[2~", SCAN_INSERT, 0);
    SEQ("\x1b[3~", SCAN_DELETE, 0);
    SEQ("\x1b[4~", SCAN_END, 0);
    SEQ("\x1b[5~", SCAN_PAGE_UP, 0);
    SEQ("\x1b[6~", SCAN_PAGE_DOWN, 0);
    SEQ("\x1b[7~", SCAN_HOME, 0);
    SEQ("\x1b[8~", SCAN_END, 0);
    SEQ("\x1b[3;5~", SCAN_DELETE, 0);
    static const char *fkeys[12] = {"11", "12", "13", "14", "15", "17", "18", "19", "20", "21", "23", "24"};
    for (int i = 0; i < 12; i++) {
        char s[16];
        snprintf(s, sizeof s, "\x1b[%s~", fkeys[i]);
        seq(s, (UINT16)(i < 10 ? SCAN_F1 + i : i == 10 ? SCAN_F11 : SCAN_F12), 0, __LINE__);
    }
    CHECK_EQ(SCAN_F1 + 9, SCAN_F10);
    SEQ("\x1b[[A", SCAN_F1, 0);             /* Linux console */
    SEQ("\x1b[[B", SCAN_F1 + 1, 0);
    SEQ("\x1b[[E", SCAN_F1 + 4, 0);

    /* unknown sequences are swallowed whole */
    SEQ("\x1b[99~x", 0, 'x');
    SEQ("\x1b[Zy", 0, 'y');
    SEQ("\x1bOzw", 0, 'w');
    SEQ("\x1b[[Zv", 0, 'v');
    push("\x1b[1\x01u");                    /* broken CSI: dropped up to the bad byte */
    KEY(0, 0x01);                           /* control characters are passed through (Ctrl+A) */
    KEY(0, 'u');
    NO_KEY();
    push("\x1b[");                          /* over-long CSI */
    for (int i = 0; i < 40; i++)
        push("1");
    push("A");
    while (ci->ReadKeyStroke(ci, &k) == EFI_SUCCESS)
        CHECK(k.ScanCode != SCAN_UP);
    NO_KEY();

    /* Escape: ESC + non-sequence byte is Escape followed by that key */
    push("\x1bx");
    KEY(SCAN_ESC, 0);
    KEY(0, 'x');
    NO_KEY();

    /* a sequence split across reads */
    push("\x1b");
    NO_KEY();
    push("[");
    NO_KEY();
    push("1");
    NO_KEY();
    push("5~");
    KEY(SCAN_F1 + 4, 0);
    NO_KEY();

    /* lone ESC: reported after the ~50 ms timeout */
    push("\x1b");
    NO_KEY();
    sleep_ms(20);
    NO_KEY();
    sleep_ms(50);
    KEY(SCAN_ESC, 0);
    NO_KEY();
    push("\x1b\x1b");                       /* ESC ESC: first immediately, second after timeout */
    KEY(SCAN_ESC, 0);
    NO_KEY();
    sleep_ms(70);
    KEY(SCAN_ESC, 0);
    NO_KEY();
    push("\x1bO");                          /* incomplete SS3 times out as Escape + 'O' */
    NO_KEY();
    sleep_ms(70);
    KEY(SCAN_ESC, 0);
    KEY(0, 'O');
    NO_KEY();
    push("\xc3");                           /* truncated UTF-8 is dropped after the timeout */
    NO_KEY();
    sleep_ms(70);
    NO_KEY();
    SEQ("k", 0, 'k');

    /* Reset flushes everything */
    push("abc\x1b[");
    CHECK_ST(ci->Reset(ci, FALSE), EFI_SUCCESS);
    CHECK_EQ(unit_in_pending(), 0);
    NO_KEY();
}

static void test_ring(void)
{
    static char buf[1000];

    /* Far more than the ring holds: nothing is lost, order is kept. */
    for (int i = 0; i < 1000; i++)
        buf[i] = (char)('a' + i % 26);
    unit_in_push(buf, sizeof buf);
    con_poll();
    CHECK(unit_in_pending() > 0);           /* the rest stays in the "UART" */
    CHECK(unit_in_pending() < 1000);
    for (int i = 0; i < 1000; i++) {
        EFI_INPUT_KEY k = {0, 0};
        if (ci->ReadKeyStroke(ci, &k) != EFI_SUCCESS || k.UnicodeChar != (CHAR16)buf[i]) {
            CHECK_EQ(i, -1);
            break;
        }
    }
    NO_KEY();
    CHECK_EQ(unit_in_pending(), 0);

    /* con_poll repeatedly on a full ring is harmless */
    unit_in_push(buf, sizeof buf);
    for (int i = 0; i < 10; i++)
        con_poll();
    CHECK_ST(ci->Reset(ci, FALSE), EFI_SUCCESS);
    NO_KEY();
}

static void test_wait_for_key(void)
{
    UINTN idx = 99;
    EFI_INPUT_KEY k;

    CHECK(ci->WaitForKey != NULL);
    CHECK_ST(g_bs.CheckEvent(ci->WaitForKey), EFI_NOT_READY);
    push("z");
    CHECK_ST(g_bs.CheckEvent(ci->WaitForKey), EFI_SUCCESS);
    KEY(0, 'z');
    CHECK_ST(g_bs.CheckEvent(ci->WaitForKey), EFI_NOT_READY);
    push("\x1b[");                          /* incomplete: not a key yet */
    CHECK_ST(g_bs.CheckEvent(ci->WaitForKey), EFI_NOT_READY);
    push("B");
    CHECK_ST(g_bs.WaitForEvent(1, &ci->WaitForKey, &idx), EFI_SUCCESS);
    CHECK_EQ(idx, 0);
    KEY(SCAN_DOWN, 0);
    push("\x1b");                           /* lone ESC: the wait ends after the timeout */
    UINT64 t0 = rdtsc();
    CHECK_ST(g_bs.WaitForEvent(1, &ci->WaitForKey, &idx), EFI_SUCCESS);
    CHECK((rdtsc() - t0) >= g_tsc_hz / 25);
    CHECK_ST(ci->ReadKeyStroke(ci, &k), EFI_SUCCESS);
    CHECK_EQ(k.ScanCode, SCAN_ESC);
    NO_KEY();
}

/* ----------------------------------------------------- handles / DPs ---- */
static void check_uart_dp(const UINT8 *p, UINT64 baud)
{
    UINT32 hid, uid;
    UINT64 b;

    CHECK_EQ(p[0], DP_ACPI);
    CHECK_EQ(p[1], DP_ACPI_HID);
    CHECK_EQ(p[2] | p[3] << 8, 12);
    memcpy(&hid, p + 4, 4);
    memcpy(&uid, p + 8, 4);
    CHECK_EQ(hid, 0x050141D0);              /* PNP0501 */
    CHECK_EQ(uid, 0);
    p += 12;
    CHECK_EQ(p[0], DP_MESSAGING);
    CHECK_EQ(p[1], DP_MSG_UART);
    CHECK_EQ(p[2] | p[3] << 8, 19);
    memcpy(&b, p + 8, 8);
    CHECK_EQ(b, baud);
    CHECK_EQ(p[16], 8);
    CHECK_EQ(p[17], NoParity);
    CHECK_EQ(p[18], OneStopBit);
}

static EFI_SERIAL_IO_PROTOCOL *ser;
static UINT8 *ser_dp;

static void test_handles(void)
{
    static const EFI_GUID vt_utf8 = GUID_VT_UTF8;
    EFI_HANDLE hs[8];
    UINTN size = sizeof hs;
    UINT8 *dp;

    CHECK(g_con_handle != NULL);
    CHECK(g_st.ConIn == &g_conin);
    CHECK(g_st.ConOut == &g_conout);
    CHECK(g_st.StdErr == &g_conout);
    CHECK(g_st.ConsoleInHandle == g_con_handle);
    CHECK(g_st.ConsoleOutHandle == g_con_handle);
    CHECK(g_st.StandardErrorHandle == g_con_handle);
    CHECK(handle_find(g_con_handle, &gTextInGuid) == &g_conin);
    CHECK(handle_find(g_con_handle, &gTextOutGuid) == &g_conout);
    CHECK(handle_find(g_con_handle, &gSerialIoGuid) == NULL);

    /* console: ACPI(PNP0501,0)/Uart(115200,8,N,1)/VenMsg(VT-UTF8)/End */
    dp = handle_find(g_con_handle, &gDevicePathGuid);
    CHECK(dp != NULL);
    check_uart_dp(dp, 115200);
    dp += 12 + 19;
    CHECK_EQ(dp[0], DP_MESSAGING);
    CHECK_EQ(dp[1], 10);
    CHECK_EQ(dp[2] | dp[3] << 8, 20);
    CHECK(guid_eq((EFI_GUID *)(dp + 4), &vt_utf8));
    dp += 20;
    CHECK_EQ(dp[0], DP_END);
    CHECK_EQ(dp[1], DP_END_ENTIRE);
    CHECK_EQ(dp[2] | dp[3] << 8, 4);

    /* exactly one SerialIo handle, separate from the console */
    CHECK_ST(g_bs.LocateHandle(2 /* ByProtocol */, (EFI_GUID *)&gSerialIoGuid, NULL, &size, hs), EFI_SUCCESS);
    CHECK_EQ(size, sizeof(EFI_HANDLE));
    CHECK(hs[0] != g_con_handle);
    ser = handle_find(hs[0], &gSerialIoGuid);
    ser_dp = handle_find(hs[0], &gDevicePathGuid);
    CHECK(ser && ser_dp);
    check_uart_dp(ser_dp, 115200);
    CHECK_EQ(ser_dp[31], DP_END);
    CHECK_EQ(ser_dp[32], DP_END_ENTIRE);
}

static void test_serial(void)
{
    char buf[8];
    UINTN n;
    UINT32 ctl = 0;

    CHECK_EQ(ser->Revision, EFI_SERIAL_IO_PROTOCOL_REVISION);
    CHECK_EQ(ser->Mode->BaudRate, 115200);
    CHECK_EQ(ser->Mode->DataBits, 8);
    CHECK_EQ(ser->Mode->Parity, NoParity);
    CHECK_EQ(ser->Mode->StopBits, OneStopBit);
    CHECK_EQ(ser->Mode->Timeout, 1000000);
    CHECK_EQ(ser->Mode->ReceiveFifoDepth, 16);
    CHECK(ser->Mode->ControlMask & EFI_SERIAL_INPUT_BUFFER_EMPTY);

    /* Write: raw bytes, no translation */
    unit_out_reset();
    n = 4;
    CHECK_ST(ser->Write(ser, &n, "a\nb\xff"), EFI_SUCCESS);
    CHECK_EQ(n, 4);
    CHECK_OUT("a\nb\xff");
    CHECK_ST(ser->Write(ser, NULL, buf), EFI_INVALID_PARAMETER);
    n = 1;
    CHECK_ST(ser->Write(ser, &n, NULL), EFI_INVALID_PARAMETER);
    n = 0;
    CHECK_ST(ser->Write(ser, &n, NULL), EFI_SUCCESS);

    /* Read: raw bytes, shares the receive ring with ConIn */
    push("xy\r");
    n = 3;
    CHECK_ST(ser->Read(ser, &n, buf), EFI_SUCCESS);
    CHECK_EQ(n, 3);
    CHECK(!memcmp(buf, "xy\r", 3));
    push("k");
    con_poll();                             /* already in the ring */
    push("l");                              /* still in the UART */
    n = 2;
    CHECK_ST(ser->Read(ser, &n, buf), EFI_SUCCESS);
    CHECK(n == 2 && buf[0] == 'k' && buf[1] == 'l');
    NO_KEY();
    CHECK_ST(ser->SetAttributes(ser, 0, 0, 2000 /* us */, DefaultParity, 0, DefaultStopBits), EFI_SUCCESS);
    CHECK_EQ(ser->Mode->Timeout, 2000);
    push("ab");
    n = 5;
    CHECK_ST(ser->Read(ser, &n, buf), EFI_TIMEOUT);
    CHECK_EQ(n, 2);
    CHECK(!memcmp(buf, "ab", 2));
    n = 0;
    CHECK_ST(ser->Read(ser, &n, NULL), EFI_SUCCESS);
    CHECK_ST(ser->Read(ser, NULL, buf), EFI_INVALID_PARAMETER);

    /* SetAttributes */
    CHECK_ST(ser->SetAttributes(ser, 9600, 0, 0, NoParity, 8, OneStopBit), EFI_SUCCESS);
    CHECK_EQ(unit_baud, 9600);
    CHECK_EQ(ser->Mode->BaudRate, 9600);
    CHECK_EQ(ser->Mode->Timeout, 1000000);
    check_uart_dp(ser_dp, 9600);
    check_uart_dp(handle_find(g_con_handle, &gDevicePathGuid), 9600);
    CHECK_ST(ser->SetAttributes(ser, 7, 0, 0, 0, 0, 0), EFI_INVALID_PARAMETER);
    CHECK_ST(ser->SetAttributes(ser, 230400, 0, 0, 0, 0, 0), EFI_INVALID_PARAMETER);
    CHECK_ST(ser->SetAttributes(ser, 0, 0, 0, EvenParity, 0, 0), EFI_INVALID_PARAMETER);
    CHECK_ST(ser->SetAttributes(ser, 0, 0, 0, 0, 7, 0), EFI_INVALID_PARAMETER);
    CHECK_ST(ser->SetAttributes(ser, 0, 0, 0, 0, 0, TwoStopBits), EFI_INVALID_PARAMETER);
    CHECK_ST(ser->SetAttributes(ser, 0, 65, 0, 0, 0, 0), EFI_INVALID_PARAMETER);
    CHECK_EQ(ser->Mode->BaudRate, 9600);
    CHECK_ST(ser->SetAttributes(ser, 0, 0, 0, 0, 0, 0), EFI_SUCCESS);       /* all defaults */
    CHECK_EQ(ser->Mode->BaudRate, 115200);
    CHECK_EQ(unit_baud, 115200);
    check_uart_dp(ser_dp, 115200);

    /* Control bits */
    CHECK_ST(ser->GetControl(ser, &ctl), EFI_SUCCESS);
    CHECK_EQ(ctl & (EFI_SERIAL_DATA_TERMINAL_READY | EFI_SERIAL_REQUEST_TO_SEND),
             EFI_SERIAL_DATA_TERMINAL_READY | EFI_SERIAL_REQUEST_TO_SEND);
    CHECK(ctl & EFI_SERIAL_CLEAR_TO_SEND);
    CHECK(ctl & EFI_SERIAL_INPUT_BUFFER_EMPTY);
    CHECK(ctl & EFI_SERIAL_OUTPUT_BUFFER_EMPTY);
    push("q");
    CHECK_ST(ser->GetControl(ser, &ctl), EFI_SUCCESS);
    CHECK(!(ctl & EFI_SERIAL_INPUT_BUFFER_EMPTY));
    KEY(0, 'q');
    CHECK_ST(ser->SetControl(ser, EFI_SERIAL_DATA_TERMINAL_READY), EFI_SUCCESS);
    CHECK_ST(ser->GetControl(ser, &ctl), EFI_SUCCESS);
    CHECK(!(ctl & EFI_SERIAL_REQUEST_TO_SEND));
    CHECK_ST(ser->SetControl(ser, EFI_SERIAL_CLEAR_TO_SEND), EFI_UNSUPPORTED);
    CHECK_ST(ser->GetControl(ser, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(ser->Reset(ser), EFI_SUCCESS);
    CHECK_ST(ser->GetControl(ser, &ctl), EFI_SUCCESS);
    CHECK(ctl & EFI_SERIAL_REQUEST_TO_SEND);
}

int main(void)
{
    unit_setup_bs();
    unit_out_reset();
    con_init();
    CHECK_EQ(unit_out_len, 0);              /* init prints nothing on the console */
    co = &g_conout;
    ci = &g_conin;
    CHECK_EQ(co->Mode->Attribute, 0x07);
    CHECK_EQ(co->Mode->Mode, 0);
    CHECK_EQ(co->Mode->CursorVisible, 1);

    test_handles();
    test_output();
    test_screen();
    test_keys();
    test_ring();
    test_wait_for_key();
    test_serial();
    return unit_report();
}
