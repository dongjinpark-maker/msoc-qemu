/*
 * memcpy for the stages that load the images (boot ROM, EPBL).
 *
 * TF-A's libc copies one byte at a time. These stages copy whole slots out of the boot
 * storage, 16 MiB in all, and the hash code moves many small pieces around; a byte loop is
 * most of the copy time. This one moves 64-bit words when source and destination can be
 * aligned together, which is the case for the slots (block-aligned in the storage,
 * page-aligned in RAM). The stages run with alignment checking on (SCTLR_EL3.A), so no
 * access here is unaligned.
 *
 * Linked as an object of the image, it takes the place of the one in libc.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <stddef.h>
#include <stdint.h>

typedef uint64_t __attribute__((may_alias)) word_t;

void *memcpy(void *dst, const void *src, size_t len);

/* the loops below are the copy: keep the compiler from turning them into a call to memcpy */
__attribute__((optimize("O2", "no-tree-loop-distribute-patterns")))
void *memcpy(void *dst, const void *src, size_t len)
{
	unsigned char *d = dst;
	const unsigned char *s = src;

	if ((((uintptr_t)d ^ (uintptr_t)s) & 7U) == 0U) {
		while ((len != 0U) && (((uintptr_t)d & 7U) != 0U)) {
			*d++ = *s++;
			len--;
		}
		while (len >= 32U) {
			const word_t *sw = (const word_t *)s;
			word_t *dw = (word_t *)d;
			word_t a = sw[0], b = sw[1], c = sw[2], e = sw[3];

			dw[0] = a;
			dw[1] = b;
			dw[2] = c;
			dw[3] = e;
			s += 32;
			d += 32;
			len -= 32U;
		}
		while (len >= 8U) {
			*(word_t *)d = *(const word_t *)s;
			s += 8;
			d += 8;
			len -= 8U;
		}
	}
	while (len != 0U) {
		*d++ = *s++;
		len--;
	}
	return dst;
}
