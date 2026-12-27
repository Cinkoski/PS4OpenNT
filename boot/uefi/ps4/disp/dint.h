/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * dint.h - internal helpers of the PS4 bare-metal display module (ps4/disp).
 * Freestanding: no libc. The host must provide memset() and memcpy() (the
 * compiler may emit calls to them) and nothing else.
 */
#ifndef DISP_DINT_H
#define DISP_DINT_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;
typedef signed char s8;
typedef short s16;
typedef int s32;
typedef long s64;

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

/* --- runtime environment, set by disp_init() / the payload --- */
extern u64 disp_va;             /* virtual address of physical 0 for MMIO (UC alias) */
extern u64 disp_map_limit;      /* highest mapped physical address + 1 */
extern const char *disp_cmdline;
extern void (*disp_log_hook)(const char *s);
extern void (*disp_idle_hook)(void);    /* optional: called again and again while waiting */

/* --- low level --- */
static inline void d_outl(u16 p, u32 v) { __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u32 d_inl(u16 p) { u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline void d_outb(u16 p, u8 v) { __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static inline u8 d_inb(u16 p) { u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline u64 d_rdtsc(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return (u64)hi << 32 | lo; }
static inline volatile void *d_phys(u64 pa) { return (volatile void *)(disp_va + pa); }
static inline u32 d_rd32p(u64 pa) { return *(volatile u32 *)d_phys(pa); }
static inline void d_wr32p(u64 pa, u32 v) { *(volatile u32 *)d_phys(pa) = v; }
static inline u8 d_rd8p(u64 pa) { return *(volatile u8 *)d_phys(pa); }

#define DISP_TSC_MS 1600000UL   /* Jaguar 1.6 GHz; on a Pro (2.13 GHz) delays are shorter */

void d_udelay(u64 us);
void d_mdelay(u64 ms);
u64 d_msec(void);               /* milliseconds since an arbitrary point */

void d_memcpy(void *d, const void *s, u64 n);
void d_memset(void *d, int c, u64 n);
int d_memcmp(const void *a, const void *b, u64 n);
u64 d_strlen(const char *s);

/* --- logging (printf subset: %d %u %x %X %s %c %p, 0/width, l/ll/h/hh, z) --- */
void dlog(const char *s);
void dprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* Formats into out (always NUL-terminated); returns the length. */
u32 d_vsnprintf(char *out, u32 size, const char *fmt, __builtin_va_list ap);
u32 d_snprintf(char *out, u32 size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

/* --- command line: "name" or "name=value" words separated by spaces --- */
int d_opt(const char *name, const char **val);
int d_opt_num(const char *name, u64 *v);       /* decimal or 0x hex */

/* --- PCI config space through CF8/CFC (bus 0..255) and ECAM 0xF8000000 --- */
#define PS4_ECAM 0xF8000000UL
u32 d_pci_rd(u32 b, u32 d, u32 f, u32 r);
void d_pci_wr(u32 b, u32 d, u32 f, u32 r, u32 v);
u32 d_ecam_rd(u32 b, u32 d, u32 f, u32 r);
void d_ecam_wr(u32 b, u32 d, u32 f, u32 r, u32 v);

/* --- bump allocator for the atom interpreter (LIFO free) --- */
void *d_zalloc(u64 n);
void d_free(void *p);
void d_heap_reset(void);        /* drop everything (disp_init() rerun) */

#endif
