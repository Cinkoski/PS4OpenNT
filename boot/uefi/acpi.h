/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef STUB_ACPI_H
#define STUB_ACPI_H

/* Shared by the stub (identity map) and the standalone PS4 display code. */
struct acpi_map {
    unsigned long limit, alias;
};

struct acpi_root {
    const unsigned char *table;
    unsigned int stride, count;
};

#define ACPI_HEADER_SIZE 36U
#define ACPI_MAX_TABLE_SIZE (16U << 20)

static inline unsigned short acpi_rd16(const unsigned char *p)
{
    unsigned short v;
    __builtin_memcpy(&v, p, sizeof(v));
    return v;
}

static inline unsigned int acpi_rd32(const unsigned char *p)
{
    unsigned int v;
    __builtin_memcpy(&v, p, sizeof(v));
    return v;
}

static inline unsigned long acpi_rd64(const unsigned char *p)
{
    unsigned long v;
    __builtin_memcpy(&v, p, sizeof(v));
    return v;
}

static inline unsigned char acpi_sum(const unsigned char *p, unsigned long len)
{
    unsigned char sum = 0;
    while (len--)
        sum += *p++;
    return sum;
}

static inline const unsigned char *acpi_at(struct acpi_map map, unsigned long addr, unsigned long len)
{
    return addr && addr < map.limit && len <= map.limit - addr ?
           (const unsigned char *)(map.alias + addr) : 0;
}

static inline const unsigned char *acpi_rsdp_at(struct acpi_map map, unsigned long addr, unsigned long avail)
{
    const unsigned char *p = acpi_at(map, addr, 20);
    if (!p || avail < 20 || acpi_rd64(p) != acpi_rd64((const unsigned char *)"RSD PTR ") || acpi_sum(p, 20))
        return 0;
    if (p[15] >= 2) {
        if (avail < 36 || !acpi_at(map, addr, 36))
            return 0;
        unsigned int len = acpi_rd32(p + 20);
        if (len < 36 || len > avail || len > 4096 || !acpi_at(map, addr, len) || acpi_sum(p, len))
            return 0;
    }
    return p;
}

static inline const unsigned char *acpi_scan_rsdp(struct acpi_map map, unsigned long start, unsigned long end)
{
    for (unsigned long a = start; a < end && end - a >= 20; a += 16) {
        const unsigned char *p = acpi_rsdp_at(map, a, end - a);
        if (p)
            return p;
    }
    return 0;
}

static inline const unsigned char *acpi_find_rsdp(struct acpi_map map, unsigned long hint)
{
    const unsigned char *p = acpi_rsdp_at(map, hint, 4096);
    if (!p) {
        const unsigned char *segment = acpi_at(map, 0x40e, 2);
        unsigned long ebda = segment ? (unsigned long)acpi_rd16(segment) << 4 : 0;
        if (ebda >= 0x80000 && ebda < 0xa0000)
            p = acpi_scan_rsdp(map, ebda, ebda <= 0x9fc00 ? ebda + 1024 : 0xa0000);
    }
    return p ? p : acpi_scan_rsdp(map, 0xe0000, 0x100000);
}

static inline const unsigned char *acpi_sdt(struct acpi_map map, unsigned long addr, const char sig[4])
{
    const unsigned char *p = acpi_at(map, addr, ACPI_HEADER_SIZE);
    if (!p || acpi_rd32(p) != acpi_rd32((const unsigned char *)sig))
        return 0;
    unsigned int len = acpi_rd32(p + 4);
    return len >= ACPI_HEADER_SIZE && len <= ACPI_MAX_TABLE_SIZE &&
           acpi_at(map, addr, len) && !acpi_sum(p, len) ? p : 0;
}

static inline struct acpi_root acpi_root_at(struct acpi_map map, unsigned long addr, unsigned int stride)
{
    const unsigned char *p = acpi_sdt(map, addr, stride == 8 ? "XSDT" : "RSDT");
    if (p) {
        unsigned int bytes = acpi_rd32(p + 4) - ACPI_HEADER_SIZE;
        if (!(bytes % stride))
            return (struct acpi_root){ p, stride, bytes / stride };
    }
    return (struct acpi_root){ 0 };
}

static inline struct acpi_root acpi_root(struct acpi_map map, const unsigned char *rsdp)
{
    if (!rsdp)
        return (struct acpi_root){ 0 };
    if (rsdp[15] >= 2) {
        struct acpi_root xsdt = acpi_root_at(map, acpi_rd64(rsdp + 24), 8);
        if (xsdt.table)
            return xsdt;
    }
    return acpi_root_at(map, acpi_rd32(rsdp + 16), 4);
}

static inline const unsigned char *acpi_next(struct acpi_map map, struct acpi_root root,
                                             const char sig[4], unsigned int *i)
{
    while (*i < root.count) {
        const unsigned char *e = root.table + ACPI_HEADER_SIZE + (*i)++ * root.stride;
        const unsigned char *p = acpi_sdt(map, root.stride == 8 ? acpi_rd64(e) : acpi_rd32(e), sig);
        if (p)
            return p;
    }
    return 0;
}

static inline const unsigned char *acpi_find(struct acpi_map map, struct acpi_root root, const char sig[4])
{
    unsigned int i = 0;
    return acpi_next(map, root, sig, &i);
}

#endif
