/* SPDX-License-Identifier: 0BSD */
/*
 * xz_config.h - freestanding environment of the stub for the XZ decoder
 * vendored from Linux lib/xz (xz-embedded, 0BSD). Only single-call mode
 * (whole input and output in memory), LZMA2 + the x86 BCJ filter, CRC32 or
 * no integrity check. Memory comes from unxz.c (UEFI pool).
 */
#ifndef XZ_CONFIG_H
#define XZ_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define XZ_DEC_SINGLE
#define XZ_DEC_X86

#include "xz.h"

void *xz_alloc(size_t size);
void xz_free(void *p);
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);

#define kmalloc_obj(x)      xz_alloc(sizeof(x))
#define kmalloc(n, flags)   xz_alloc(n)
#define kfree(p)            xz_free(p)
#define vmalloc(n)          xz_alloc(n)
#define vfree(p)            xz_free(p)

#define memeq(a, b, n)      (memcmp(a, b, n) == 0)
#define memzero(b, n)       memset(b, 0, n)

#ifndef min
#define min(x, y)           ((x) < (y) ? (x) : (y))
#endif
#define min_t(t, x, y)      min((t)(x), (t)(y))

#ifndef fallthrough
#define fallthrough         __attribute__((__fallthrough__))
#endif
#ifndef __always_inline
#define __always_inline     inline __attribute__((__always_inline__))
#endif

static inline uint32_t get_le32(const uint8_t *p)
{
    uint32_t v;
    __builtin_memcpy(&v, p, 4);
    return v;
}

static inline uint32_t get_unaligned_le32(const uint8_t *p) { return get_le32(p); }
static inline uint32_t get_unaligned_be32(const uint8_t *p) { return __builtin_bswap32(get_le32(p)); }

static inline void put_unaligned_le32(uint32_t v, uint8_t *p) { __builtin_memcpy(p, &v, 4); }
static inline void put_unaligned_be32(uint32_t v, uint8_t *p)
{
    v = __builtin_bswap32(v);
    __builtin_memcpy(p, &v, 4);
}

#endif
