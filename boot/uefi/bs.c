/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * bs.c - UEFI boot services: system table, handle/protocol database,
 * events/timers/TPL, configuration tables and ExitBootServices.
 * Memory services live in mem.c, image services in image.c.
 */
#include "stub.h"

const EFI_GUID gLoadedImageGuid = GUID_LOADED_IMAGE, gLoadedImageDpGuid = GUID_LOADED_IMAGE_DP,
    gDevicePathGuid = GUID_DEVICE_PATH, gBlockIoGuid = GUID_BLOCK_IO, gDiskIoGuid = GUID_DISK_IO,
    gDriverBindingGuid = GUID_DRIVER_BINDING, gPartitionInfoGuid = GUID_PARTITION_INFO,
    gSfsGuid = GUID_SFS, gFileInfoGuid = GUID_FILE_INFO, gFsInfoGuid = GUID_FS_INFO,
    gFsLabelGuid = GUID_FS_LABEL, gTextInGuid = GUID_TEXT_IN, gTextOutGuid = GUID_TEXT_OUT,
    gSerialIoGuid = GUID_SERIAL_IO;
static const EFI_GUID ebs_group = GUID_EVT_EBS, vac_group = GUID_EVT_VAC;

EFI_SYSTEM_TABLE g_st;
EFI_BOOT_SERVICES g_bs;
EFI_TPL g_tpl = TPL_APPLICATION;
static EFI_CONFIGURATION_TABLE g_cfg[32];

/* Trace one call; marks calls that arrive after ExitBootServices. */
#define T(fmt, ...)  DBG("%s" fmt, g_bs_active ? "BS: " : "BS (after ExitBootServices!): ", ##__VA_ARGS__)
#define T2(fmt, ...) DBG2("BS: " fmt, ##__VA_ARGS__)

/* Names of well-known protocol GUIDs for the debug trace. */
static const EFI_GUID known_guids[] = {
    GUID_LOADED_IMAGE, GUID_LOADED_IMAGE_DP, GUID_DEVICE_PATH, GUID_SFS, GUID_TEXT_IN, GUID_TEXT_OUT,
    GUID_SERIAL_IO, GUID_ACPI20, GUID_ACPI10, GUID_SMBIOS, GUID_SMBIOS3, GUID_BLOCK_IO, GUID_DISK_IO,
    GUID_DRIVER_BINDING, GUID_PARTITION_INFO,
    {0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}},
    {0xdd9e7534, 0x7762, 0x4698, {0x8c, 0x14, 0xf5, 0x85, 0x17, 0xa6, 0x25, 0xaa}},
    {0xa19832b9, 0xac25, 0x11d3, {0x9a, 0x2d, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}},
    {0x56ec3091, 0x954c, 0x11d2, {0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}},
    {0x4006c0c1, 0xfcb3, 0x403e, {0x99, 0x6d, 0x4a, 0x6c, 0x87, 0x24, 0xe0, 0x6d}},
    {0x8b843e20, 0x8132, 0x4852, {0x90, 0xcc, 0x55, 0x1a, 0x4e, 0x4a, 0x7f, 0x1c}},
    {0x05ad34ba, 0x6f02, 0x4214, {0x95, 0x2e, 0x4d, 0xa0, 0x39, 0x8e, 0x2b, 0xb9}},
};
static const char known_names[] =
    "LoadedImage\0LoadedImageDevicePath\0DevicePath\0SimpleFileSystem\0SimpleTextIn\0SimpleTextOut\0"
    "SerialIo\0ACPI20\0ACPI10\0SMBIOS\0SMBIOS3\0BlockIo\0DiskIo\0DriverBinding\0PartitionInfo\0GraphicsOutput\0SimpleTextInEx\0"
    "SimpleNetwork\0LoadFile\0LoadFile2\0DevicePathToText\0DxeServicesTable\0";

static void trace_guid(const char *fn, EFI_HANDLE h, const EFI_GUID *g, EFI_STATUS st)
{
    const char *n = known_names;

    if (!g_debug)
        return;
    T("%s(%p, ", fn, h);
    for (UINTN i = 0; g && i < ARRAY_SIZE(known_guids); i++, n += strlen(n) + 1) {
        if (guid_eq(g, &known_guids[i])) {
            kprintf("%s) -> %s\n", n, st_str(st));
            return;
        }
    }
    kprintf("%pG) -> %s\n", g, st_str(st));
}

UINT32 crc32(const void *data, UINTN len)
{
    const UINT8 *p = data;
    UINT32 c = 0xFFFFFFFF;

    while (len--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320 & -(c & 1));
    }
    return ~c;
}

void table_crc(EFI_TABLE_HEADER *h, UINTN size)
{
    h->CRC32 = 0;
    h->CRC32 = crc32(h, size);
}

/* ------------------------------------------------- handle database ---- */

#define MAX_HANDLES  64
#define MAX_PROTOS   8
#define HANDLE_MAGIC 0x6C646E48U        /* "Hndl" */
#define MAX_NOTIFY   16
#define NOTIFY_MAGIC 0x6669744EU        /* "Ntif" */
#define NOTIFY_Q     16
#define MAX_OPENS    256
#define OPEN_MAGIC   0x6E654F50U        /* "POen" */

typedef struct {
    EFI_GUID guid;
    void *iface;
} proto_t;

typedef struct {
    UINT32 magic, n;
    proto_t p[MAX_PROTOS];
} handle_t;

typedef struct {                        /* RegisterProtocolNotify() registration */
    UINT32 magic, head, tail;
    EFI_GUID guid;
    EFI_EVENT ev;
    EFI_HANDLE q[NOTIFY_Q];
} notify_t;

typedef struct {
    UINT32 magic;
    EFI_HANDLE handle, agent, controller;
    EFI_GUID protocol;
    UINT32 attributes, count;
} open_t;

static handle_t g_handles[MAX_HANDLES];
static UINTN g_next_handle;
static notify_t g_notify[MAX_NOTIFY];
static open_t g_opens[MAX_OPENS];

int handle_valid(EFI_HANDLE h)
{
    UINTN off = (UINTN)h - (UINTN)g_handles;
    return h && off < sizeof(g_handles) && off % sizeof(handle_t) == 0 && ((handle_t *)h)->magic == HANDLE_MAGIC;
}

static proto_t *proto_on(handle_t *h, const EFI_GUID *g)
{
    for (UINT32 i = 0; i < h->n; i++)
        if (guid_eq(&h->p[i].guid, g))
            return &h->p[i];
    return NULL;
}

void *handle_find(EFI_HANDLE h, const EFI_GUID *g)
{
    proto_t *p = handle_valid(h) && g ? proto_on(h, g) : NULL;
    return p ? p->iface : NULL;
}

static void notify_install(EFI_HANDLE h, const EFI_GUID *g)
{
    for (UINTN i = 0; i < MAX_NOTIFY; i++) {
        notify_t *r = &g_notify[i];
        if (r->magic != NOTIFY_MAGIC || !guid_eq(&r->guid, g))
            continue;
        if (r->tail - r->head < NOTIFY_Q)
            r->q[r->tail++ % NOTIFY_Q] = h;
        efi_signal_event(r->ev);
    }
}

/* Next queued handle of a registration that still carries the protocol. */
static EFI_HANDLE notify_peek(notify_t *r)
{
    while (r->head != r->tail) {
        EFI_HANDLE h = r->q[r->head % NOTIFY_Q];
        if (handle_valid(h) && proto_on(h, &r->guid))
            return h;
        r->head++;
    }
    return NULL;
}

static notify_t *notify_valid(void *reg)
{
    UINTN off = (UINTN)reg - (UINTN)g_notify;
    notify_t *r = reg;
    return off < sizeof(g_notify) && off % sizeof(notify_t) == 0 && r->magic == NOTIFY_MAGIC ? r : NULL;
}

static EFI_STATUS install(EFI_HANDLE *hp, const EFI_GUID *g, void *iface)
{
    handle_t *h = *hp;

    if (h) {
        if (!handle_valid(h) || proto_on(h, g))
            return EFI_INVALID_PARAMETER;
        if (h->n == MAX_PROTOS)
            return EFI_OUT_OF_RESOURCES;
    } else {
        for (UINTN i = 0; i < MAX_HANDLES && !h; i++) {
            handle_t *c = &g_handles[(g_next_handle + i) % MAX_HANDLES];
            if (c->magic != HANDLE_MAGIC) {
                h = c;
                g_next_handle = (g_next_handle + i + 1) % MAX_HANDLES;
            }
        }
        if (!h) {
            kputs("ERROR: out of UEFI handles\n");
            return EFI_OUT_OF_RESOURCES;
        }
        h->magic = HANDLE_MAGIC;
        h->n = 0;
        *hp = h;
    }
    h->p[h->n].guid = *g;
    h->p[h->n++].iface = iface;
    notify_install(h, g);
    return EFI_SUCCESS;
}

static EFI_STATUS uninstall(EFI_HANDLE hh, const EFI_GUID *g, void *iface)
{
    handle_t *h = hh;
    proto_t *p;

    if (!handle_valid(h) || !g)
        return EFI_INVALID_PARAMETER;
    p = proto_on(h, g);
    if (!p || p->iface != iface)
        return EFI_NOT_FOUND;
    for (UINTN i = 0; i < MAX_OPENS; i++)
        if (g_opens[i].magic == OPEN_MAGIC && g_opens[i].handle == hh && guid_eq(&g_opens[i].protocol, g))
            g_opens[i].magic = 0;
    memmove(p, p + 1, (UINTN)(h->p + h->n - (p + 1)) * sizeof(*p));
    if (!--h->n)
        h->magic = 0;           /* the last protocol is gone: destroy the handle */
    return EFI_SUCCESS;
}

EFI_STATUS EFIAPI efi_install_protocol(EFI_HANDLE *h, EFI_GUID *g, UINT32 type, void *iface)
{
    EFI_STATUS st = !h || !g || type ? EFI_INVALID_PARAMETER : install(h, g, iface);
    trace_guid("InstallProtocolInterface", h ? *h : NULL, g, st);
    return st;
}

EFI_STATUS EFIAPI efi_uninstall_protocol(EFI_HANDLE h, EFI_GUID *g, void *iface)
{
    EFI_STATUS st = uninstall(h, g, iface);
    trace_guid("UninstallProtocolInterface", h, g, st);
    return st;
}

static EFI_STATUS EFIAPI reinstall_protocol(EFI_HANDLE h, EFI_GUID *g, void *old, void *new)
{
    proto_t *p = handle_valid(h) && g ? proto_on(h, g) : NULL;
    EFI_STATUS st = !handle_valid(h) || !g ? EFI_INVALID_PARAMETER : !p || p->iface != old ? EFI_NOT_FOUND : 0;

    if (!st) {
        p->iface = new;
        notify_install(h, g);
    }
    trace_guid("ReinstallProtocolInterface", h, g, st);
    return st;
}

static UINTN dp_bytes(const EFI_DEVICE_PATH *dp)
{
    return dp ? dp_size(dp) : 0;
}

static EFI_STATUS EFIAPI install_multiple(EFI_HANDLE *hp, ...)
{
    __builtin_ms_va_list ap;
    EFI_GUID *g[MAX_PROTOS];
    void *ifc[MAX_PROTOS];
    UINTN n = 0, done = 0;
    EFI_HANDLE orig;
    EFI_STATUS st = EFI_SUCCESS;

    if (!hp)
        return EFI_INVALID_PARAMETER;
    __builtin_ms_va_start(ap, hp);
    for (;;) {
        EFI_GUID *gg = __builtin_va_arg(ap, EFI_GUID *);
        if (!gg)
            break;
        if (n == MAX_PROTOS) {
            st = EFI_OUT_OF_RESOURCES;
            break;
        }
        g[n] = gg;
        ifc[n++] = __builtin_va_arg(ap, void *);
    }
    __builtin_ms_va_end(ap);
    T("InstallMultipleProtocolInterfaces(%p, %lu protocols)\n", *hp, n);
    if (EFI_ERROR(st))
        return st;

    /* A new handle must not duplicate the device path of an existing one. */
    for (UINTN i = 0; i < n && !*hp; i++) {
        UINTN len;
        if (!guid_eq(g[i], &gDevicePathGuid) || !(len = dp_bytes(ifc[i])))
            continue;
        for (UINTN j = 0; j < MAX_HANDLES; j++) {
            EFI_DEVICE_PATH *d = handle_find(&g_handles[j], &gDevicePathGuid);
            if (d && dp_bytes(d) == len && !memcmp(d, ifc[i], len))
                return EFI_ALREADY_STARTED;
        }
    }
    orig = *hp;
    for (; done < n; done++) {
        st = install(hp, g[done], ifc[done]);
        trace_guid("  install", *hp, g[done], st);
        if (EFI_ERROR(st))
            break;
    }
    if (EFI_ERROR(st)) {
        while (done--)
            uninstall(*hp, g[done], ifc[done]);
        *hp = orig;
    }
    return st;
}

static EFI_STATUS EFIAPI uninstall_multiple(EFI_HANDLE h, ...)
{
    __builtin_ms_va_list ap;
    EFI_GUID *g[MAX_PROTOS];
    void *ifc[MAX_PROTOS];
    UINTN n = 0;
    EFI_STATUS st = EFI_SUCCESS;

    __builtin_ms_va_start(ap, h);
    for (;;) {
        EFI_GUID *gg = __builtin_va_arg(ap, EFI_GUID *);
        if (!gg)
            break;
        if (n == MAX_PROTOS) {
            st = EFI_INVALID_PARAMETER;
            break;
        }
        g[n] = gg;
        ifc[n++] = __builtin_va_arg(ap, void *);
    }
    __builtin_ms_va_end(ap);
    T("UninstallMultipleProtocolInterfaces(%p, %lu protocols)\n", h, n);
    if (EFI_ERROR(st))
        return st;
    /* Validate everything first: removing the last protocol destroys the handle, so a rollback could not work. */
    for (UINTN i = 0; i < n; i++) {
        proto_t *p = handle_valid(h) && g[i] ? proto_on(h, g[i]) : NULL;
        if (!p || p->iface != ifc[i])
            return EFI_INVALID_PARAMETER;
        for (UINTN j = 0; j < i; j++)
            if (guid_eq(g[j], g[i]))
                return EFI_INVALID_PARAMETER;
    }
    for (UINTN i = 0; i < n; i++)
        uninstall(h, g[i], ifc[i]);
    return EFI_SUCCESS;
}

static open_t *open_find(EFI_HANDLE h, const EFI_GUID *g, EFI_HANDLE agent, EFI_HANDLE ctrl)
{
    for (UINTN i = 0; i < MAX_OPENS; i++)
        if (g_opens[i].magic == OPEN_MAGIC && g_opens[i].handle == h &&
            guid_eq(&g_opens[i].protocol, g) && g_opens[i].agent == agent &&
            g_opens[i].controller == ctrl)
            return &g_opens[i];
    return NULL;
}

static EFI_STATUS EFIAPI disconnect_controller(EFI_HANDLE h, EFI_HANDLE drv, EFI_HANDLE child);

static int protocol_attr_valid(UINT32 attr)
{
    return attr == EFI_OPEN_PROTOCOL_BY_HANDLE_PROTOCOL ||
           attr == EFI_OPEN_PROTOCOL_GET_PROTOCOL ||
           attr == EFI_OPEN_PROTOCOL_TEST_PROTOCOL ||
           attr == EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER ||
           attr == EFI_OPEN_PROTOCOL_BY_DRIVER ||
           attr == EFI_OPEN_PROTOCOL_EXCLUSIVE ||
           attr == (EFI_OPEN_PROTOCOL_BY_DRIVER | EFI_OPEN_PROTOCOL_EXCLUSIVE);
}

static int protocol_attr_tracks(UINT32 attr)
{
    return attr & (EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER | EFI_OPEN_PROTOCOL_BY_DRIVER |
                   EFI_OPEN_PROTOCOL_EXCLUSIVE);
}

/* UEFI OpenProtocol() rules between drivers and exclusive openers. An exclusive
 * request disconnects the drivers that hold the protocol BY_DRIVER. */
static EFI_STATUS open_conflict(EFI_HANDLE h, EFI_GUID *g, EFI_HANDLE agent, EFI_HANDLE ctrl, UINT32 attr)
{
    for (UINTN i = 0, tries = 0; i < MAX_OPENS; i++) {
        open_t *q = &g_opens[i];
        int same;

        if (q->magic != OPEN_MAGIC || q->handle != h || !guid_eq(&q->protocol, g))
            continue;
        same = q->agent == agent && q->controller == ctrl && q->attributes == attr;
        if (same && (attr & EFI_OPEN_PROTOCOL_BY_DRIVER))
            return EFI_ALREADY_STARTED;
        if (same)
            continue;
        if (q->attributes & EFI_OPEN_PROTOCOL_EXCLUSIVE)
            return EFI_ACCESS_DENIED;
        if (!(q->attributes & EFI_OPEN_PROTOCOL_BY_DRIVER))
            continue;
        if (!(attr & EFI_OPEN_PROTOCOL_EXCLUSIVE) || tries++ ||
            EFI_ERROR(disconnect_controller(h, q->agent, NULL)))
            return EFI_ACCESS_DENIED;
        i = (UINTN)-1;          /* the table changed: check again */
    }
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI open_protocol(EFI_HANDLE h, EFI_GUID *g, void **iface, EFI_HANDLE agent, EFI_HANDLE ctrl,
                                       UINT32 attr)
{
    proto_t *p = NULL;
    open_t *o;
    EFI_STATUS st;

    if (!handle_valid(h) || !g || (!iface && attr != EFI_OPEN_PROTOCOL_TEST_PROTOCOL) ||
        !protocol_attr_valid(attr) ||
        ((attr & (EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER | EFI_OPEN_PROTOCOL_BY_DRIVER)) &&
         (!handle_valid(agent) || !handle_valid(ctrl))) ||
        ((attr & EFI_OPEN_PROTOCOL_EXCLUSIVE) && !handle_valid(agent))) {
        st = EFI_INVALID_PARAMETER;
    } else {
        p = proto_on(h, g);
        st = p ? EFI_SUCCESS : EFI_UNSUPPORTED;
        if (!st && (attr & (EFI_OPEN_PROTOCOL_BY_DRIVER | EFI_OPEN_PROTOCOL_EXCLUSIVE))) {
            st = open_conflict(h, g, agent, ctrl, attr);
            if (!st && !(p = proto_on(h, g)))
                st = EFI_UNSUPPORTED;   /* a Stop() removed the protocol */
        } else if (!st && protocol_attr_tracks(attr)) {
            for (UINTN i = 0; i < MAX_OPENS; i++) {
                open_t *q = &g_opens[i];
                if (q->magic == OPEN_MAGIC && q->handle == h && guid_eq(&q->protocol, g) &&
                    (q->attributes & EFI_OPEN_PROTOCOL_EXCLUSIVE)) {
                    st = EFI_ACCESS_DENIED;
                    break;
                }
            }
        }
        if (!st && protocol_attr_tracks(attr)) {
            if ((o = open_find(h, g, agent, ctrl))) {
                if (o->attributes != attr)
                    st = EFI_ALREADY_STARTED;
                else
                    o->count++;
            } else {
                for (o = g_opens; o < g_opens + MAX_OPENS && o->magic == OPEN_MAGIC; o++)
                    ;
                if (o == g_opens + MAX_OPENS) {
                    st = EFI_OUT_OF_RESOURCES;
                } else {
                    memset(o, 0, sizeof(*o));
                    o->magic = OPEN_MAGIC;
                    o->handle = h;
                    o->agent = agent;
                    o->controller = ctrl;
                    o->protocol = *g;
                    o->attributes = attr;
                    o->count = 1;
                }
            }
        }
        if (iface && attr != EFI_OPEN_PROTOCOL_TEST_PROTOCOL)
            *iface = p ? p->iface : NULL;
    }
    trace_guid(attr == EFI_OPEN_PROTOCOL_BY_HANDLE_PROTOCOL ? "HandleProtocol" : "OpenProtocol", h, g, st);
    return st;
}

EFI_STATUS EFIAPI efi_handle_protocol(EFI_HANDLE h, EFI_GUID *g, void **iface)
{
    return open_protocol(h, g, iface, NULL, NULL, EFI_OPEN_PROTOCOL_BY_HANDLE_PROTOCOL);
}

static EFI_STATUS EFIAPI close_protocol(EFI_HANDLE h, EFI_GUID *g, EFI_HANDLE agent, EFI_HANDLE ctrl)
{
    open_t *o;
    EFI_STATUS st;

    if (!handle_valid(h) || !g || !handle_valid(agent) || (ctrl && !handle_valid(ctrl))) {
        st = EFI_INVALID_PARAMETER;
    } else if (!proto_on(h, g)) {
        st = EFI_NOT_FOUND;
    } else if ((o = open_find(h, g, agent, ctrl))) {
        if (--o->count == 0)
            o->magic = 0;
        st = EFI_SUCCESS;
    } else {
        st = EFI_NOT_FOUND;
    }
    trace_guid("CloseProtocol", h, g, st);
    return st;
}

/* GET_PROTOCOL and the legacy HandleProtocol path intentionally do not create open records. */
static EFI_STATUS EFIAPI open_protocol_info(EFI_HANDLE h, EFI_GUID *g, void **buf, UINTN *count)
{
    EFI_OPEN_PROTOCOL_INFORMATION_ENTRY *out;
    UINTN n = 0;
    EFI_STATUS st;

    if (!handle_valid(h) || !g || !buf || !count) {
        st = EFI_INVALID_PARAMETER;
    } else if (!proto_on(h, g)) {
        st = EFI_NOT_FOUND;
    } else {
        for (UINTN i = 0; i < MAX_OPENS; i++)
            n += g_opens[i].magic == OPEN_MAGIC && g_opens[i].handle == h &&
                 guid_eq(&g_opens[i].protocol, g);
        st = mm_alloc_pool(EfiBootServicesData, n ? n * sizeof(*out) : 1, (void **)&out);
        if (!st) {
            UINTN k = 0;
            for (UINTN i = 0; i < MAX_OPENS; i++) {
                open_t *o = &g_opens[i];
                if (o->magic != OPEN_MAGIC || o->handle != h || !guid_eq(&o->protocol, g))
                    continue;
                out[k++] = (EFI_OPEN_PROTOCOL_INFORMATION_ENTRY){
                    o->agent, o->controller, o->attributes, o->count
                };
            }
            *buf = out;
            *count = n;
        }
    }
    trace_guid("OpenProtocolInformation", h, g, st);
    return st;
}

static EFI_STATUS EFIAPI protocols_per_handle(EFI_HANDLE hh, EFI_GUID ***buf, UINTN *count)
{
    handle_t *h = hh;
    EFI_STATUS st;

    T("ProtocolsPerHandle(%p)\n", hh);
    if (!handle_valid(h) || !buf || !count)
        return EFI_INVALID_PARAMETER;
    st = mm_alloc_pool(EfiBootServicesData, h->n * sizeof(EFI_GUID *), (void **)buf);
    if (EFI_ERROR(st))
        return st;
    for (UINT32 i = 0; i < h->n; i++)
        (*buf)[i] = &h->p[i].guid;
    *count = h->n;
    return EFI_SUCCESS;
}

/* Collect the handles matching a search; ByRegisterNotify yields at most one. */
static EFI_STATUS collect(UINT32 type, const EFI_GUID *g, void *key, EFI_HANDLE *out, UINTN *n, notify_t **reg)
{
    *n = 0;
    *reg = NULL;
    if (type == ByRegisterNotify) {
        if (!(*reg = notify_valid(key)))
            return EFI_INVALID_PARAMETER;
        if ((out[0] = notify_peek(*reg)))
            *n = 1;
    } else if (type == AllHandles || (type == ByProtocol && g)) {
        for (UINTN i = 0; i < MAX_HANDLES; i++)
            if (g_handles[i].magic == HANDLE_MAGIC && (type == AllHandles || proto_on(&g_handles[i], g)))
                out[(*n)++] = &g_handles[i];
    } else {
        return EFI_INVALID_PARAMETER;
    }
    return *n ? EFI_SUCCESS : EFI_NOT_FOUND;
}

static EFI_STATUS EFIAPI locate_handle(UINT32 type, EFI_GUID *g, void *key, UINTN *size, EFI_HANDLE *buf)
{
    EFI_HANDLE tmp[MAX_HANDLES];
    notify_t *reg;
    UINTN n;
    EFI_STATUS st = size ? collect(type, g, key, tmp, &n, &reg) : EFI_INVALID_PARAMETER;

    if (!EFI_ERROR(st)) {
        if (*size < n * sizeof(EFI_HANDLE)) {
            st = EFI_BUFFER_TOO_SMALL;
        } else if (!buf) {
            st = EFI_INVALID_PARAMETER;
        } else {
            memcpy(buf, tmp, n * sizeof(EFI_HANDLE));
            if (reg)
                reg->head++;
        }
        *size = n * sizeof(EFI_HANDLE);
    }
    trace_guid("LocateHandle", (EFI_HANDLE)(UINTN)type, g, st);
    return st;
}

static EFI_STATUS EFIAPI locate_handle_buffer(UINT32 type, EFI_GUID *g, void *key, UINTN *count, EFI_HANDLE **buf)
{
    EFI_HANDLE tmp[MAX_HANDLES];
    notify_t *reg;
    UINTN n = 0;
    EFI_STATUS st = count && buf ? collect(type, g, key, tmp, &n, &reg) : EFI_INVALID_PARAMETER;

    if (!EFI_ERROR(st))
        st = mm_alloc_pool(EfiBootServicesData, n * sizeof(EFI_HANDLE), (void **)buf);
    if (!EFI_ERROR(st)) {
        memcpy(*buf, tmp, n * sizeof(EFI_HANDLE));
        *count = n;
        if (reg)
            reg->head++;
    } else if (count && buf) {
        *count = 0;
        *buf = NULL;
    }
    trace_guid("LocateHandleBuffer", (EFI_HANDLE)(UINTN)type, g, st);
    return st;
}

static EFI_STATUS EFIAPI locate_protocol(EFI_GUID *g, void *key, void **iface)
{
    EFI_HANDLE tmp[MAX_HANDLES];
    notify_t *reg;
    UINTN n;
    EFI_STATUS st = !g || !iface ? EFI_INVALID_PARAMETER : collect(key ? ByRegisterNotify : ByProtocol, g, key, tmp, &n, &reg);

    if (!EFI_ERROR(st)) {
        *iface = proto_on(tmp[0], g)->iface;
        if (reg)
            reg->head++;
    } else if (iface) {
        *iface = NULL;
        if (st == EFI_INVALID_PARAMETER && g)
            st = EFI_NOT_FOUND;         /* unknown registration */
    }
    trace_guid("LocateProtocol", NULL, g, st);
    return st;
}

static EFI_STATUS EFIAPI register_protocol_notify(EFI_GUID *g, EFI_EVENT ev, void **reg)
{
    notify_t *r;
    EFI_STATUS st = EFI_OUT_OF_RESOURCES;

    if (!g || !reg) {
        st = EFI_INVALID_PARAMETER;
    } else if (!ev) {                   /* UEFI 2.x: unregister */
        r = notify_valid(*reg);
        if (r)
            r->magic = 0;
        st = r ? EFI_SUCCESS : EFI_INVALID_PARAMETER;
    } else {
        for (UINTN i = 0; i < MAX_NOTIFY; i++) {
            r = &g_notify[i];
            if (r->magic == NOTIFY_MAGIC)
                continue;
            memset(r, 0, sizeof(*r));
            r->magic = NOTIFY_MAGIC;
            r->guid = *g;
            r->ev = ev;
            *reg = r;
            st = EFI_SUCCESS;
            break;
        }
    }
    trace_guid("RegisterProtocolNotify", ev, g, st);
    return st;
}

/* Is the first `len` bytes of dp a whole number of nodes equal to prefix? */
static int dp_prefix(const EFI_DEVICE_PATH *dp, const EFI_DEVICE_PATH *prefix, UINTN len)
{
    UINTN off = 0;

    while (off < len) {
        const EFI_DEVICE_PATH *n = (const EFI_DEVICE_PATH *)((const UINT8 *)dp + off);
        if (n->Type == DP_END || dp_len(n) < 4)
            return 0;
        off += dp_len(n);
    }
    return off == len && !memcmp(dp, prefix, len);
}

EFI_STATUS EFIAPI efi_locate_device_path(EFI_GUID *g, EFI_DEVICE_PATH **dpp, EFI_HANDLE *dev)
{
    handle_t *best = NULL;
    UINTN best_len = 0;
    EFI_STATUS st = EFI_NOT_FOUND;

    if (!g || !dpp || !*dpp) {
        st = EFI_INVALID_PARAMETER;
    } else {
        for (UINTN i = 0; i < MAX_HANDLES; i++) {
            handle_t *h = &g_handles[i];
            EFI_DEVICE_PATH *hdp = handle_find(h, &gDevicePathGuid);
            UINTN len;
            if (!hdp || !proto_on(h, g))
                continue;
            len = dp_size(hdp) - 4;
            if ((!best || len > best_len) && dp_prefix(*dpp, hdp, len)) {
                best = h;
                best_len = len;
            }
        }
        if (best) {
            st = dev ? EFI_SUCCESS : EFI_INVALID_PARAMETER;
            if (dev) {
                *dev = best;
                *dpp = (EFI_DEVICE_PATH *)((UINT8 *)*dpp + best_len);
            }
        }
    }
    trace_guid("LocateDevicePath", best, g, st);
    return st;
}

static int driver_selected(EFI_HANDLE image, EFI_HANDLE *filter)
{
    if (!filter)
        return 1;
    for (UINTN i = 0; i < MAX_HANDLES && filter[i]; i++)
        if (filter[i] == image)
            return 1;
    return 0;
}

static EFI_STATUS connect_one(EFI_HANDLE controller, EFI_HANDLE *drivers, EFI_DEVICE_PATH *remaining,
                              UINTN *started)
{
    EFI_STATUS first = EFI_NOT_FOUND;
    UINTN handles = 0;
    EFI_HANDLE stack[MAX_HANDLES];

    for (UINTN i = 0; i < MAX_HANDLES; i++)
        if (g_handles[i].magic == HANDLE_MAGIC &&
            proto_on(&g_handles[i], &gDriverBindingGuid))
            stack[handles++] = &g_handles[i];
    for (UINTN i = 0; i < handles; i++) {
        EFI_DRIVER_BINDING_PROTOCOL *binding = handle_find(stack[i], &gDriverBindingGuid);
        EFI_STATUS st;

        if (!binding || !driver_selected(binding->ImageHandle, drivers))
            continue;
        st = binding->Supported(binding, controller, remaining);
        if (EFI_ERROR(st)) {
            if (first == EFI_NOT_FOUND && st != EFI_UNSUPPORTED && st != EFI_ALREADY_STARTED)
                first = st;
            continue;
        }
        st = binding->Start(binding, controller, remaining);
        if (!EFI_ERROR(st)) {
            (*started)++;
            continue;
        }
        if (st != EFI_UNSUPPORTED && st != EFI_ALREADY_STARTED &&
            (first == EFI_NOT_FOUND || first == EFI_UNSUPPORTED))
            first = st;
    }
    return *started ? EFI_SUCCESS : first;
}

static EFI_STATUS EFIAPI connect_controller(EFI_HANDLE h, EFI_HANDLE *drv, EFI_DEVICE_PATH *rem, BOOLEAN rec)
{
    EFI_HANDLE queue[MAX_HANDLES];
    EFI_DEVICE_PATH *parent_dp;
    UINTN head = 0, tail = 0, started = 0;
    EFI_STATUS st = EFI_SUCCESS;

    T("ConnectController(%p, recursive %u)\n", h, rec);
    if (!handle_valid(h))
        return EFI_INVALID_PARAMETER;
    queue[tail++] = h;
    parent_dp = handle_find(h, &gDevicePathGuid);
    while (head < tail) {
        EFI_HANDLE controller = queue[head++];
        UINTN before = started;
        EFI_STATUS one = connect_one(controller, drv, controller == h ? rem : NULL, &started);

        if (EFI_ERROR(one) && before == started && st == EFI_SUCCESS)
            st = one;
        if (!rec || !parent_dp)
            continue;
        UINTN plen = dp_size(parent_dp) - 4;
        for (UINTN i = 0; i < MAX_HANDLES; i++) {
            handle_t *child = &g_handles[i];
            EFI_DEVICE_PATH *child_dp;
            int seen = 0;
            if (child->magic != HANDLE_MAGIC || child == h)
                continue;
            child_dp = handle_find(child, &gDevicePathGuid);
            if (!child_dp || !dp_prefix(child_dp, parent_dp, plen))
                continue;
            for (UINTN k = 0; k < tail; k++)
                if (queue[k] == child) {
                    seen = 1;
                    break;
                }
            if (!seen && tail < MAX_HANDLES)
                queue[tail++] = child;
        }
    }
    if (started)
        return EFI_SUCCESS;
    if (st != EFI_NOT_FOUND && st != EFI_UNSUPPORTED && st != EFI_ALREADY_STARTED)
        return st;
    /* A controller with no applicable binding is still connected in this
     * minimal firmware; UEFI clients use Supported() to discover drivers. */
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI disconnect_controller(EFI_HANDLE h, EFI_HANDLE drv, EFI_HANDLE child)
{
    EFI_HANDLE children = child;
    EFI_STATUS st = EFI_SUCCESS;
    UINTN stopped = 0;

    T("DisconnectController(%p)\n", h);
    if (!handle_valid(h) || (drv && !handle_valid(drv)) || (child && !handle_valid(child)))
        return EFI_INVALID_PARAMETER;
    for (UINTN i = 0; i < MAX_HANDLES; i++) {
        EFI_DRIVER_BINDING_PROTOCOL *binding;
        EFI_STATUS one;
        if (g_handles[i].magic != HANDLE_MAGIC)
            continue;
        binding = handle_find(&g_handles[i], &gDriverBindingGuid);
        if (!binding || (drv && binding->ImageHandle != drv))
            continue;
        one = binding->Stop(binding, h, child ? 1 : 0, child ? &children : NULL);
        if (!EFI_ERROR(one))
            stopped++;
        else if (one != EFI_UNSUPPORTED && one != EFI_NOT_STARTED && st == EFI_SUCCESS)
            st = one;
    }
    return stopped ? EFI_SUCCESS : st;
}

/* ------------------------------------------------ events and timers ---- */

#define MAX_EVENTS   128
#define EVENT_MAGIC  0x746E7645U        /* "Evnt" */
#define EVT_RUNTIME  0x40000000U
#define EVT_RUNTIME_CONTEXT 0x20000000U

typedef struct {
    UINT32 magic, type;
    EFI_TPL tpl;
    EFI_EVENT_NOTIFY fn;
    void *ctx;
    EFI_GUID group;
    UINT8 grouped, signaled, queued;
    UINT64 trigger, period;             /* TSC deadline (0: no timer), period */
} event_t;

static event_t g_events[MAX_EVENTS];

static event_t *event_valid(EFI_EVENT ev)
{
    UINTN off = (UINTN)ev - (UINTN)g_events;
    event_t *e = ev;
    return off < sizeof(g_events) && off % sizeof(event_t) == 0 && e->magic == EVENT_MAGIC ? e : NULL;
}

/* Run queued notification functions whose TPL is above the current one. */
static void dispatch(void)
{
    for (;;) {
        event_t *best = NULL;
        EFI_TPL old = g_tpl;

        for (UINTN i = 0; i < MAX_EVENTS; i++) {
            event_t *e = &g_events[i];
            if (e->magic == EVENT_MAGIC && e->queued && e->tpl > g_tpl && (!best || e->tpl > best->tpl))
                best = e;
        }
        if (!best)
            return;
        best->queued = 0;
        if (best->type & EVT_NOTIFY_SIGNAL) {
            best->signaled = 0;
            T2("notify %p(%p) at TPL %lu\n", best->fn, best->ctx, best->tpl);
        }
        g_tpl = best->tpl;
        best->fn(best, best->ctx);
        g_tpl = old;
    }
}

static void signal_one(event_t *e)
{
    if (e->signaled)
        return;
    e->signaled = 1;
    if (e->type & EVT_NOTIFY_SIGNAL)
        e->queued = 1;
}

/* Signal an event group; `force` runs the notifications regardless of the TPL. */
static void group_signal(const EFI_GUID *g, int force)
{
    EFI_TPL old = g_tpl;

    for (UINTN i = 0; i < MAX_EVENTS; i++)
        if (g_events[i].magic == EVENT_MAGIC && g_events[i].grouped && guid_eq(&g_events[i].group, g))
            signal_one(&g_events[i]);
    if (force)
        g_tpl = TPL_APPLICATION;
    dispatch();
    g_tpl = old;
}

void signal_group(const EFI_GUID *group)
{
    group_signal(group, !g_bs_active);
}

void events_poll(void)
{
    static int busy;

    uart_poll();
    if (!busy && g_bs_active) {
        UINT64 now = rdtsc();
        busy = 1;
        for (UINTN i = 0; i < MAX_EVENTS; i++) {
            event_t *e = &g_events[i];
            if (e->magic != EVENT_MAGIC || !e->trigger || now < e->trigger)
                continue;
            if (e->period)
                e->trigger = e->trigger + e->period > now ? e->trigger + e->period : now + e->period;
            else
                e->trigger = 0;
            signal_one(e);
        }
        con_poll();
        busy = 0;
    }
    dispatch();
}

static EFI_STATUS EFIAPI create_event_ex(UINT32 type, EFI_TPL tpl, EFI_EVENT_NOTIFY fn, const void *ctx,
                                         const EFI_GUID *group, EFI_EVENT *ev)
{
    event_t *e = NULL;
    EFI_STATUS st = EFI_INVALID_PARAMETER;

    if (type == EVT_SIGNAL_EXIT_BOOT_SERVICES || type == EVT_SIGNAL_VIRTUAL_ADDRESS_CHANGE) {
        if (group)
            goto out;
        group = type == EVT_SIGNAL_EXIT_BOOT_SERVICES ? &ebs_group : &vac_group;
        type &= ~0x3U;
    }
    if (!ev || (type & ~(EVT_TIMER | EVT_RUNTIME | EVT_RUNTIME_CONTEXT | EVT_NOTIFY_WAIT | EVT_NOTIFY_SIGNAL)) ||
        (type & EVT_NOTIFY_WAIT && type & EVT_NOTIFY_SIGNAL))
        goto out;
    if (type & (EVT_NOTIFY_WAIT | EVT_NOTIFY_SIGNAL)) {
        if (!fn || tpl <= TPL_APPLICATION || tpl >= TPL_HIGH_LEVEL)
            goto out;
    } else {
        fn = NULL;
        tpl = 0;
        ctx = NULL;
    }
    st = EFI_OUT_OF_RESOURCES;
    for (UINTN i = 0; i < MAX_EVENTS && !e; i++)
        if (g_events[i].magic != EVENT_MAGIC)
            e = &g_events[i];
    if (!e) {
        kputs("ERROR: out of UEFI events\n");
        goto out;
    }
    memset(e, 0, sizeof(*e));
    e->magic = EVENT_MAGIC;
    e->type = type;
    e->tpl = tpl;
    e->fn = fn;
    e->ctx = (void *)ctx;
    if (group) {
        e->group = *group;
        e->grouped = 1;
    }
    *ev = e;
    st = EFI_SUCCESS;
out:
    if (group)
        T("CreateEventEx(type 0x%x, TPL %lu, fn %p, group %pG) -> %p %s\n", type, tpl, fn, group, e, st_str(st));
    else
        T("CreateEvent(type 0x%x, TPL %lu, fn %p) -> %p %s\n", type, tpl, fn, e, st_str(st));
    return st;
}

EFI_STATUS EFIAPI efi_create_event(UINT32 type, EFI_TPL tpl, EFI_EVENT_NOTIFY fn, void *ctx, EFI_EVENT *ev)
{
    return create_event_ex(type, tpl, fn, ctx, NULL, ev);
}

static EFI_STATUS EFIAPI close_event(EFI_EVENT ev)
{
    event_t *e = event_valid(ev);

    T2("CloseEvent(%p)\n", ev);
    if (!e)
        return EFI_INVALID_PARAMETER;
    for (UINTN i = 0; i < MAX_NOTIFY; i++)
        if (g_notify[i].magic == NOTIFY_MAGIC && g_notify[i].ev == ev)
            g_notify[i].magic = 0;
    e->magic = 0;
    return EFI_SUCCESS;
}

EFI_STATUS EFIAPI efi_signal_event(EFI_EVENT ev)
{
    event_t *e = event_valid(ev);

    T2("SignalEvent(%p)\n", ev);
    if (!e)
        return EFI_INVALID_PARAMETER;
    if (e->grouped) {
        group_signal(&e->group, 0);
    } else {
        signal_one(e);
        dispatch();
    }
    return EFI_SUCCESS;
}

static EFI_STATUS check_event(EFI_EVENT ev)
{
    event_t *e = event_valid(ev);

    if (!e || e->type & EVT_NOTIFY_SIGNAL)
        return EFI_INVALID_PARAMETER;
    events_poll();
    if (!e->signaled && e->type & EVT_NOTIFY_WAIT) {
        e->queued = 1;
        dispatch();
    }
    if (!e->signaled)
        return EFI_NOT_READY;
    e->signaled = 0;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI check_event_api(EFI_EVENT ev)
{
    EFI_STATUS st = check_event(ev);
    T2("CheckEvent(%p) -> %s\n", ev, st_str(st));
    return st;
}

static EFI_STATUS EFIAPI wait_for_event(UINTN n, EFI_EVENT *evs, UINTN *idx)
{
    T2("WaitForEvent(%lu, %p)\n", n, n && evs ? evs[0] : NULL);
    if (!n || !evs || !idx)
        return EFI_INVALID_PARAMETER;
    if (g_tpl != TPL_APPLICATION)
        return EFI_UNSUPPORTED;
    for (;;) {
        for (UINTN i = 0; i < n; i++) {
            EFI_STATUS st = check_event(evs[i]);
            if (st != EFI_NOT_READY) {
                *idx = i;
                T2("WaitForEvent -> index %lu %s\n", i, st_str(st));
                return st;
            }
        }
        cpu_relax();
    }
}

/* 100 ns units -> TSC ticks; absurdly long times are clamped to ~11 days. */
static UINT64 ticks_100ns(UINT64 t)
{
    return tsc_us(MIN(t / 10, 1000000000000ULL)) + 1;
}

static EFI_STATUS EFIAPI set_timer(EFI_EVENT ev, UINT32 type, UINT64 t)
{
    event_t *e = event_valid(ev);

    T2("SetTimer(%p, %u, %lu)\n", ev, type, t);
    if (!e || !(e->type & EVT_TIMER) || type > TimerRelative)
        return EFI_INVALID_PARAMETER;
    e->trigger = 0;
    e->period = 0;
    if (type == TimerCancel)
        return EFI_SUCCESS;
    if (type == TimerPeriodic)
        e->period = ticks_100ns(t ? t : 100000);    /* 0: every "tick" (10 ms) */
    e->trigger = rdtsc() + ticks_100ns(t);
    return EFI_SUCCESS;
}

static EFI_TPL EFIAPI raise_tpl(EFI_TPL tpl)
{
    EFI_TPL old = g_tpl;

    T2("RaiseTPL(%lu) from %lu\n", tpl, old);
    if (tpl < old)
        DBG("BS: warning: RaiseTPL(%lu) below the current TPL %lu\n", tpl, old);
    g_tpl = tpl;
    return old;
}

static void EFIAPI restore_tpl(EFI_TPL tpl)
{
    T2("RestoreTPL(%lu) from %lu\n", tpl, g_tpl);
    if (tpl > g_tpl)
        DBG("BS: warning: RestoreTPL(%lu) above the current TPL %lu\n", tpl, g_tpl);
    g_tpl = tpl;
    events_poll();
}

static EFI_STATUS EFIAPI stall(UINTN us)
{
    UINT64 end = rdtsc() + tsc_us(MIN(us, 1000000000000ULL));

    T2("Stall(%lu)\n", us);
    while (rdtsc() < end) {
        events_poll();
        cpu_relax();
    }
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI set_watchdog(UINTN timeout, UINT64 code, UINTN size, CHAR16 *data)
{
    (void)size;
    (void)data;
    T("SetWatchdogTimer(%lu s, 0x%lx) ignored\n", timeout, code);
    return EFI_SUCCESS;
}

/* ------------------------------------------------- misc. services ---- */

static EFI_STATUS EFIAPI alloc_pages(UINT32 how, UINT32 type, UINTN pages, EFI_PHYSICAL_ADDRESS *addr)
{
    UINT64 in = addr ? *addr : 0;
    EFI_STATUS st = mm_alloc_pages(how, type, pages, addr);
    T("AllocatePages(%u, type %u, %lu pages, 0x%lx) -> 0x%lx %s\n", how, type, pages, in,
      addr && !EFI_ERROR(st) ? *addr : 0, st_str(st));
    return st;
}

static EFI_STATUS EFIAPI free_pages(EFI_PHYSICAL_ADDRESS addr, UINTN pages)
{
    EFI_STATUS st = mm_free_pages(addr, pages);
    T("FreePages(0x%lx, %lu) -> %s\n", addr, pages, st_str(st));
    return st;
}

static EFI_STATUS EFIAPI alloc_pool(UINT32 type, UINTN size, void **buf)
{
    EFI_STATUS st = mm_alloc_pool(type, size, buf);
    T2("AllocatePool(type %u, %lu) -> %p %s\n", type, size, buf ? *buf : NULL, st_str(st));
    return st;
}

EFI_STATUS EFIAPI efi_free_pool(void *buf)
{
    EFI_STATUS st = mm_free_pool(buf);
    if (EFI_ERROR(st))
        DBG("BS: FreePool(%p) -> %s\n", buf, st_str(st));
    else
        T2("FreePool(%p)\n", buf);
    return st;
}

void close_protocols_for_agent(EFI_HANDLE agent)
{
    if (!agent)
        return;
    for (UINTN i = 0; i < MAX_OPENS; i++)
        if (g_opens[i].magic == OPEN_MAGIC && g_opens[i].agent == agent)
            g_opens[i].magic = 0;
}

EFI_STATUS EFIAPI efi_install_config_table(EFI_GUID *g, void *table)
{
    UINTN i, n = g_st.NumberOfTableEntries;
    EFI_STATUS st = EFI_SUCCESS;

    if (!g)
        return EFI_INVALID_PARAMETER;
    for (i = 0; i < n && !guid_eq(&g_cfg[i].VendorGuid, g); i++)
        ;
    if (i < n && table) {
        g_cfg[i].VendorTable = table;
    } else if (i < n) {
        memmove(&g_cfg[i], &g_cfg[i + 1], (n - i - 1) * sizeof(g_cfg[0]));
        n--;
    } else if (!table) {
        st = EFI_NOT_FOUND;
    } else if (n == ARRAY_SIZE(g_cfg)) {
        st = EFI_OUT_OF_RESOURCES;
    } else {
        g_cfg[n].VendorGuid = *g;
        g_cfg[n++].VendorTable = table;
    }
    g_st.NumberOfTableEntries = n;
    table_crc(&g_st.Hdr, sizeof(g_st));
    trace_guid("InstallConfigurationTable", table, g, st);
    if (!EFI_ERROR(st))
        signal_group(g);
    return st;
}

static EFI_STATUS EFIAPI calculate_crc32(void *data, UINTN size, UINT32 *crc)
{
    T2("CalculateCrc32(%p, %lu)\n", data, size);
    if (!data || !size || !crc)
        return EFI_INVALID_PARAMETER;
    *crc = crc32(data, size);
    return EFI_SUCCESS;
}

static void EFIAPI copy_mem(void *d, void *s, UINTN n)
{
    memmove(d, s, n);
}

static void EFIAPI set_mem(void *d, UINTN n, UINT8 v)
{
    memset(d, v, n);
}

static EFI_STATUS EFIAPI get_next_monotonic_count(UINT64 *count)
{
    static UINT64 mono;

    if (!count)
        return EFI_INVALID_PARAMETER;
    *count = mono++;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI exit_boot_services(EFI_HANDLE ih, UINTN key)
{
    EFI_STATUS st;

    T("ExitBootServices(%p, key %lu), current key %lu\n", ih, key, g_map_key);
    if (!g_bs_active)
        return EFI_SUCCESS;
    if (key != g_map_key)
        return EFI_INVALID_PARAMETER;
    st = usbboot_shutdown();
    if (EFI_ERROR(st)) {
        kputs("PS4 UEFI stub: ExitBootServices() refused: USB DMA handoff failed.\n");
        return st;
    }
    uart_set_sync(1);
#ifndef UNIT_TEST
    scr_stop();
    ps4_exit_report();
#endif
    for (UINTN i = 0; i < MAX_EVENTS; i++)
        g_events[i].trigger = 0;
    group_signal(&ebs_group, 1);
    rt_exit_boot_services();
    g_bs_active = 0;
    /* The console and boot services are gone: clear them as UEFI requires. */
    g_st.ConsoleInHandle = g_st.ConsoleOutHandle = g_st.StandardErrorHandle = NULL;
    g_st.ConIn = NULL;
    g_st.ConOut = g_st.StdErr = NULL;
    g_st.BootServices = NULL;
    table_crc(&g_st.Hdr, sizeof(g_st));
    kputs("\r\nPS4 UEFI stub: ExitBootServices() done, the OS loader owns the machine now.\r\n");
    uart_flush();       /* the OS may reprogram the UART */
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI bs_reserved(void)
{
    T("the reserved boot service slot was called\n");
    return EFI_UNSUPPORTED;
}

void bs_init(void)
{
    static const CHAR16 vendor[] = u"PS4 UEFI stub";

    g_bs.Hdr.Signature = EFI_BOOT_SERVICES_SIGNATURE;
    g_bs.Hdr.Revision = EFI_SPECIFICATION_REVISION;
    g_bs.Hdr.HeaderSize = sizeof(g_bs);
    g_bs.RaiseTPL = raise_tpl;
    g_bs.RestoreTPL = restore_tpl;
    g_bs.AllocatePages = alloc_pages;
    g_bs.FreePages = free_pages;
    g_bs.GetMemoryMap = efi_get_memory_map;
    g_bs.AllocatePool = alloc_pool;
    g_bs.FreePool = efi_free_pool;
    g_bs.CreateEvent = efi_create_event;
    g_bs.SetTimer = set_timer;
    g_bs.WaitForEvent = wait_for_event;
    g_bs.SignalEvent = efi_signal_event;
    g_bs.CloseEvent = close_event;
    g_bs.CheckEvent = check_event_api;
    g_bs.InstallProtocolInterface = efi_install_protocol;
    g_bs.ReinstallProtocolInterface = reinstall_protocol;
    g_bs.UninstallProtocolInterface = efi_uninstall_protocol;
    g_bs.HandleProtocol = efi_handle_protocol;
    g_bs.Reserved = (void *)bs_reserved;
    g_bs.RegisterProtocolNotify = register_protocol_notify;
    g_bs.LocateHandle = locate_handle;
    g_bs.LocateDevicePath = efi_locate_device_path;
    g_bs.InstallConfigurationTable = efi_install_config_table;
    g_bs.LoadImage = efi_load_image;
    g_bs.StartImage = efi_start_image;
    g_bs.Exit = efi_exit;
    g_bs.UnloadImage = efi_unload_image;
    g_bs.ExitBootServices = exit_boot_services;
    g_bs.GetNextMonotonicCount = get_next_monotonic_count;
    g_bs.Stall = stall;
    g_bs.SetWatchdogTimer = set_watchdog;
    g_bs.ConnectController = connect_controller;
    g_bs.DisconnectController = disconnect_controller;
    g_bs.OpenProtocol = open_protocol;
    g_bs.CloseProtocol = close_protocol;
    g_bs.OpenProtocolInformation = open_protocol_info;
    g_bs.ProtocolsPerHandle = protocols_per_handle;
    g_bs.LocateHandleBuffer = locate_handle_buffer;
    g_bs.LocateProtocol = locate_protocol;
    g_bs.InstallMultipleProtocolInterfaces = install_multiple;
    g_bs.UninstallMultipleProtocolInterfaces = uninstall_multiple;
    g_bs.CalculateCrc32 = calculate_crc32;
    g_bs.CopyMem = copy_mem;
    g_bs.SetMem = set_mem;
    g_bs.CreateEventEx = create_event_ex;
    table_crc(&g_bs.Hdr, sizeof(g_bs));

    g_st.Hdr.Signature = EFI_SYSTEM_TABLE_SIGNATURE;
    g_st.Hdr.Revision = EFI_SPECIFICATION_REVISION;
    g_st.Hdr.HeaderSize = sizeof(g_st);
    g_st.FirmwareVendor = (CHAR16 *)vendor;
    g_st.FirmwareRevision = 0x00000001;
    g_st.RuntimeServices = &g_rt;
    g_st.BootServices = &g_bs;
    g_st.ConfigurationTable = g_cfg;
    table_crc(&g_st.Hdr, sizeof(g_st));
    g_tpl = TPL_APPLICATION;
    g_bs_active = 1;
}
