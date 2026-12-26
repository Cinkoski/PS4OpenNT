/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * atom_compat.h - the bits of the Linux kernel API used by atom.c (the AMD
 * ATOM BIOS interpreter copied from drivers/gpu/drm/amd/amdgpu), mapped to
 * ps4/disp helpers.
 */
#ifndef ATOM_COMPAT_H
#define ATOM_COMPAT_H

#include "dint.h"

typedef u8 uint8_t;
typedef u16 uint16_t;
typedef u32 uint32_t;
typedef u64 uint64_t;
typedef s8 int8_t;
typedef s16 int16_t;
typedef s32 int32_t;
typedef s64 int64_t;
typedef _Bool bool;
typedef u64 size_t;
#define true 1
#define false 0

#define NULL ((void *)0)
#define offsetof(t, m) __builtin_offsetof(t, m)
#define ATOM_TABLE_NAMES_CNT 0
#define ATOM_OP_NAMES_CNT 0
#define ATOM_IO_NAMES_CNT 0
#define drm_can_sleep() 0
#define lower_32_bits(v) ((u32)(v))
#define upper_32_bits(v) ((u32)((u64)(v) >> 32))
#define do_div(n, base) ({ u32 __r = (u32)((n) % (base)); (n) /= (base); __r; })

#define EINVAL 22
#define ENOMEM 12
#define ELOOP 40
#define ETIME 62

struct mutex { int unused; };
#define mutex_init(m) do { } while (0)
#define mutex_lock(m) do { } while (0)
#define mutex_unlock(m) do { } while (0)

#define KERN_DEBUG ""
#define printk(...) dprintf(__VA_ARGS__)
#define pr_info(...) dprintf("atom: " __VA_ARGS__)
#define DRM_ERROR(...) dprintf("atom: " __VA_ARGS__)
#define DRM_DEBUG(...) do { } while (0)

#define udelay(x) d_udelay(x)
#define mdelay(x) d_mdelay(x)
#define msleep(x) d_mdelay(x)
#define jiffies d_msec()
#define time_after(a, b) ((long)((b) - (a)) < 0)
#define jiffies_to_msecs(x) ((unsigned)(x))

#define GFP_KERNEL 0
#define kzalloc(n, f) d_zalloc(n)
#define kmalloc(n, f) d_zalloc(n)
#define kcalloc(n, s, f) d_zalloc((u64)(n) * (s))
#define kzalloc_obj(T) ((T *)d_zalloc(sizeof(T)))
#define kfree(p) d_free(p)

#define le16_to_cpu(x) (x)
#define le32_to_cpu(x) (x)
#define cpu_to_le16(x) (x)
#define cpu_to_le32(x) (x)

static inline u32 get_unaligned_le32(const void *p)
{
    const u8 *b = p;
    return b[0] | b[1] << 8 | b[2] << 16 | (u32)b[3] << 24;
}

#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define str_yes_no(v) ((v) ? "yes" : "no")

#define memcpy(d, s, n) d_memcpy(d, s, n)
#define memset(d, c, n) d_memset(d, c, n)
#define strlen(s) d_strlen(s)

static inline int strncmp(const char *a, const char *b, u64 n)
{
    for (; n; n--, a++, b++) {
        if (*a != *b)
            return (u8)*a - (u8)*b;
        if (!*a)
            break;
    }
    return 0;
}

static inline u64 strnlen(const char *s, u64 n)
{
    u64 i = 0;
    while (i < n && s[i])
        i++;
    return i;
}

static inline long strscpy(char *d, const char *s, u64 n)
{
    u64 i = 0;
    if (!n)
        return -7;
    for (; i + 1 < n && s[i]; i++)
        d[i] = s[i];
    d[i] = 0;
    return (long)i;
}

#endif
