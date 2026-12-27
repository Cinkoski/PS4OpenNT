// SPDX-License-Identifier: 0BSD

/*
 * CRC32 using the polynomial from IEEE-802.3
 *
 * Authors: Lasse Collin <lasse.collin@tukaani.org>
 *          Igor Pavlov <https://7-zip.org/>
 */

/*
 * This is not the fastest implementation, but it is pretty compact.
 * The fastest versions of xz_crc32() on modern CPUs without hardware
 * accelerated CRC instruction are 3-5 times as fast as this version,
 * but they are bigger and use more memory for the lookup table.
 */

#include "xz_private.h"

/*
 * STATIC_RW_DATA is used in the pre-boot environment on some architectures.
 * See <linux/decompress/mm.h> for details.
 */
#ifndef STATIC_RW_DATA
#	define STATIC_RW_DATA static
#endif

/* Slicing-by-8: the 8 KiB table is built at run time, so it stays in .bss. */
STATIC_RW_DATA uint32_t xz_crc32_table[8][256];

typedef uint64_t __attribute__((__may_alias__)) crc_word_t;

void xz_crc32_init(void)
{
	const uint32_t poly = 0xEDB88320;

	uint32_t i;
	uint32_t j;
	uint32_t r;

	for (i = 0; i < 256; ++i) {
		r = i;
		for (j = 0; j < 8; ++j)
			r = (r >> 1) ^ (poly & ~((r & 1) - 1));

		xz_crc32_table[0][i] = r;
	}

	for (j = 1; j < 8; ++j)
		for (i = 0; i < 256; ++i) {
			r = xz_crc32_table[j - 1][i];
			xz_crc32_table[j][i] = xz_crc32_table[0][r & 0xFF] ^ (r >> 8);
		}
}

uint32_t xz_crc32(const uint8_t *buf, size_t size, uint32_t crc)
{
	crc = ~crc;

	while (size != 0 && ((uintptr_t)buf & 7) != 0) {
		crc = xz_crc32_table[0][*buf++ ^ (crc & 0xFF)] ^ (crc >> 8);
		--size;
	}

	/* Little-endian only, like the rest of the stub. */
	while (size >= 8) {
		uint64_t w = *(const crc_word_t *)buf ^ crc;

		crc = xz_crc32_table[7][w & 0xFF] ^
		      xz_crc32_table[6][(w >> 8) & 0xFF] ^
		      xz_crc32_table[5][(w >> 16) & 0xFF] ^
		      xz_crc32_table[4][(w >> 24) & 0xFF] ^
		      xz_crc32_table[3][(w >> 32) & 0xFF] ^
		      xz_crc32_table[2][(w >> 40) & 0xFF] ^
		      xz_crc32_table[1][(w >> 48) & 0xFF] ^
		      xz_crc32_table[0][w >> 56];
		buf += 8;
		size -= 8;
	}

	while (size != 0) {
		crc = xz_crc32_table[0][*buf++ ^ (crc & 0xFF)] ^ (crc >> 8);
		--size;
	}

	return ~crc;
}
