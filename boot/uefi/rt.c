/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * rt.c - UEFI Runtime Services: time (CMOS RTC or TSC fallback), a RAM
 * variable store, SetVirtualAddressMap/ConvertPointer and ResetSystem.
 *
 * Everything the runtime services touch lives in RTDATA (.data.rt, inside the
 * image that mem.c reports as EfiRuntimeServicesCode); the code is PIC, so it
 * keeps working at the virtual address the OS picks. After
 * SetVirtualAddressMap nothing here touches .bss (g_tsc_hz, the UART globals,
 * kprintf), which is a separate runtime range the OS may map elsewhere or
 * not at all. The variable store holds offsets only, never pointers.
 */
#include "stub.h"

EFI_RUNTIME_SERVICES g_rt RTDATA;

#define ATTR_ACCESS (EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS)
#define ATTR_NV_BS_RT (EFI_VARIABLE_NON_VOLATILE | ATTR_ACCESS)
#define ATTR_AUTH (EFI_VARIABLE_AUTHENTICATED_WRITE_ACCESS | EFI_VARIABLE_TIME_BASED_AUTHENTICATED_WRITE_ACCESS | \
                   EFI_VARIABLE_ENHANCED_AUTHENTICATED_ACCESS)
#define ATTR_KNOWN (ATTR_NV_BS_RT | EFI_VARIABLE_HARDWARE_ERROR_RECORD | ATTR_AUTH | EFI_VARIABLE_APPEND_WRITE)

#define VAR_ARENA   16384u
#define VAR_MAX_REC 8192u
#define VAR_NONE    0xFFFFFFFFu
#define VAR_RO      1u

typedef struct {
    UINT32 total;               /* record size incl. header, 8-aligned */
    UINT32 attr;
    UINT32 name_size;           /* bytes incl. the terminating NUL */
    UINT32 data_size;
    UINT32 flags;
    UINT32 pad;
    EFI_GUID guid;
} var_hdr_t;                    /* followed by name, data, padding */

_Static_assert(sizeof(var_hdr_t) == 40, "var_hdr_t");

static UINT8 var_store[VAR_ARENA] RTDATA __attribute__((aligned(8)));

static struct {
    UINT32 used;                /* bytes of var_store in use */
    UINT32 runtime;             /* ExitBootServices has been called */
    UINT32 virt;                /* SetVirtualAddressMap has been called */
    UINT32 cmos;                /* a CMOS RTC answered at rt_init */
    const UINT8 *map;           /* virtual map, only during SetVirtualAddressMap */
    UINTN map_size, desc_size;
    UINT64 hz;                  /* TSC frequency */
    UINT64 tsc0;                /* TSC at rt_init */
    INT64 offset;               /* SetTime adjustment, seconds */
    INT16 tz;
    UINT8 daylight;
    UINT32 mono_high;
} rs RTDATA;

/* ------------------------------------------------------------ helpers ---- */
static UINT64 rt_hz(void)
{
    if (!rs.runtime && g_tsc_hz)
        rs.hz = g_tsc_hz;
    return rs.hz ? rs.hz : 1600000000ULL;
}

#ifndef UNIT_TEST
static void rt_delay_us(UINT64 us)
{
    UINT64 t0 = rdtsc(), t = rt_hz() / 1000000 * us;

    while (rdtsc() - t0 < t)
        cpu_relax();
}
#endif

static UINT32 name_bytes(const CHAR16 *s)
{
    UINT32 n = 0;

    while (s[n] && n < VAR_MAX_REC)
        n++;
    return (n + 1) * 2;
}

static var_hdr_t *rec(UINT32 off)
{
    return (var_hdr_t *)(var_store + off);
}

static CHAR16 *rec_name(var_hdr_t *h)
{
    return (CHAR16 *)(h + 1);
}

static UINT8 *rec_data(var_hdr_t *h)
{
    return (UINT8 *)(h + 1) + h->name_size;
}

static UINT32 rec_size(UINT32 name_size, UINT64 data_size)
{
    UINT64 n = (sizeof(var_hdr_t) + name_size + data_size + 7) & ~7ULL;
    return n > VAR_MAX_REC ? VAR_MAX_REC + 8 : (UINT32)n;
}

static int visible(const var_hdr_t *h)
{
    return !rs.runtime || (h->attr & EFI_VARIABLE_RUNTIME_ACCESS);
}

/* Offset of the variable, VAR_NONE if absent or hidden at runtime. */
static UINT32 find_var(const CHAR16 *name, const EFI_GUID *guid)
{
    UINT32 ns = name_bytes(name), off;

    for (off = 0; off < rs.used; off += rec(off)->total) {
        var_hdr_t *h = rec(off);
        if (h->name_size == ns && guid_eq(&h->guid, guid) && !memcmp(rec_name(h), name, ns))
            return visible(h) ? off : VAR_NONE;
    }
    return VAR_NONE;
}

/* Grows or shrinks the record at off to new_total bytes, moving the records after it. */
static void resize_rec(UINT32 off, UINT32 new_total)
{
    UINT32 old_total = rec(off)->total, end = off + old_total;

    memmove(var_store + off + new_total, var_store + end, rs.used - end);
    rs.used = rs.used - old_total + new_total;
    rec(off)->total = new_total;
}

static void delete_rec(UINT32 off)
{
    UINT32 total = rec(off)->total;

    memmove(var_store + off, var_store + off + total, rs.used - off - total);
    rs.used -= total;
    memset(var_store + rs.used, 0, total);
}

static void pad_rec(var_hdr_t *h)
{
    UINT32 n = (UINT32)sizeof(var_hdr_t) + h->name_size + h->data_size;
    memset((UINT8 *)h + n, 0, h->total - n);
}

/* ---------------------------------------------------------- variables ---- */
static EFI_STATUS EFIAPI rt_get_variable(CHAR16 *Name, EFI_GUID *Guid, UINT32 *Attributes, UINTN *DataSize,
                                         void *Data)
{
    UINT32 off;
    var_hdr_t *h;

    if (!Name || !Guid || !DataSize)
        return EFI_INVALID_PARAMETER;
    if (!Name[0])
        return EFI_NOT_FOUND;
    off = find_var(Name, Guid);
    if (off == VAR_NONE)
        return EFI_NOT_FOUND;
    h = rec(off);
    if (*DataSize < h->data_size) {
        *DataSize = h->data_size;
        if (Attributes)
            *Attributes = h->attr;
        return EFI_BUFFER_TOO_SMALL;
    }
    if (!Data)
        return EFI_INVALID_PARAMETER;
    memcpy(Data, rec_data(h), h->data_size);
    *DataSize = h->data_size;
    if (Attributes)
        *Attributes = h->attr;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI rt_get_next_variable_name(UINTN *NameSize, CHAR16 *Name, EFI_GUID *Guid)
{
    UINTN i, max;
    UINT32 off;
    var_hdr_t *h;

    if (!NameSize || !Name || !Guid)
        return EFI_INVALID_PARAMETER;
    max = *NameSize / 2;
    for (i = 0; i < max && Name[i]; i++)
        ;
    if (i == max)
        return EFI_INVALID_PARAMETER;       /* no terminator inside the buffer */
    if (!Name[0]) {
        off = 0;
    } else {
        off = find_var(Name, Guid);
        if (off == VAR_NONE)
            return EFI_INVALID_PARAMETER;
        off += rec(off)->total;
    }
    while (off < rs.used && !visible(rec(off)))
        off += rec(off)->total;
    if (off >= rs.used)
        return EFI_NOT_FOUND;
    h = rec(off);
    if (*NameSize < h->name_size) {
        *NameSize = h->name_size;
        return EFI_BUFFER_TOO_SMALL;
    }
    memcpy(Name, rec_name(h), h->name_size);
    memcpy(Guid, &h->guid, sizeof *Guid);
    *NameSize = h->name_size;
    return EFI_SUCCESS;
}

static EFI_STATUS add_var(const CHAR16 *name, const EFI_GUID *guid, UINT32 attr, UINT32 flags, UINTN size,
                          const void *data)
{
    UINT32 ns = name_bytes(name), total = rec_size(ns, size);
    var_hdr_t *h;

    if (total > VAR_MAX_REC)
        return EFI_INVALID_PARAMETER;
    if (total > VAR_ARENA - rs.used)
        return EFI_OUT_OF_RESOURCES;
    h = rec(rs.used);
    h->total = total;
    h->attr = attr;
    h->name_size = ns;
    h->data_size = (UINT32)size;
    h->flags = flags;
    h->pad = 0;
    memcpy(&h->guid, guid, sizeof *guid);
    memcpy(rec_name(h), name, ns);
    memcpy(rec_data(h), data, size);
    pad_rec(h);
    rs.used += total;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI rt_set_variable(CHAR16 *Name, EFI_GUID *Guid, UINT32 Attr, UINTN DataSize, void *Data)
{
    UINT32 off, ns, total;
    var_hdr_t *h;

    if (!Name || !Name[0] || !Guid)
        return EFI_INVALID_PARAMETER;
    if (DataSize && !Data)
        return EFI_INVALID_PARAMETER;
    if (Attr & ~(UINT32)ATTR_KNOWN)
        return EFI_INVALID_PARAMETER;
    if (Attr & ATTR_AUTH)
        return EFI_UNSUPPORTED;             /* no authenticated variables */
    if ((Attr & ATTR_ACCESS) == EFI_VARIABLE_RUNTIME_ACCESS)
        return EFI_INVALID_PARAMETER;
    if ((Attr & EFI_VARIABLE_HARDWARE_ERROR_RECORD) && (Attr & ATTR_NV_BS_RT) != ATTR_NV_BS_RT)
        return EFI_INVALID_PARAMETER;
    ns = name_bytes(Name);
    if (DataSize > VAR_MAX_REC || rec_size(ns, DataSize) > VAR_MAX_REC)
        return EFI_INVALID_PARAMETER;

    off = find_var(Name, Guid);
    if (off == VAR_NONE) {
        if (rs.runtime) {
            /* A boot-services-only variable with this name is hidden, not absent. */
            for (off = 0; off < rs.used; off += rec(off)->total) {
                h = rec(off);
                if (h->name_size == ns && guid_eq(&h->guid, Guid) && !memcmp(rec_name(h), Name, ns))
                    return EFI_INVALID_PARAMETER;
            }
        }
        if (!DataSize && (Attr & EFI_VARIABLE_APPEND_WRITE))
            return EFI_SUCCESS;
        if (!DataSize || !(Attr & ATTR_ACCESS))
            return EFI_NOT_FOUND;
        if (rs.runtime && (Attr & (EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_RUNTIME_ACCESS)) !=
                              (EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_RUNTIME_ACCESS))
            return EFI_INVALID_PARAMETER;
        return add_var(Name, Guid, Attr & ~(UINT32)EFI_VARIABLE_APPEND_WRITE, 0, DataSize, Data);
    }

    h = rec(off);
    if (h->flags & VAR_RO)
        return EFI_WRITE_PROTECTED;
    if (rs.runtime && !(h->attr & EFI_VARIABLE_NON_VOLATILE))
        return EFI_WRITE_PROTECTED;
    if ((Attr & ATTR_ACCESS) && (Attr & ~(UINT32)EFI_VARIABLE_APPEND_WRITE) != h->attr)
        return EFI_INVALID_PARAMETER;
    if ((!(Attr & EFI_VARIABLE_APPEND_WRITE) && !DataSize) || !(Attr & ATTR_ACCESS)) {
        delete_rec(off);
        return EFI_SUCCESS;
    }
    if (Attr & EFI_VARIABLE_APPEND_WRITE) {
        UINT32 old = h->data_size;

        if (!DataSize)
            return EFI_SUCCESS;
        if (DataSize > VAR_MAX_REC - old || rec_size(ns, old + DataSize) > VAR_MAX_REC)
            return EFI_INVALID_PARAMETER;
        total = rec_size(ns, old + DataSize);
        if (total > h->total && total - h->total > VAR_ARENA - rs.used)
            return EFI_OUT_OF_RESOURCES;
        resize_rec(off, total);
        h = rec(off);
        memcpy(rec_data(h) + old, Data, DataSize);
        h->data_size = old + (UINT32)DataSize;
    } else {
        total = rec_size(ns, DataSize);
        if (total > h->total && total - h->total > VAR_ARENA - rs.used)
            return EFI_OUT_OF_RESOURCES;
        resize_rec(off, total);
        h = rec(off);
        memcpy(rec_data(h), Data, DataSize);
        h->data_size = (UINT32)DataSize;
    }
    pad_rec(h);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI rt_query_variable_info(UINT32 Attr, UINT64 *MaxStorage, UINT64 *Remaining, UINT64 *MaxSize)
{
    if (!MaxStorage || !Remaining || !MaxSize || !Attr)
        return EFI_INVALID_PARAMETER;
    Attr &= ~(UINT32)EFI_VARIABLE_APPEND_WRITE;
    if ((Attr & ~(UINT32)ATTR_KNOWN) || (Attr & ATTR_AUTH) ||
        !(Attr & (ATTR_NV_BS_RT | EFI_VARIABLE_HARDWARE_ERROR_RECORD)))
        return EFI_UNSUPPORTED;
    if ((Attr & ATTR_ACCESS) == EFI_VARIABLE_RUNTIME_ACCESS)
        return EFI_INVALID_PARAMETER;
    if ((Attr & EFI_VARIABLE_HARDWARE_ERROR_RECORD) && !(Attr & EFI_VARIABLE_NON_VOLATILE))
        return EFI_INVALID_PARAMETER;
    if (rs.runtime && !(Attr & EFI_VARIABLE_RUNTIME_ACCESS))
        return EFI_INVALID_PARAMETER;
    *MaxStorage = VAR_ARENA;
    *Remaining = VAR_ARENA - rs.used;
    *MaxSize = VAR_MAX_REC - sizeof(var_hdr_t);
    return EFI_SUCCESS;
}

/* --------------------------------------------------------------- time ---- */
#ifdef UNIT_TEST
UINT8 rt_unit_cmos[128];
int rt_unit_cmos_present;

static UINT8 cmos_read(UINT8 reg)
{
    return rt_unit_cmos_present ? rt_unit_cmos[reg & 0x7F] : 0xFF;
}
#else
static UINT8 cmos_read(UINT8 reg)
{
    outb(0x70, reg);
    return inb(0x71);
}
#endif

#define FALLBACK_DAYS 20454     /* 2026-01-01, days since 1970-01-01 */

static INT64 days_from_civil(INT64 y, UINT32 m, UINT32 d)
{
    INT64 era;
    UINT32 yoe, doy, doe;

    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = (UINT32)(y - era * 400);
    doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (INT64)doe - 719468;
}

static void civil_from_days(INT64 z, UINT32 *y, UINT32 *m, UINT32 *d)
{
    INT64 era;
    UINT32 doe, yoe, doy, mp;

    z += 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = (UINT32)(z - era * 146097);
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = (UINT32)((INT64)yoe + era * 400 + (*m <= 2));
}

static UINT32 days_in_month(UINT32 y, UINT32 m)
{
    static const UINT8 dim[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0))
        return 29;
    return dim[m - 1];
}

static int time_valid(const EFI_TIME *t)
{
    return t->Year >= 1900 && t->Year <= 9999 && t->Month >= 1 && t->Month <= 12 && t->Day >= 1 &&
           t->Day <= days_in_month(t->Year, t->Month) && t->Hour < 24 && t->Minute < 60 && t->Second < 60 &&
           t->Nanosecond < 1000000000u &&
           (t->TimeZone == EFI_UNSPECIFIED_TIMEZONE || (t->TimeZone >= -1440 && t->TimeZone <= 1440)) &&
           !(t->Daylight & ~(EFI_TIME_ADJUST_DAYLIGHT | EFI_TIME_IN_DAYLIGHT));
}

static INT64 time_to_secs(const EFI_TIME *t)
{
    return days_from_civil(t->Year, t->Month, t->Day) * 86400 + t->Hour * 3600 + t->Minute * 60 + t->Second;
}

static void secs_to_time(INT64 s, EFI_TIME *t)
{
    INT64 days = s / 86400, rem = s % 86400;
    UINT32 y, m, d;

    if (rem < 0) {
        rem += 86400;
        days--;
    }
    civil_from_days(days, &y, &m, &d);
    t->Year = (UINT16)y;
    t->Month = (UINT8)m;
    t->Day = (UINT8)d;
    t->Hour = (UINT8)(rem / 3600);
    t->Minute = (UINT8)(rem / 60 % 60);
    t->Second = (UINT8)(rem % 60);
}

static UINT8 from_bcd(UINT8 v)
{
    return (UINT8)((v & 0x0F) + (v >> 4) * 10);
}

/* Reads the RTC into seconds since 1970; 0 if it does not answer sensibly. */
static int cmos_secs(INT64 *out)
{
    UINT8 r[7], r2[7], b;
    EFI_TIME t;
    int tries, i;
    UINT64 t0;

    for (tries = 0;; tries++) {
        t0 = rdtsc();
        while ((cmos_read(0x0A) & 0x80) && rdtsc() - t0 < rt_hz() / 100)
            cpu_relax();
        r[0] = cmos_read(0x00);
        r[1] = cmos_read(0x02);
        r[2] = cmos_read(0x04);
        r[3] = cmos_read(0x07);
        r[4] = cmos_read(0x08);
        r[5] = cmos_read(0x09);
        r[6] = cmos_read(0x32);
        r2[0] = cmos_read(0x00);
        r2[1] = cmos_read(0x02);
        r2[2] = cmos_read(0x04);
        r2[3] = cmos_read(0x07);
        r2[4] = cmos_read(0x08);
        r2[5] = cmos_read(0x09);
        r2[6] = cmos_read(0x32);
        if (!memcmp(r, r2, sizeof r))
            break;
        if (tries == 3)
            return 0;
    }
    b = cmos_read(0x0B);
    if (b == 0xFF)
        return 0;
    {
        UINT8 pm = r[2] & 0x80;
        r[2] &= 0x7F;
        if (!(b & 0x04))
            for (i = 0; i < 7; i++)
                r[i] = from_bcd(r[i]);
        if (!(b & 0x02)) {
            if (r[2] < 1 || r[2] > 12)
                return 0;
            r[2] %= 12;
            if (pm)
                r[2] += 12;
        }
    }
    memset(&t, 0, sizeof t);
    t.Second = r[0];
    t.Minute = r[1];
    t.Hour = r[2];
    t.Day = r[3];
    t.Month = r[4];
    if (r[6] >= 19 && r[6] <= 99)
        t.Year = (UINT16)(r[6] * 100 + r[5]);
    else
        t.Year = (UINT16)(r[5] < 70 ? 2000 + r[5] : 1900 + r[5]);
    t.TimeZone = EFI_UNSPECIFIED_TIMEZONE;
    if (r[5] > 99 || !time_valid(&t))
        return 0;
    *out = time_to_secs(&t);
    return 1;
}

/* Current time before the SetTime offset: seconds since 1970 and nanoseconds. */
static int base_secs(INT64 *s, UINT32 *ns)
{
    UINT64 hz = rt_hz(), ticks;

    *ns = 0;
    if (rs.cmos)
        return cmos_secs(s);
    ticks = rdtsc() - rs.tsc0;
    *s = (INT64)FALLBACK_DAYS * 86400 + (INT64)(ticks / hz);
    *ns = (UINT32)((ticks % hz) * 1000000000ULL / hz);
    return 1;
}

static EFI_STATUS EFIAPI rt_get_time(EFI_TIME *Time, EFI_TIME_CAPABILITIES *Cap)
{
    INT64 s;
    UINT32 ns;

    if (!Time)
        return EFI_INVALID_PARAMETER;
    if (!base_secs(&s, &ns))
        return EFI_DEVICE_ERROR;
    memset(Time, 0, sizeof *Time);
    secs_to_time(s + rs.offset, Time);
    Time->Nanosecond = ns;
    Time->TimeZone = rs.tz;
    Time->Daylight = rs.daylight;
    if (Cap) {
        Cap->Resolution = 1;
        Cap->Accuracy = 50000000;           /* 50 ppm */
        Cap->SetsToZero = FALSE;
    }
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI rt_set_time(EFI_TIME *Time)
{
    INT64 s;
    UINT32 ns;

    if (!Time || !time_valid(Time))
        return EFI_INVALID_PARAMETER;
    if (!base_secs(&s, &ns))
        return EFI_DEVICE_ERROR;
    rs.offset = time_to_secs(Time) - s;
    rs.tz = Time->TimeZone;
    rs.daylight = Time->Daylight;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI rt_get_wakeup_time(BOOLEAN *Enabled, BOOLEAN *Pending, EFI_TIME *Time)
{
    if (!Enabled || !Pending || !Time)
        return EFI_INVALID_PARAMETER;
    return EFI_UNSUPPORTED;
}

static EFI_STATUS EFIAPI rt_set_wakeup_time(BOOLEAN Enable, EFI_TIME *Time)
{
    (void)Enable;
    (void)Time;
    return EFI_UNSUPPORTED;
}

/* ------------------------------------------------------ virtual mode ---- */
static int conv_addr(UINT64 a, UINT64 *out)
{
    UINTN off;

    for (off = 0; off + rs.desc_size <= rs.map_size; off += rs.desc_size) {
        const EFI_MEMORY_DESCRIPTOR *d = (const EFI_MEMORY_DESCRIPTOR *)(rs.map + off);
        if ((d->Attribute & EFI_MEMORY_RUNTIME) && a >= d->PhysicalStart &&
            a - d->PhysicalStart < d->NumberOfPages * 4096) {
            *out = a - d->PhysicalStart + d->VirtualStart;
            return 1;
        }
    }
    return 0;
}

static EFI_STATUS EFIAPI rt_convert_pointer(UINTN Disposition, void **Address)
{
    UINT64 v;

    if (!Address)
        return EFI_INVALID_PARAMETER;
    if (!*Address)
        return (Disposition & EFI_OPTIONAL_PTR) ? EFI_SUCCESS : EFI_INVALID_PARAMETER;
    if (!rs.map)
        return EFI_UNSUPPORTED;
    if (!conv_addr((UINT64)(UINTN)*Address, &v))
        return EFI_NOT_FOUND;
    *Address = (void *)(UINTN)v;
    return EFI_SUCCESS;
}

static void conv_ptr(void *pp)
{
    void **p = pp;
    UINT64 v;

    if (*p && conv_addr((UINT64)(UINTN)*p, &v))
        *p = (void *)(UINTN)v;
}

static EFI_STATUS EFIAPI rt_set_virtual_address_map(UINTN MapSize, UINTN DescSize, UINT32 Version,
                                                    EFI_MEMORY_DESCRIPTOR *Map)
{
    static const EFI_GUID vac = GUID_EVT_VAC;
    void **p;
    UINT64 v;

    if (!rs.runtime || rs.virt)
        return EFI_UNSUPPORTED;
    if (!Map || Version != EFI_MEMORY_DESCRIPTOR_VERSION || DescSize < sizeof(EFI_MEMORY_DESCRIPTOR) ||
        MapSize % DescSize)
        return EFI_INVALID_PARAMETER;
    rs.map = (const UINT8 *)Map;
    rs.map_size = MapSize;
    rs.desc_size = DescSize;
    /* Everything the services will use afterwards must have a virtual address. */
    for (p = (void **)&g_rt.GetTime; p <= (void **)&g_rt.QueryVariableInfo; p++) {
        if (!conv_addr((UINT64)(UINTN)*p, &v))
            goto no_mapping;
    }
    if (!conv_addr((UINT64)(UINTN)&g_rt, &v) || !conv_addr((UINT64)(UINTN)var_store, &v) ||
        !conv_addr((UINT64)(UINTN)&rs, &v))
        goto no_mapping;

    signal_group(&vac);
#ifndef UNIT_TEST
    if (conv_addr(warmboot_jump_address(), &v)) {
        static const UINT8 version = 1;

        warmboot_map(v);
        if (warmboot_ready() &&
            EFI_ERROR(add_var(u"LiberNTWarmBoot", &warmboot_guid, ATTR_ACCESS, VAR_RO, 1, &version)))
            kputs("warmboot: could not publish the restart capability\n");
    }
#endif
    for (p = (void **)&g_rt.GetTime; p <= (void **)&g_rt.QueryVariableInfo; p++)
        conv_ptr(p);
    table_crc(&g_rt.Hdr, sizeof g_rt);
    conv_ptr(&g_st.FirmwareVendor);
    conv_ptr(&g_st.ConfigurationTable);
    conv_ptr(&g_st.RuntimeServices);
    table_crc(&g_st.Hdr, sizeof g_st);
    rs.map = NULL;
    rs.map_size = rs.desc_size = 0;
    rs.virt = 1;
    return EFI_SUCCESS;

no_mapping:
    rs.map = NULL;
    rs.map_size = rs.desc_size = 0;
    return EFI_NO_MAPPING;
}

/* ------------------------------------------------------------- misc ---- */
static EFI_STATUS EFIAPI rt_get_next_high_mono(UINT32 *High)
{
    if (!High)
        return EFI_INVALID_PARAMETER;
    *High = ++rs.mono_high;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI rt_update_capsule(void **Caps, UINTN Count, EFI_PHYSICAL_ADDRESS Sg)
{
    (void)Caps;
    (void)Count;
    (void)Sg;
    return EFI_UNSUPPORTED;
}

static EFI_STATUS EFIAPI rt_query_capsule_caps(void **Caps, UINTN Count, UINT64 *MaxSize, UINT32 *ResetType)
{
    (void)Caps;
    (void)Count;
    (void)MaxSize;
    (void)ResetType;
    return EFI_UNSUPPORTED;
}

NORETURN void rt_reset(UINT32 type)
{
    if (type > EfiResetPlatformSpecific)
        type = EfiResetCold;
    if (!rs.virt) {
        UINT64 t0 = rdtsc();

        if (type != EfiResetShutdown)
            kprintf("Resetting the system (%s)...\n", type == EfiResetWarm ? "warm" : "cold");
        while (!uart_tx_empty() && rdtsc() - t0 < rt_hz() / 50)
            cpu_relax();
        if (!rs.runtime)
            ps4_emc_reset(type);
        if (type == EfiResetShutdown)
            halt_forever();                 /* prints "System halted." */
    }
#ifdef UNIT_TEST
    halt_forever();
#else
    if (type != EfiResetShutdown) {
        struct __attribute__((packed)) { UINT16 limit; UINT64 base; } idt = {0, 0};
        int i;

        outb(0xCF9, 0x02);                  /* PCI reset control: hard reset */
        rt_delay_us(10);
        outb(0xCF9, 0x06);
        rt_delay_us(50000);
        for (i = 0; i < 10000 && (inb(0x64) & 0x02); i++)
            rt_delay_us(10);
        outb(0x64, 0xFE);                   /* i8042: pulse the reset line */
        rt_delay_us(50000);
        __asm__ volatile("lidt %0; int3" : : "m"(idt));     /* triple fault */
    }
    for (;;)
        __asm__ volatile("cli; hlt");
#endif
}

static void EFIAPI rt_reset_system(UINT32 Type, EFI_STATUS Status, UINTN DataSize, void *Data)
{
#ifndef UNIT_TEST
    if (Type == EfiResetPlatformSpecific && rs.virt && warmboot_reset(Status, DataSize, Data))
        return;
#endif
    if (!rs.virt) {
        const CHAR16 *s = Data;
        UINTN i, n = DataSize / 2;

        for (i = 0; s && i < n && s[i]; i++)
            ;
        if (s && i < n && i)
            kprintf("ResetSystem(%u, %s): %pW\n", Type, st_str(Status), s);
        else
            kprintf("ResetSystem(%u, %s)\n", Type, st_str(Status));
    }
    rt_reset(Type);
}

/* ---------------------------------------------------------------- init ---- */
void rt_exit_boot_services(void)
{
    rt_hz();
    rs.runtime = 1;
}

static void preload(const CHAR16 *name, UINT32 attr, UINT32 flags, UINTN size, const void *data)
{
    static const EFI_GUID global = GUID_GLOBAL_VAR;

    if (EFI_ERROR(add_var(name, &global, attr, flags, size, data)))
        kprintf("ERROR: rt: cannot preload variable %pW\n", name);
}

void rt_init(void)
{
    static const UINT8 zero8[8], one = 1;
    INT64 s;

    memset(&g_rt, 0, sizeof g_rt);
    g_rt.Hdr.Signature = EFI_RUNTIME_SERVICES_SIGNATURE;
    g_rt.Hdr.Revision = EFI_SPECIFICATION_REVISION;
    g_rt.Hdr.HeaderSize = sizeof g_rt;
    g_rt.GetTime = rt_get_time;
    g_rt.SetTime = rt_set_time;
    g_rt.GetWakeupTime = rt_get_wakeup_time;
    g_rt.SetWakeupTime = rt_set_wakeup_time;
    g_rt.SetVirtualAddressMap = rt_set_virtual_address_map;
    g_rt.ConvertPointer = rt_convert_pointer;
    g_rt.GetVariable = rt_get_variable;
    g_rt.GetNextVariableName = rt_get_next_variable_name;
    g_rt.SetVariable = rt_set_variable;
    g_rt.GetNextHighMonotonicCount = rt_get_next_high_mono;
    g_rt.ResetSystem = rt_reset_system;
    g_rt.UpdateCapsule = rt_update_capsule;
    g_rt.QueryCapsuleCapabilities = rt_query_capsule_caps;
    g_rt.QueryVariableInfo = rt_query_variable_info;
    table_crc(&g_rt.Hdr, sizeof g_rt);

    memset(&rs, 0, sizeof rs);
    memset(var_store, 0, sizeof var_store);
    rs.tsc0 = rdtsc();
    rs.tz = EFI_UNSPECIFIED_TIMEZONE;
    rt_hz();
    if (cmos_read(0x0A) != 0xFF || cmos_read(0x0B) != 0xFF || cmos_read(0x0D) != 0xFF)
        rs.cmos = (UINT32)cmos_secs(&s);
    DBG("rt: %s\n", rs.cmos ? "CMOS RTC present" : "no CMOS RTC, TSC-based time from 2026-01-01");

    preload(u"PlatformLangCodes", ATTR_ACCESS, VAR_RO, sizeof "en-US", "en-US");
    preload(u"PlatformLang", ATTR_NV_BS_RT, 0, sizeof "en-US", "en-US");
    preload(u"LangCodes", ATTR_ACCESS, VAR_RO, sizeof "eng", "eng");
    preload(u"Lang", ATTR_NV_BS_RT, 0, sizeof "eng", "eng");
    preload(u"SecureBoot", ATTR_ACCESS, VAR_RO, 1, zero8);
    preload(u"SetupMode", ATTR_ACCESS, VAR_RO, 1, &one);
    preload(u"OsIndicationsSupported", ATTR_ACCESS, VAR_RO, 8, zero8);
}
