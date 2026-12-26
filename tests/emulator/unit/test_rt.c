/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: rt.c
/*
 * rt.c: runtime services. Variable semantics, enumeration, a full arena,
 * visibility after ExitBootServices, time (TSC fallback and a fake CMOS),
 * ResetSystem, and SetVirtualAddressMap/ConvertPointer, including calls
 * through the converted pointers into a copy of the image at another address.
 */
#include "shim.h"
#include <fcntl.h>
#include <setjmp.h>

#define W(s) ((CHAR16 *)u##s)

#define A_NV  EFI_VARIABLE_NON_VOLATILE
#define A_BS  EFI_VARIABLE_BOOTSERVICE_ACCESS
#define A_RT  EFI_VARIABLE_RUNTIME_ACCESS
#define A_HR  EFI_VARIABLE_HARDWARE_ERROR_RECORD
#define A_AW  EFI_VARIABLE_AUTHENTICATED_WRITE_ACCESS
#define A_TA  EFI_VARIABLE_TIME_BASED_AUTHENTICATED_WRITE_ACCESS
#define A_APP EFI_VARIABLE_APPEND_WRITE
#define A_EA  EFI_VARIABLE_ENHANCED_AUTHENTICATED_ACCESS
#define A_ALL (A_NV | A_BS | A_RT)

/* Variable record size in rt.c: 40-byte header + name + data, 8-aligned. */
#define REC(ns, ds) ((40u + (ns) + (ds) + 7u) & ~7u)
#define PRELOAD_BYTES (REC(36, 6) + REC(26, 6) + REC(20, 4) + REC(10, 4) + REC(22, 1) + REC(20, 1) + REC(46, 8))

extern UINT8 rt_unit_cmos[128];
extern int rt_unit_cmos_present;
extern char __executable_start[], _end[];

static EFI_GUID gv = GUID_GLOBAL_VAR;
static EFI_GUID vg = {0x8a1c2d3e, 0x4f50, 0x6172, {0x83, 0x94, 0xa5, 0xb6, 0xc7, 0xd8, 0xe9, 0xfa}};
static EFI_GUID vg2 = {0x01020304, 0x0506, 0x0708, {9, 10, 11, 12, 13, 14, 15, 16}};

#define SETV(name, g, attr, size, data) g_rt.SetVariable(W(name), (g), (attr), (size), (data))

#define CHECK_VAR(name, g, attr_exp, data, size) do { \
    UINT8 vb_[256]; UINTN vn_ = sizeof vb_; UINT32 va_ = 0xdead; \
    CHECK_ST(g_rt.GetVariable(W(name), (g), &va_, &vn_, vb_), EFI_SUCCESS); \
    CHECK_EQ(va_, (attr_exp)); CHECK_EQ(vn_, (size)); \
    CHECK(vn_ == (size) && !memcmp(vb_, (data), (size))); } while (0)

#define CHECK_NOVAR(name, g) do { \
    UINT8 vb_[16]; UINTN vn_ = sizeof vb_; \
    CHECK_ST(g_rt.GetVariable(W(name), (g), NULL, &vn_, vb_), EFI_NOT_FOUND); } while (0)

static UINTN len16(const CHAR16 *s)
{
    UINTN n = 0;
    while (s[n])
        n++;
    return n;
}

static int crc_ok(void *t, UINTN size)
{
    EFI_TABLE_HEADER *h = t;
    UINT32 c = h->CRC32, n;

    h->CRC32 = 0;
    n = crc32(t, size);
    h->CRC32 = c;
    return c == n;
}

static UINT64 remaining(UINT32 attr)
{
    UINT64 m = 0, r = 0, x = 0;

    CHECK_ST(g_rt.QueryVariableInfo(attr, &m, &r, &x), EFI_SUCCESS);
    return r;
}

/* ------------------------------------------------- halt_forever hook ---- */
static jmp_buf halt_jb;
static int halt_armed, halt_calls;

NORETURN void halt_forever(void)
{
    halt_calls++;
    if (halt_armed) {
        halt_armed = 0;
        longjmp(halt_jb, 1);
    }
    fprintf(stderr, "unexpected halt_forever\n");
    abort();
}

#define EXPECT_HALT(stmt) do { int _h = halt_calls; \
    if (!setjmp(halt_jb)) { halt_armed = 1; stmt; halt_armed = 0; CHECK(!"returned instead of halting"); } \
    CHECK_EQ(halt_calls, _h + 1); } while (0)

/* ------------------------------------------- virtual-address-change ---- */
static int vac_calls;
static void *cp_in[6], *cp_out[6];
static UINTN cp_disp[6];
static EFI_STATUS cp_st[6];
static void *during_gettime;

void signal_group(const EFI_GUID *g)
{
    static const EFI_GUID vac = GUID_EVT_VAC;
    int i;

    if (!guid_eq(g, &vac))
        return;
    vac_calls++;
    during_gettime = (void *)g_rt.GetTime;
    for (i = 0; i < 6; i++) {
        cp_out[i] = cp_in[i];
        cp_st[i] = g_rt.ConvertPointer(cp_disp[i], &cp_out[i]);
    }
}

/* ----------------------------------------------------------- tables ---- */
static void test_table(void)
{
    void **p;

    CHECK_EQ(g_rt.Hdr.Signature, EFI_RUNTIME_SERVICES_SIGNATURE);
    CHECK_EQ(g_rt.Hdr.Revision, EFI_SPECIFICATION_REVISION);
    CHECK_EQ(g_rt.Hdr.HeaderSize, sizeof g_rt);
    CHECK(crc_ok(&g_rt, sizeof g_rt));
    for (p = (void **)&g_rt.GetTime; p <= (void **)&g_rt.QueryVariableInfo; p++)
        CHECK(*p != NULL);
}

/* -------------------------------------------------------- variables ---- */
static void test_preload(void)
{
    UINT8 b[16];
    UINTN n;

    rt_init();
    CHECK_VAR("PlatformLangCodes", &gv, A_BS | A_RT, "en-US", 6);
    CHECK_VAR("PlatformLang", &gv, A_ALL, "en-US", 6);
    CHECK_VAR("LangCodes", &gv, A_BS | A_RT, "eng", 4);
    CHECK_VAR("Lang", &gv, A_ALL, "eng", 4);
    CHECK_VAR("SecureBoot", &gv, A_BS | A_RT, "\0", 1);
    CHECK_VAR("SetupMode", &gv, A_BS | A_RT, "\1", 1);
    CHECK_VAR("OsIndicationsSupported", &gv, A_BS | A_RT, "\0\0\0\0\0\0\0\0", 8);
    CHECK_NOVAR("Lang", &vg);
    CHECK_NOVAR("lang", &gv);                /* names are case-sensitive */
    CHECK_EQ(remaining(A_BS), 16384 - PRELOAD_BYTES);

    /* firmware-owned variables are read-only, the language selections are not */
    CHECK_ST(SETV("SecureBoot", &gv, A_BS | A_RT, 1, "\1"), EFI_WRITE_PROTECTED);
    CHECK_ST(SETV("SecureBoot", &gv, 0, 0, NULL), EFI_WRITE_PROTECTED);
    CHECK_ST(SETV("SetupMode", &gv, A_BS | A_RT, 0, NULL), EFI_WRITE_PROTECTED);
    CHECK_ST(SETV("PlatformLangCodes", &gv, A_BS | A_RT | A_APP, 3, "fr"), EFI_WRITE_PROTECTED);
    CHECK_VAR("SecureBoot", &gv, A_BS | A_RT, "\0", 1);
    CHECK_VAR("PlatformLangCodes", &gv, A_BS | A_RT, "en-US", 6);
    CHECK_ST(SETV("PlatformLang", &gv, A_ALL, 6, "fr-FR"), EFI_SUCCESS);
    CHECK_VAR("PlatformLang", &gv, A_ALL, "fr-FR", 6);
    CHECK_ST(SETV("Lang", &gv, A_ALL, 4, "fra"), EFI_SUCCESS);
    CHECK_VAR("Lang", &gv, A_ALL, "fra", 4);

    /* GetVariable parameters */
    UINT32 a = 0;
    n = sizeof b;
    CHECK_ST(g_rt.GetVariable(NULL, &gv, &a, &n, b), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.GetVariable(W("Lang"), NULL, &a, &n, b), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.GetVariable(W("Lang"), &gv, &a, NULL, b), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.GetVariable(W(""), &gv, &a, &n, b), EFI_NOT_FOUND);
    n = 0;
    CHECK_ST(g_rt.GetVariable(W("Lang"), &gv, &a, &n, NULL), EFI_BUFFER_TOO_SMALL);
    CHECK_EQ(n, 4);
    CHECK_EQ(a, A_ALL);
    n = 3;
    memset(b, 0x5A, sizeof b);
    CHECK_ST(g_rt.GetVariable(W("Lang"), &gv, NULL, &n, b), EFI_BUFFER_TOO_SMALL);
    CHECK_EQ(n, 4);
    CHECK_EQ(b[0], 0x5A);
    CHECK_ST(g_rt.GetVariable(W("Lang"), &gv, &a, &n, NULL), EFI_INVALID_PARAMETER);
    n = sizeof b;
    CHECK_ST(g_rt.GetVariable(W("Lang"), &gv, NULL, &n, b), EFI_SUCCESS);
    CHECK_EQ(n, 4);
}

static void test_set(void)
{
    static UINT8 big[9000];
    UINTN n;

    rt_init();
    /* parameter and attribute validation; nothing gets created */
    CHECK_ST(g_rt.SetVariable(NULL, &vg, A_BS, 1, "x"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("", &vg, A_BS, 1, "x"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("T", NULL, A_BS, 1, "x"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("T", &vg, A_BS, 1, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("T", &vg, A_RT, 1, "x"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("T", &vg, A_NV | A_RT, 1, "x"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("T", &vg, A_BS | A_AW, 1, "x"), EFI_UNSUPPORTED);
    CHECK_ST(SETV("T", &vg, A_BS | A_TA, 1, "x"), EFI_UNSUPPORTED);
    CHECK_ST(SETV("T", &vg, A_BS | A_EA, 1, "x"), EFI_UNSUPPORTED);
    CHECK_ST(SETV("T", &vg, A_BS | 0x100, 1, "x"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("T", &vg, A_BS | A_HR, 1, "x"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("T", &vg, A_BS, (UINTN)-1, "x"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("T", &vg, A_BS, 0, NULL), EFI_NOT_FOUND);      /* deleting a missing variable */
    CHECK_ST(SETV("T", &vg, 0, 0, NULL), EFI_NOT_FOUND);
    CHECK_ST(SETV("T", &vg, 0, 1, "x"), EFI_NOT_FOUND);          /* no access bits = delete */
    CHECK_NOVAR("T", &vg);
    CHECK_ST(SETV("Hw", &vg, A_ALL | A_HR, 2, "hw"), EFI_SUCCESS);
    CHECK_VAR("Hw", &vg, A_ALL | A_HR, "hw", 2);

    /* create, replace (grow and shrink), append */
    CHECK_ST(SETV("T", &vg, A_BS, 3, "abc"), EFI_SUCCESS);
    CHECK_VAR("T", &vg, A_BS, "abc", 3);
    CHECK_ST(SETV("T", &vg, A_BS, 11, "hello world"), EFI_SUCCESS);
    CHECK_VAR("T", &vg, A_BS, "hello world", 11);
    CHECK_ST(SETV("T", &vg, A_BS, 2, "hi"), EFI_SUCCESS);
    CHECK_VAR("T", &vg, A_BS, "hi", 2);
    CHECK_ST(SETV("T", &vg, A_BS | A_APP, 3, "XYZ"), EFI_SUCCESS);
    CHECK_VAR("T", &vg, A_BS, "hiXYZ", 5);
    CHECK_ST(SETV("T", &vg, A_BS | A_APP, 0, NULL), EFI_SUCCESS);
    CHECK_VAR("T", &vg, A_BS, "hiXYZ", 5);
    CHECK_VAR("Hw", &vg, A_ALL | A_HR, "hw", 2);  /* neighbours survive the moves */

    /* attributes of an existing variable cannot change */
    CHECK_ST(SETV("T", &vg, A_BS | A_RT, 1, "q"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("T", &vg, A_NV | A_BS, 1, "q"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("T", &vg, A_BS | A_RT | A_APP, 1, "q"), EFI_INVALID_PARAMETER);
    CHECK_VAR("T", &vg, A_BS, "hiXYZ", 5);

    /* same name, another vendor GUID: a separate variable */
    CHECK_ST(SETV("T", &vg2, A_BS | A_RT, 5, "other"), EFI_SUCCESS);
    CHECK_VAR("T", &vg2, A_BS | A_RT, "other", 5);
    CHECK_VAR("T", &vg, A_BS, "hiXYZ", 5);

    /* delete with DataSize 0, or with no access attributes */
    CHECK_ST(SETV("T", &vg, A_BS, 0, NULL), EFI_SUCCESS);
    CHECK_NOVAR("T", &vg);
    CHECK_VAR("T", &vg2, A_BS | A_RT, "other", 5);
    CHECK_ST(SETV("T", &vg2, A_BS, 0, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("T", &vg2, 0, 5, "zzzzz"), EFI_SUCCESS);
    CHECK_NOVAR("T", &vg2);
    CHECK_ST(SETV("T", &vg2, 0, 0, NULL), EFI_NOT_FOUND);

    /* append to a missing variable creates it; an empty append is a no-op */
    CHECK_ST(SETV("A", &vg, A_BS | A_APP, 2, "ab"), EFI_SUCCESS);
    CHECK_VAR("A", &vg, A_BS, "ab", 2);
    CHECK_ST(SETV("A2", &vg, A_BS | A_APP, 0, NULL), EFI_SUCCESS);
    CHECK_NOVAR("A2", &vg);

    /* size limit: header + name + data <= 8192 (QueryVariableInfo: 8152 for name + data) */
    UINT64 m, r, x;
    CHECK_ST(g_rt.QueryVariableInfo(A_BS, &m, &r, &x), EFI_SUCCESS);
    CHECK_EQ(x, 8152);
    memset(big, 0x42, sizeof big);
    big[0] = 1;
    big[8143] = 2;
    CHECK_ST(SETV("Big", &vg, A_BS, 8145, big), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("Big", &vg, A_BS, 8144, big), EFI_SUCCESS);   /* "Big" = 8 bytes */
    CHECK_ST(SETV("Big", &vg, A_BS, 8145, big), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("Big", &vg, A_BS | A_APP, 1, big), EFI_INVALID_PARAMETER);
    memset(big, 0, sizeof big);
    n = sizeof big;
    CHECK_ST(g_rt.GetVariable(W("Big"), &vg, NULL, &n, big), EFI_SUCCESS);
    CHECK(n == 8144 && big[0] == 1 && big[1] == 0x42 && big[8143] == 2);
    CHECK_ST(SETV("Big", &vg, A_BS, 0, NULL), EFI_SUCCESS);
    CHECK_NOVAR("Big", &vg);
    CHECK_VAR("A", &vg, A_BS, "ab", 2);
}

typedef struct {
    CHAR16 name[64];
    EFI_GUID g;
} ent_t;

/* Walks GetNextVariableName from the start; -1 on error. */
static int enumerate(ent_t *e, int max)
{
    CHAR16 name[64];
    EFI_GUID g;
    int n = 0;

    memset(name, 0, sizeof name);
    memset(&g, 0, sizeof g);
    for (;;) {
        UINTN sz = sizeof name;
        EFI_STATUS s = g_rt.GetNextVariableName(&sz, name, &g);
        if (s == EFI_NOT_FOUND)
            return n;
        CHECK_ST(s, EFI_SUCCESS);
        if (EFI_ERROR(s) || n >= max)
            return -1;
        CHECK_EQ(sz, (len16(name) + 1) * 2);
        memcpy(e[n].name, name, sizeof name);
        e[n].g = g;
        n++;
    }
}

static int has(const ent_t *e, int n, const CHAR16 *name, const EFI_GUID *g)
{
    int i, c = 0;

    for (i = 0; i < n; i++)
        c += !memcmp(e[i].name, name, (len16(name) + 1) * 2) && guid_eq(&e[i].g, g);
    return c;
}

static void test_enum(void)
{
    static ent_t e[64];
    CHAR16 name[64];
    EFI_GUID g = gv;
    UINTN sz;
    int n;

    rt_init();
    n = enumerate(e, 64);
    CHECK_EQ(n, 7);
    CHECK_EQ(has(e, n, W("PlatformLangCodes"), &gv), 1);
    CHECK_EQ(has(e, n, W("PlatformLang"), &gv), 1);
    CHECK_EQ(has(e, n, W("LangCodes"), &gv), 1);
    CHECK_EQ(has(e, n, W("Lang"), &gv), 1);
    CHECK_EQ(has(e, n, W("SecureBoot"), &gv), 1);
    CHECK_EQ(has(e, n, W("SetupMode"), &gv), 1);
    CHECK_EQ(has(e, n, W("OsIndicationsSupported"), &gv), 1);

    CHECK_ST(SETV("X", &vg, A_BS, 1, "1"), EFI_SUCCESS);
    CHECK_ST(SETV("Y", &vg2, A_BS | A_RT, 1, "2"), EFI_SUCCESS);
    CHECK_ST(SETV("X", &vg2, A_ALL, 1, "3"), EFI_SUCCESS);
    CHECK_ST(SETV("Gone", &vg, A_BS, 1, "4"), EFI_SUCCESS);
    CHECK_ST(SETV("Gone", &vg, A_BS, 0, NULL), EFI_SUCCESS);
    n = enumerate(e, 64);
    CHECK_EQ(n, 10);
    CHECK_EQ(has(e, n, W("X"), &vg), 1);
    CHECK_EQ(has(e, n, W("X"), &vg2), 1);
    CHECK_EQ(has(e, n, W("Y"), &vg2), 1);
    CHECK_EQ(has(e, n, W("Gone"), &vg), 0);

    /* parameters */
    memset(name, 0, sizeof name);
    sz = sizeof name;
    CHECK_ST(g_rt.GetNextVariableName(NULL, name, &g), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.GetNextVariableName(&sz, NULL, &g), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.GetNextVariableName(&sz, name, NULL), EFI_INVALID_PARAMETER);
    sz = 4;                                 /* "PlatformLangCodes" needs 36 bytes */
    CHECK_ST(g_rt.GetNextVariableName(&sz, name, &g), EFI_BUFFER_TOO_SMALL);
    CHECK_EQ(sz, 36);
    CHECK_EQ(name[0], 0);
    name[0] = 'A';
    name[1] = 'B';
    name[2] = 0;
    sz = 4;                                 /* no terminator inside NameSize */
    CHECK_ST(g_rt.GetNextVariableName(&sz, name, &g), EFI_INVALID_PARAMETER);
    memcpy(name, W("Nope"), 10);
    sz = sizeof name;
    CHECK_ST(g_rt.GetNextVariableName(&sz, name, &g), EFI_INVALID_PARAMETER);
    memcpy(name, W("X"), 4);
    g = gv;                                 /* right name, wrong GUID */
    CHECK_ST(g_rt.GetNextVariableName(&sz, name, &g), EFI_INVALID_PARAMETER);
    g = vg2;                                /* X/vg2 is the last one */
    CHECK_ST(g_rt.GetNextVariableName(&sz, name, &g), EFI_NOT_FOUND);
    memcpy(name, W("X"), 4);
    g = vg;
    sz = sizeof name;
    CHECK_ST(g_rt.GetNextVariableName(&sz, name, &g), EFI_SUCCESS);
    CHECK(!memcmp(name, W("Y"), 4) && guid_eq(&g, &vg2));
    CHECK_EQ(sz, 4);
}

static void test_query(void)
{
    UINT64 m = 0, r = 0, x = 0, r0;

    rt_init();
    CHECK_ST(g_rt.QueryVariableInfo(A_BS, NULL, &r, &x), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.QueryVariableInfo(A_BS, &m, NULL, &x), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.QueryVariableInfo(A_BS, &m, &r, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.QueryVariableInfo(0, &m, &r, &x), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.QueryVariableInfo(A_BS, &m, &r, &x), EFI_SUCCESS);
    CHECK_EQ(m, 16384);
    CHECK_EQ(r, 16384 - PRELOAD_BYTES);
    CHECK_EQ(x, 8152);
    r0 = r;
    CHECK_ST(g_rt.QueryVariableInfo(A_ALL | A_APP, &m, &r, &x), EFI_SUCCESS);
    CHECK_ST(g_rt.QueryVariableInfo(A_ALL | A_HR, &m, &r, &x), EFI_SUCCESS);
    CHECK_ST(g_rt.QueryVariableInfo(A_BS | A_AW, &m, &r, &x), EFI_UNSUPPORTED);
    CHECK_ST(g_rt.QueryVariableInfo(A_BS | 0x100, &m, &r, &x), EFI_UNSUPPORTED);
    CHECK_ST(g_rt.QueryVariableInfo(A_APP, &m, &r, &x), EFI_UNSUPPORTED);
    CHECK_ST(g_rt.QueryVariableInfo(A_RT, &m, &r, &x), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.QueryVariableInfo(A_BS | A_HR, &m, &r, &x), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("Abc", &vg, A_BS, 5, "12345"), EFI_SUCCESS);
    CHECK_EQ(remaining(A_BS), r0 - REC(8, 5));
    CHECK_ST(SETV("Abc", &vg, A_BS, 0, NULL), EFI_SUCCESS);
    CHECK_EQ(remaining(A_BS), r0);
}

static void fill_name(CHAR16 *w, int i)
{
    const char *p = "Fill";
    int k = 0;

    while (*p)
        w[k++] = (CHAR16)*p++;
    w[k++] = (CHAR16)('0' + i / 100);
    w[k++] = (CHAR16)('0' + i / 10 % 10);
    w[k++] = (CHAR16)('0' + i % 10);
    w[k] = 0;
}

static int fill_intact(int i, UINTN size, int extra_from, UINT8 extra)
{
    static UINT8 b[4096];
    CHAR16 name[16];
    UINTN n = sizeof b, k;

    fill_name(name, i);
    if (g_rt.GetVariable(name, &vg, NULL, &n, b) != EFI_SUCCESS || n != size)
        return 0;
    for (k = 0; k < n; k++)
        if (b[k] != ((int)k < extra_from ? (UINT8)i : extra))
            return 0;
    return 1;
}

static void test_full(void)
{
    static UINT8 data[4096];
    const UINT32 rec = REC(16, 1000);      /* "Fill000" = 16 bytes */
    CHAR16 name[16];
    UINT64 r0, r;
    EFI_STATUS s = EFI_SUCCESS;
    int n, i;

    rt_init();
    r0 = remaining(A_BS);
    for (n = 0; n < 100; n++) {
        fill_name(name, n);
        memset(data, n, 1000);
        s = g_rt.SetVariable(name, &vg, A_BS, 1000, data);
        if (s != EFI_SUCCESS)
            break;
    }
    CHECK_ST(s, EFI_OUT_OF_RESOURCES);
    CHECK_EQ(n, r0 / rec);
    r = remaining(A_BS);
    CHECK_EQ(r, r0 - (UINT64)n * rec);
    CHECK(r < rec && r % 8 == 0);
    fill_name(name, n);
    CHECK_NOVAR("Fill099", &vg);
    {
        UINT8 b[8];
        UINTN sz = sizeof b;
        CHECK_ST(g_rt.GetVariable(name, &vg, NULL, &sz, b), EFI_NOT_FOUND);
    }

    /* failed growth leaves the store untouched */
    memset(data, 0xEE, sizeof data);
    CHECK_ST(SETV("Fill000", &vg, A_BS | A_APP, r + 1, data), EFI_OUT_OF_RESOURCES);
    CHECK_ST(SETV("Fill000", &vg, A_BS, 1000 + r + 1, data), EFI_OUT_OF_RESOURCES);
    CHECK_ST(SETV("New", &vg, A_BS, 1, data), r >= REC(8, 1) ? EFI_SUCCESS : EFI_OUT_OF_RESOURCES);
    SETV("New", &vg, A_BS, 0, NULL);
    for (i = 0; i < n; i++)
        CHECK(fill_intact(i, 1000, 1000, 0));
    CHECK_EQ(remaining(A_BS), r);

    /* growth that fits exactly */
    CHECK_ST(SETV("Fill000", &vg, A_BS | A_APP, r, data), EFI_SUCCESS);
    CHECK(fill_intact(0, 1000 + r, 1000, 0xEE));
    CHECK_EQ(remaining(A_BS), 0);
    CHECK_ST(SETV("S", &vg, A_BS, 1, "s"), EFI_OUT_OF_RESOURCES);
    CHECK_ST(SETV("Fill001", &vg, A_BS | A_APP, 1, data), EFI_OUT_OF_RESOURCES);

    /* deleting makes room again; records after it move down intact */
    CHECK_ST(SETV("Fill005", &vg, A_BS, 0, NULL), EFI_SUCCESS);
    CHECK_EQ(remaining(A_BS), rec);
    memset(data, 0x77, 1000);
    CHECK_ST(SETV("New", &vg, A_BS, 1000, data), EFI_SUCCESS);  /* "New" = 8 bytes */
    CHECK_EQ(remaining(A_BS), rec - REC(8, 1000));
    for (i = 1; i < n; i++)
        if (i != 5)
            CHECK(fill_intact(i, 1000, 1000, 0));
    CHECK(fill_intact(0, 1000 + r, 1000, 0xEE));
    {
        static UINT8 b[1024];
        UINTN sz = sizeof b;
        CHECK_ST(g_rt.GetVariable(W("New"), &vg, NULL, &sz, b), EFI_SUCCESS);
        CHECK(sz == 1000 && b[0] == 0x77 && b[999] == 0x77);
    }

    /* shrinking frees space */
    CHECK_ST(SETV("Fill001", &vg, A_BS, 1, "\1"), EFI_SUCCESS);
    CHECK_EQ(remaining(A_BS), rec - REC(8, 1000) + rec - REC(16, 1));
    CHECK(fill_intact(1, 1, 1, 0));
    CHECK(fill_intact(2, 1000, 1000, 0));
}

static void test_ebs(void)
{
    static ent_t e[64];
    CHAR16 name[64];
    EFI_GUID g;
    UINTN sz;
    UINT64 m, r, x;
    int n;

    rt_init();
    CHECK_ST(SETV("BsOnly", &vg, A_BS, 1, "b"), EFI_SUCCESS);
    CHECK_ST(SETV("Vol", &vg, A_BS | A_RT, 1, "v"), EFI_SUCCESS);
    CHECK_ST(SETV("Nv", &vg, A_ALL, 1, "n"), EFI_SUCCESS);
    CHECK_ST(SETV("BsLast", &vg, A_NV | A_BS, 1, "z"), EFI_SUCCESS);
    rt_exit_boot_services();

    /* boot-services-only variables disappear */
    CHECK_NOVAR("BsOnly", &vg);
    CHECK_NOVAR("BsLast", &vg);
    CHECK_VAR("Vol", &vg, A_BS | A_RT, "v", 1);
    CHECK_VAR("Nv", &vg, A_ALL, "n", 1);
    CHECK_VAR("PlatformLangCodes", &gv, A_BS | A_RT, "en-US", 6);
    n = enumerate(e, 64);
    CHECK_EQ(n, 9);
    CHECK_EQ(has(e, n, W("BsOnly"), &vg), 0);
    CHECK_EQ(has(e, n, W("BsLast"), &vg), 0);
    CHECK_EQ(has(e, n, W("Vol"), &vg), 1);
    memcpy(name, W("BsOnly"), 14);
    g = vg;
    sz = sizeof name;
    CHECK_ST(g_rt.GetNextVariableName(&sz, name, &g), EFI_INVALID_PARAMETER);
    memcpy(name, W("Nv"), 6);
    CHECK_ST(g_rt.GetNextVariableName(&sz, name, &g), EFI_NOT_FOUND);  /* only BsLast follows */
    memcpy(name, W("Vol"), 8);
    CHECK_ST(g_rt.GetNextVariableName(&sz, name, &g), EFI_SUCCESS);
    CHECK(!memcmp(name, W("Nv"), 6));

    /* hidden variables cannot be recreated or deleted */
    CHECK_ST(SETV("BsOnly", &vg, A_BS, 1, "x"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("BsOnly", &vg, A_ALL, 1, "x"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("BsOnly", &vg, 0, 0, NULL), EFI_INVALID_PARAMETER);

    /* volatile variables are read-only at runtime */
    CHECK_ST(SETV("Vol", &vg, A_BS | A_RT, 1, "w"), EFI_WRITE_PROTECTED);
    CHECK_ST(SETV("Vol", &vg, A_BS | A_RT, 0, NULL), EFI_WRITE_PROTECTED);
    CHECK_VAR("Vol", &vg, A_BS | A_RT, "v", 1);
    CHECK_ST(SETV("SecureBoot", &gv, A_BS | A_RT, 1, "\1"), EFI_WRITE_PROTECTED);

    /* non-volatile runtime variables stay writable */
    CHECK_ST(SETV("Nv", &vg, A_ALL, 2, "nn"), EFI_SUCCESS);
    CHECK_ST(SETV("Nv", &vg, A_ALL | A_APP, 1, "X"), EFI_SUCCESS);
    CHECK_VAR("Nv", &vg, A_ALL, "nnX", 3);
    CHECK_ST(SETV("PlatformLang", &gv, A_ALL, 6, "de-DE"), EFI_SUCCESS);
    CHECK_VAR("PlatformLang", &gv, A_ALL, "de-DE", 6);

    /* new variables need NV + RT */
    CHECK_ST(SETV("New", &vg, A_BS | A_RT, 1, "x"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("New", &vg, A_NV | A_BS, 1, "x"), EFI_INVALID_PARAMETER);
    CHECK_ST(SETV("New", &vg, A_BS, 1, "x"), EFI_INVALID_PARAMETER);
    CHECK_NOVAR("New", &vg);
    CHECK_ST(SETV("New", &vg, A_ALL, 3, "new"), EFI_SUCCESS);
    CHECK_VAR("New", &vg, A_ALL, "new", 3);
    CHECK_ST(SETV("Nv", &vg, A_ALL, 0, NULL), EFI_SUCCESS);
    CHECK_NOVAR("Nv", &vg);

    CHECK_ST(g_rt.QueryVariableInfo(A_BS, &m, &r, &x), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.QueryVariableInfo(A_NV | A_BS, &m, &r, &x), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.QueryVariableInfo(A_BS | A_RT, &m, &r, &x), EFI_SUCCESS);
    CHECK_ST(g_rt.QueryVariableInfo(A_ALL, &m, &r, &x), EFI_SUCCESS);
}

/* -------------------------------------------------------------- time ---- */
static EFI_TIME mkt(int Y, int M, int D, int h, int m, int s)
{
    EFI_TIME t;

    memset(&t, 0, sizeof t);
    t.Year = (UINT16)Y;
    t.Month = (UINT8)M;
    t.Day = (UINT8)D;
    t.Hour = (UINT8)h;
    t.Minute = (UINT8)m;
    t.Second = (UINT8)s;
    t.TimeZone = EFI_UNSPECIFIED_TIMEZONE;
    return t;
}

static INT64 tsecs(const EFI_TIME *t)
{
    struct tm tm;

    memset(&tm, 0, sizeof tm);
    tm.tm_year = t->Year - 1900;
    tm.tm_mon = t->Month - 1;
    tm.tm_mday = t->Day;
    tm.tm_hour = t->Hour;
    tm.tm_min = t->Minute;
    tm.tm_sec = t->Second;
    return (INT64)timegm(&tm);
}

#define CHECK_YMDHMS(t, Y, M, D, h, mi, s) do { CHECK_EQ((t).Year, Y); CHECK_EQ((t).Month, M); \
    CHECK_EQ((t).Day, D); CHECK_EQ((t).Hour, h); CHECK_EQ((t).Minute, mi); CHECK_EQ((t).Second, s); } while (0)

static EFI_TIME now(void)
{
    EFI_TIME t;

    memset(&t, 0xCC, sizeof t);
    CHECK_ST(g_rt.GetTime(&t, NULL), EFI_SUCCESS);
    return t;
}

static void test_time_fallback(void)
{
    EFI_TIME t, u;
    EFI_TIME_CAPABILITIES c;
    BOOLEAN en, pend;
    INT64 d;

    rt_unit_cmos_present = 0;
    rt_init();
    CHECK_ST(g_rt.GetTime(NULL, &c), EFI_INVALID_PARAMETER);
    memset(&c, 0xAA, sizeof c);
    CHECK_ST(g_rt.GetTime(&t, &c), EFI_SUCCESS);
    CHECK(t.Year == 2026 && t.Month == 1 && t.Day == 1 && t.Hour == 0 && t.Minute == 0 && t.Second < 5);
    CHECK(t.Nanosecond < 1000000000u);
    CHECK_EQ((UINT16)t.TimeZone, EFI_UNSPECIFIED_TIMEZONE);
    CHECK_EQ(t.Daylight, 0);
    CHECK_EQ(c.Resolution, 1);
    CHECK_EQ(c.Accuracy, 50000000);
    CHECK_EQ(c.SetsToZero, 0);

    CHECK_ST(g_rt.GetWakeupTime(NULL, &pend, &t), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.GetWakeupTime(&en, NULL, &t), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.GetWakeupTime(&en, &pend, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.GetWakeupTime(&en, &pend, &t), EFI_UNSUPPORTED);
    CHECK_ST(g_rt.SetWakeupTime(TRUE, &t), EFI_UNSUPPORTED);
    CHECK_ST(g_rt.SetWakeupTime(FALSE, NULL), EFI_UNSUPPORTED);

    /* SetTime validation */
    CHECK_ST(g_rt.SetTime(NULL), EFI_INVALID_PARAMETER);
#define BAD(...) do { u = mkt(__VA_ARGS__); CHECK_ST(g_rt.SetTime(&u), EFI_INVALID_PARAMETER); } while (0)
    BAD(1899, 12, 31, 0, 0, 0);
    BAD(10000, 1, 1, 0, 0, 0);
    BAD(2026, 0, 1, 0, 0, 0);
    BAD(2026, 13, 1, 0, 0, 0);
    BAD(2026, 1, 0, 0, 0, 0);
    BAD(2026, 4, 31, 0, 0, 0);
    BAD(2027, 2, 29, 0, 0, 0);
    BAD(2100, 2, 29, 0, 0, 0);
    BAD(2026, 1, 1, 24, 0, 0);
    BAD(2026, 1, 1, 0, 60, 0);
    BAD(2026, 1, 1, 0, 0, 60);
#undef BAD
    u = mkt(2026, 1, 1, 0, 0, 0);
    u.Nanosecond = 1000000000u;
    CHECK_ST(g_rt.SetTime(&u), EFI_INVALID_PARAMETER);
    u = mkt(2026, 1, 1, 0, 0, 0);
    u.TimeZone = 1441;
    CHECK_ST(g_rt.SetTime(&u), EFI_INVALID_PARAMETER);
    u.TimeZone = -1441;
    CHECK_ST(g_rt.SetTime(&u), EFI_INVALID_PARAMETER);
    u.TimeZone = 0;
    u.Daylight = 4;
    CHECK_ST(g_rt.SetTime(&u), EFI_INVALID_PARAMETER);
    t = now();
    CHECK(t.Year == 2026 && t.Month == 1 && t.Day == 1);   /* failed calls changed nothing */

    /* valid dates, including leap days and dates before 1970 */
    u = mkt(2028, 2, 29, 12, 0, 0);
    CHECK_ST(g_rt.SetTime(&u), EFI_SUCCESS);
    t = now();
    CHECK(t.Year == 2028 && t.Month == 2 && t.Day == 29 && t.Hour == 12);
    u = mkt(2000, 2, 29, 1, 2, 3);
    CHECK_ST(g_rt.SetTime(&u), EFI_SUCCESS);
    t = now();
    CHECK(t.Year == 2000 && t.Month == 2 && t.Day == 29 && t.Hour == 1 && t.Minute == 2);
    u = mkt(1900, 1, 1, 0, 0, 0);
    CHECK_ST(g_rt.SetTime(&u), EFI_SUCCESS);
    t = now();
    CHECK(t.Year == 1900 && t.Month == 1 && t.Day == 1 && t.Hour == 0 && t.Minute == 0 && t.Second <= 1);
    u = mkt(9999, 12, 31, 23, 59, 0);
    CHECK_ST(g_rt.SetTime(&u), EFI_SUCCESS);
    t = now();
    CHECK(t.Year == 9999 && t.Month == 12 && t.Day == 31 && t.Hour == 23 && t.Minute == 59);

    /* the clock keeps running from the value set, across a year boundary */
    u = mkt(2027, 12, 31, 23, 59, 59);
    u.TimeZone = -300;
    u.Daylight = EFI_TIME_ADJUST_DAYLIGHT | EFI_TIME_IN_DAYLIGHT;
    CHECK_ST(g_rt.SetTime(&u), EFI_SUCCESS);
    t = now();
    d = tsecs(&t) - tsecs(&u);
    CHECK(d >= 0 && d <= 1);
    CHECK_EQ((UINT16)t.TimeZone, (UINT16)-300);
    CHECK_EQ(t.Daylight, 3);
    usleep(1100000);
    t = now();
    d = tsecs(&t) - tsecs(&u);
    CHECK(d >= 1 && d <= 2);
    CHECK(t.Year == 2028 && t.Month == 1 && t.Day == 1 && t.Hour == 0 && t.Minute == 0);
    CHECK(t.Nanosecond < 1000000000u);
    u = now();
    CHECK(tsecs(&u) > tsecs(&t) || u.Nanosecond != t.Nanosecond);
}

static void cmos_set(UINT8 b, UINT8 sec, UINT8 min, UINT8 hour, UINT8 day, UINT8 mon, UINT8 yr, UINT8 cent)
{
    memset(rt_unit_cmos, 0, sizeof rt_unit_cmos);
    rt_unit_cmos[0x0A] = 0x26;
    rt_unit_cmos[0x0B] = b;
    rt_unit_cmos[0x0D] = 0x80;
    rt_unit_cmos[0x00] = sec;
    rt_unit_cmos[0x02] = min;
    rt_unit_cmos[0x04] = hour;
    rt_unit_cmos[0x07] = day;
    rt_unit_cmos[0x08] = mon;
    rt_unit_cmos[0x09] = yr;
    rt_unit_cmos[0x32] = cent;
    rt_unit_cmos_present = 1;
}

static void test_time_cmos(void)
{
    EFI_TIME t, u;
    UINT64 t0;

    /* BCD, 24 h */
    cmos_set(0x02, 0x45, 0x30, 0x13, 0x28, 0x11, 0x26, 0x20);
    rt_init();
    t = now();
    CHECK_YMDHMS(t, 2026, 11, 28, 13, 30, 45);
    CHECK_EQ(t.Nanosecond, 0);
    CHECK_EQ((UINT16)t.TimeZone, EFI_UNSPECIFIED_TIMEZONE);
    rt_unit_cmos[0x00] = 0x46;              /* the RTC is read on every call */
    t = now();
    CHECK_EQ(t.Second, 46);

    /* SetTime keeps an offset to the RTC */
    u = mkt(2026, 11, 28, 14, 30, 46);
    u.TimeZone = 60;
    CHECK_ST(g_rt.SetTime(&u), EFI_SUCCESS);
    t = now();
    CHECK_YMDHMS(t, 2026, 11, 28, 14, 30, 46);
    CHECK_EQ(t.TimeZone, 60);
    rt_unit_cmos[0x00] = 0x50;
    t = now();
    CHECK_YMDHMS(t, 2026, 11, 28, 14, 30, 50);

    /* an update in progress that never ends: bounded wait, then read anyway */
    rt_unit_cmos[0x0A] = 0xA6;
    t0 = rdtsc();
    t = now();
    CHECK(rdtsc() - t0 < g_tsc_hz / 2);
    CHECK_EQ(t.Second, 50);
    rt_unit_cmos[0x0A] = 0x26;

    /* the RTC goes bad after boot */
    rt_unit_cmos[0x08] = 0x13;
    CHECK_ST(g_rt.GetTime(&t, NULL), EFI_DEVICE_ERROR);
    CHECK_ST(g_rt.SetTime(&u), EFI_DEVICE_ERROR);

    /* binary, 12 h */
    cmos_set(0x04, 5, 7, 0x80 | 1, 3, 2, 24, 20);
    rt_init();
    t = now();
    CHECK_YMDHMS(t, 2024, 2, 3, 13, 7, 5);
    rt_unit_cmos[0x04] = 12;                /* 12 AM */
    t = now();
    CHECK_EQ(t.Hour, 0);
    rt_unit_cmos[0x04] = 0x80 | 12;         /* 12 PM */
    t = now();
    CHECK_EQ(t.Hour, 12);
    rt_unit_cmos[0x04] = 11;
    t = now();
    CHECK_EQ(t.Hour, 11);
    rt_unit_cmos[0x04] = 0;                 /* hour 0 does not exist in 12 h mode */
    CHECK_ST(g_rt.GetTime(&t, NULL), EFI_DEVICE_ERROR);

    /* BCD, 12 h */
    cmos_set(0x00, 0x59, 0x59, 0x91, 0x31, 0x12, 0x99, 0x19);
    rt_init();
    t = now();
    CHECK_YMDHMS(t, 1999, 12, 31, 23, 59, 59);
    rt_unit_cmos[0x04] = 0x92;              /* 12 PM */
    t = now();
    CHECK_EQ(t.Hour, 12);
    rt_unit_cmos[0x04] = 0x12;              /* 12 AM */
    t = now();
    CHECK_EQ(t.Hour, 0);

    /* no usable century register: 70..99 = 19xx, 00..69 = 20xx */
    cmos_set(0x06, 0, 0, 0, 1, 1, 5, 0);
    rt_init();
    t = now();
    CHECK_YMDHMS(t, 2005, 1, 1, 0, 0, 0);
    rt_unit_cmos[0x09] = 70;
    t = now();
    CHECK_EQ(t.Year, 1970);
    rt_unit_cmos[0x32] = 0xFF;
    rt_unit_cmos[0x09] = 69;
    t = now();
    CHECK_EQ(t.Year, 2069);

    /* garbage at boot: fall back to the TSC clock */
    cmos_set(0x02, 0x00, 0x00, 0x00, 0x01, 0x13, 0x26, 0x20);
    rt_init();
    t = now();
    CHECK(t.Year == 2026 && t.Month == 1 && t.Day == 1 && t.Hour == 0);
    rt_unit_cmos[0x08] = 0x05;              /* not consulted any more */
    t = now();
    CHECK(t.Year == 2026 && t.Month == 1 && t.Day == 1 && t.Hour == 0);

    rt_unit_cmos_present = 0;
    rt_init();
    t = now();
    CHECK(t.Year == 2026 && t.Month == 1 && t.Day == 1);
}

/* ---------------------------------------------------------- misc ---- */
static void test_misc(void)
{
    UINT32 h = 0, rtype = 0;
    UINT64 max = 0;

    rt_init();
    CHECK_ST(g_rt.GetNextHighMonotonicCount(NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.GetNextHighMonotonicCount(&h), EFI_SUCCESS);
    CHECK_EQ(h, 1);
    CHECK_ST(g_rt.GetNextHighMonotonicCount(&h), EFI_SUCCESS);
    CHECK_EQ(h, 2);
    CHECK_ST(g_rt.UpdateCapsule(NULL, 0, 0), EFI_UNSUPPORTED);
    CHECK_ST(g_rt.QueryCapsuleCapabilities(NULL, 0, &max, &rtype), EFI_UNSUPPORTED);
}

static void test_reset(void)
{
    CHAR16 msg[] = u"bye";
    CHAR16 empty[] = u"";

    rt_init();
    unit_log_reset();
    EXPECT_HALT(g_rt.ResetSystem(EfiResetWarm, EFI_SUCCESS, sizeof msg, msg));
    CHECK(strstr(unit_log, "ResetSystem(1, SUCCESS): bye\n") != NULL);
    CHECK(strstr(unit_log, "Resetting the system (warm)") != NULL);

    unit_log_reset();
    EXPECT_HALT(g_rt.ResetSystem(EfiResetCold, EFI_DEVICE_ERROR, 0, NULL));
    CHECK(strstr(unit_log, "ResetSystem(0, DEVICE_ERROR)\n") != NULL);
    CHECK(strstr(unit_log, "Resetting the system (cold)") != NULL);

    unit_log_reset();                       /* "by" without a terminator: not printed */
    EXPECT_HALT(g_rt.ResetSystem(EfiResetShutdown, EFI_SUCCESS, 4, msg));
    CHECK(strstr(unit_log, "ResetSystem(2, SUCCESS)\n") != NULL);
    CHECK(strstr(unit_log, "Resetting") == NULL);

    unit_log_reset();
    EXPECT_HALT(g_rt.ResetSystem(EfiResetPlatformSpecific, EFI_SUCCESS, sizeof empty, empty));
    CHECK(strstr(unit_log, "ResetSystem(3, SUCCESS)\n") != NULL);
    CHECK(strstr(unit_log, "(cold)") != NULL);

    unit_log_reset();
    EXPECT_HALT(rt_reset(9));
    CHECK(strstr(unit_log, "Resetting the system (cold)") != NULL);
    unit_log_reset();
    EXPECT_HALT(rt_reset(EfiResetShutdown));
    CHECK_EQ(unit_log_len, 0);
}

/* -------------------------------------------------- virtual mode ---- */
/* Copies every readable page of [lo, hi) to the same offset in alias. */
static int copy_image(UINT8 *alias, UINT64 lo, UINT64 hi)
{
    FILE *f = fopen("/proc/self/maps", "r");
    int fd = open("/proc/self/mem", O_RDONLY), n = 0;
    char line[512];

    if (!f || fd < 0) {
        if (f)
            fclose(f);
        if (fd >= 0)
            close(fd);
        return -1;
    }
    while (fgets(line, sizeof line, f)) {
        unsigned long s, e;
        char perm[8];

        if (sscanf(line, "%lx-%lx %7s", &s, &e, perm) != 3 || perm[0] != 'r' || e <= lo || s >= hi)
            continue;
        if (s < lo)
            s = lo;
        if (e > hi)
            e = hi;
        if (pread(fd, alias + (s - lo), e - s, (off_t)s) != (ssize_t)(e - s)) {
            n = -1;
            break;
        }
        n++;
    }
    fclose(f);
    close(fd);
    return n;
}

static void test_svam(void)
{
    static UINT8 mapbuf[5 * 48] __attribute__((aligned(8)));
    static ent_t e[64];
    const UINT64 lo = (UINT64)(UINTN)__executable_start & ~0xFFFULL;
    const UINT64 hi = ((UINT64)(UINTN)_end + 0xFFF) & ~0xFFFULL;
    const UINT64 xva = 0xFFFFFFFF80000000ULL;
    EFI_MEMORY_DESCRIPTOR *d[5];
    EFI_RUNTIME_SERVICES orig, before;
    CHAR16 *vendor = W("FakeVendor");
    UINT8 *plain, *extra, *alias;
    UINT64 delta;
    UINT32 hc;
    void *p, **pp, **po;
    int i;

    plain = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    extra = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    alias = mmap(NULL, hi - lo, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(plain != MAP_FAILED && extra != MAP_FAILED && alias != MAP_FAILED);
    if (plain == MAP_FAILED || extra == MAP_FAILED || alias == MAP_FAILED)
        return;
    delta = (UINT64)(UINTN)alias - lo;
#define VA(x) ((void *)(UINTN)((UINT64)(UINTN)(x) + delta))

    for (i = 0; i < 5; i++)
        d[i] = (EFI_MEMORY_DESCRIPTOR *)(mapbuf + 48 * i);
    *d[0] = (EFI_MEMORY_DESCRIPTOR){ .Type = EfiConventionalMemory, .PhysicalStart = (UINT64)(UINTN)plain,
                                     .VirtualStart = 0x100000000ULL, .NumberOfPages = 1, .Attribute = 0xF };
    *d[1] = (EFI_MEMORY_DESCRIPTOR){ .Type = EfiRuntimeServicesCode, .PhysicalStart = lo,
                                     .VirtualStart = (UINT64)(UINTN)alias, .NumberOfPages = (hi - lo) / 4096,
                                     .Attribute = EFI_MEMORY_RUNTIME | 0x8 };
    *d[2] = (EFI_MEMORY_DESCRIPTOR){ .Type = EfiRuntimeServicesData, .PhysicalStart = (UINT64)(UINTN)extra,
                                     .VirtualStart = xva, .NumberOfPages = 2, .Attribute = EFI_MEMORY_RUNTIME | 0x8 };
    *d[3] = (EFI_MEMORY_DESCRIPTOR){ .Type = EfiReservedMemoryType, .PhysicalStart = 0x1000,
                                     .VirtualStart = 0x1000, .NumberOfPages = 1, .Attribute = 0 };
    *d[4] = (EFI_MEMORY_DESCRIPTOR){ .Type = EfiBootServicesData, .PhysicalStart = 0x2000,
                                     .VirtualStart = 0x2000, .NumberOfPages = 1, .Attribute = 0xF };

    rt_init();
    CHECK_ST(SETV("Keep", &vg, A_ALL, 4, "keep"), EFI_SUCCESS);
    CHECK_ST(SETV("BsOnly", &vg, A_BS, 1, "b"), EFI_SUCCESS);
    g_st.FirmwareVendor = vendor;
    g_st.ConfigurationTable = (void *)plain;
    table_crc(&g_st.Hdr, sizeof g_st);
    orig = g_rt;

    /* ConvertPointer outside SetVirtualAddressMap */
    p = NULL;
    CHECK_ST(g_rt.ConvertPointer(0, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.ConvertPointer(EFI_OPTIONAL_PTR, &p), EFI_SUCCESS);
    CHECK(p == NULL);
    CHECK_ST(g_rt.ConvertPointer(0, &p), EFI_INVALID_PARAMETER);
    p = extra;
    CHECK_ST(g_rt.ConvertPointer(0, &p), EFI_UNSUPPORTED);
    CHECK(p == extra);

    /* only after ExitBootServices, and only with a sane map */
    CHECK_ST(g_rt.SetVirtualAddressMap(sizeof mapbuf, 48, 1, d[0]), EFI_UNSUPPORTED);
    rt_exit_boot_services();
    CHECK_ST(g_rt.SetVirtualAddressMap(sizeof mapbuf, 48, 1, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.SetVirtualAddressMap(sizeof mapbuf, 48, 2, d[0]), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.SetVirtualAddressMap(5 * 32, 32, 1, d[0]), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.SetVirtualAddressMap(sizeof mapbuf - 8, 48, 1, d[0]), EFI_INVALID_PARAMETER);
    CHECK_ST(g_rt.SetVirtualAddressMap(sizeof mapbuf, 0, 1, d[0]), EFI_INVALID_PARAMETER);

    /* the services' own code and data must be in runtime ranges */
    d[1]->Attribute = 0x8;
    CHECK_ST(g_rt.SetVirtualAddressMap(sizeof mapbuf, 48, 1, d[0]), EFI_NO_MAPPING);
    d[1]->Attribute = EFI_MEMORY_RUNTIME | 0x8;
    d[1]->NumberOfPages = 1;
    CHECK_ST(g_rt.SetVirtualAddressMap(sizeof mapbuf, 48, 1, d[0]), EFI_NO_MAPPING);
    d[1]->NumberOfPages = (hi - lo) / 4096;
    CHECK_ST(g_rt.SetVirtualAddressMap(48, 48, 1, d[0]), EFI_NO_MAPPING);
    CHECK_EQ(vac_calls, 0);
    CHECK(!memcmp(&g_rt, &orig, sizeof g_rt));
    p = extra;
    CHECK_ST(g_rt.ConvertPointer(0, &p), EFI_UNSUPPORTED);  /* the failed map was not kept */

    /* the real switch; VIRTUAL_ADDRESS_CHANGE handlers can use ConvertPointer */
    cp_in[0] = extra + 100;         cp_disp[0] = 0;
    cp_in[1] = plain + 8;           cp_disp[1] = 0;                 /* not a runtime range */
    cp_in[2] = NULL;                cp_disp[2] = EFI_OPTIONAL_PTR;
    cp_in[3] = NULL;                cp_disp[3] = 0;
    cp_in[4] = (void *)&g_rt;       cp_disp[4] = 0;
    cp_in[5] = extra + 8191;        cp_disp[5] = 0;
    CHECK_ST(g_rt.SetVirtualAddressMap(sizeof mapbuf, 48, 1, d[0]), EFI_SUCCESS);
    CHECK_EQ(vac_calls, 1);
    CHECK(during_gettime == (void *)orig.GetTime);         /* notifies run before the table moves */
    CHECK_ST(cp_st[0], EFI_SUCCESS);
    CHECK_EQ((UINT64)(UINTN)cp_out[0], xva + 100);
    CHECK_ST(cp_st[1], EFI_NOT_FOUND);
    CHECK(cp_out[1] == plain + 8);
    CHECK_ST(cp_st[2], EFI_SUCCESS);
    CHECK(cp_out[2] == NULL);
    CHECK_ST(cp_st[3], EFI_INVALID_PARAMETER);
    CHECK_ST(cp_st[4], EFI_SUCCESS);
    CHECK(cp_out[4] == VA(&g_rt));
    CHECK_ST(cp_st[5], EFI_SUCCESS);
    CHECK_EQ((UINT64)(UINTN)cp_out[5], xva + 8191);

    /* the table was patched in place */
    for (pp = (void **)&g_rt.GetTime, po = (void **)&orig.GetTime; pp <= (void **)&g_rt.QueryVariableInfo; pp++, po++)
        CHECK(*pp == VA(*po));
    CHECK_EQ(g_rt.Hdr.Signature, EFI_RUNTIME_SERVICES_SIGNATURE);
    CHECK(crc_ok(&g_rt, sizeof g_rt));
    CHECK(g_st.RuntimeServices == VA(&g_rt));
    CHECK(g_st.FirmwareVendor == VA(vendor));
    CHECK(g_st.ConfigurationTable == (void *)plain);
    CHECK(crc_ok(&g_st, sizeof g_st));

    /* only once; ConvertPointer only during the call */
    before = g_rt;
    CHECK_ST(orig.SetVirtualAddressMap(sizeof mapbuf, 48, 1, d[0]), EFI_UNSUPPORTED);
    CHECK_EQ(vac_calls, 1);
    CHECK(!memcmp(&g_rt, &before, sizeof g_rt));
    p = extra;
    CHECK_ST(orig.ConvertPointer(0, &p), EFI_UNSUPPORTED);

    /* no console output once the OS owns the address space */
    unit_log_reset();
    unit_out_reset();
    EXPECT_HALT(orig.ResetSystem(EfiResetCold, EFI_SUCCESS, 0, NULL));
    CHECK_EQ(unit_log_len, 0);
    CHECK_EQ(unit_out_len, 0);

    /* Call the converted pointers: they run a copy of the image at the new
     * address, which works only if the code is position-independent and
     * keeps its state in the image (the copy's state is separate). */
    i = copy_image(alias, lo, hi);
    CHECK(i > 0);
    if (i <= 0)
        return;
    CHECK_VAR("Keep", &vg, A_ALL, "keep", 4);
    CHECK_NOVAR("BsOnly", &vg);
    CHECK_ST(SETV("Moved", &vg, A_ALL, 3, "abc"), EFI_SUCCESS);
    CHECK_VAR("Moved", &vg, A_ALL, "abc", 3);
    CHECK_ST(SETV("Keep", &vg, A_ALL | A_APP, 1, "!"), EFI_SUCCESS);
    CHECK_VAR("Keep", &vg, A_ALL, "keep!", 5);
    CHECK_EQ(enumerate(e, 64), 9);
    CHECK_EQ(has(e, 9, W("Moved"), &vg), 1);
    CHECK(remaining(A_ALL) > 0);
    {
        UINT8 b[8];
        UINTN n = sizeof b;
        CHECK_ST(orig.GetVariable(W("Moved"), &vg, NULL, &n, b), EFI_NOT_FOUND);  /* original store */
        n = sizeof b;
        CHECK_ST(orig.GetVariable(W("Keep"), &vg, NULL, &n, b), EFI_SUCCESS);
        CHECK_EQ(n, 4);
    }
    {
        EFI_TIME t = now();
        CHECK(t.Year == 2026 && t.Month == 1 && t.Day == 1);
    }
    CHECK_ST(g_rt.GetNextHighMonotonicCount(&hc), EFI_SUCCESS);
    CHECK_EQ(hc, 1);
    CHECK_ST(g_rt.SetVirtualAddressMap(sizeof mapbuf, 48, 1, d[0]), EFI_UNSUPPORTED);
    p = extra;
    CHECK_ST(g_rt.ConvertPointer(0, &p), EFI_UNSUPPORTED);
    CHECK_EQ(vac_calls, 1);
    CHECK_EQ(unit_log_len, 0);
#undef VA
}

int main(void)
{
    unit_setup_bs();
    rt_init();
    test_table();
    test_preload();
    test_set();
    test_enum();
    test_query();
    test_full();
    test_ebs();
    test_time_fallback();
    test_time_cmos();
    test_misc();
    test_reset();
    test_svam();
    return unit_report();
}
