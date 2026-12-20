/* ESCA firmware: the library functions the compiler may call. */
#include "esca_fw.h"

void *memset(void *dst, int c, unsigned long n)
{
	volatile u8 *d = dst;

	while (n--)
		*d++ = (u8)c;
	return dst;
}

void *memcpy(void *dst, const void *src, unsigned long n)
{
	volatile u8 *d = dst;
	const u8 *s = src;

	while (n--)
		*d++ = *s++;
	return dst;
}

/* the names the compiler uses for the same on this ABI */
void __aeabi_memcpy(void *dst, const void *src, unsigned long n)
{
	memcpy(dst, src, n);
}

void __aeabi_memcpy4(void *dst, const void *src, unsigned long n)
{
	memcpy(dst, src, n);
}

void __aeabi_memcpy8(void *dst, const void *src, unsigned long n)
{
	memcpy(dst, src, n);
}

void __aeabi_memset(void *dst, unsigned long n, int c)
{
	memset(dst, c, n);
}

void __aeabi_memclr(void *dst, unsigned long n)
{
	memset(dst, 0, n);
}

void __aeabi_memclr4(void *dst, unsigned long n)
{
	memset(dst, 0, n);
}

void __aeabi_memclr8(void *dst, unsigned long n)
{
	memset(dst, 0, n);
}
