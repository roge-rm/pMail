/* The libc calls core/ and mbedTLS use, for the ARM blob (no libc there). */
#include <string.h>
#include <stdlib.h>
#include "arm68k.h"

/* A word that may alias any type, for the aligned copies below. */
typedef unsigned long __attribute__((__may_alias__)) word;

#define ALIGNED(p)  (((unsigned long)(p) & 3) == 0)

/* Copies upwards, so memmove uses it when dst is at or below src. */
void *
memcpy(void *dst, const void *src, size_t len)
{
	unsigned char *d = (unsigned char *)dst;
	const unsigned char *s = (const unsigned char *)src;

	if (ALIGNED(d) && ALIGNED(s)) {
		for (; len >= 4; len -= 4, d += 4, s += 4) {
			*(word *)d = *(const word *)s;
		}
	}
	while (len-- > 0) {
		*d++ = *s++;
	}
	return dst;
}

void *
memmove(void *dst, const void *src, size_t len)
{
	unsigned char *d = (unsigned char *)dst;
	const unsigned char *s = (const unsigned char *)src;

	if (d <= s) {
		return memcpy(dst, src, len);
	}
	d += len;
	s += len;
	if (ALIGNED(d) && ALIGNED(s)) {
		for (; len >= 4; len -= 4) {
			d -= 4;
			s -= 4;
			*(word *)d = *(const word *)s;
		}
	}
	while (len-- > 0) {
		*--d = *--s;
	}
	return dst;
}

void *
memset(void *dst, int c, size_t len)
{
	unsigned char *d = (unsigned char *)dst;
	unsigned long w;

	if (ALIGNED(d)) {
		w = (unsigned char)c;
		w |= w << 8;
		w |= w << 16;
		for (; len >= 4; len -= 4, d += 4) {
			*(word *)d = w;
		}
	}
	while (len-- > 0) {
		*d++ = (unsigned char)c;
	}
	return dst;
}

int
memcmp(const void *a, const void *b, size_t len)
{
	const unsigned char *p = (const unsigned char *)a;
	const unsigned char *q = (const unsigned char *)b;

	for (; len > 0; len--, p++, q++) {
		if (*p != *q) {
			return *p < *q ? -1 : 1;
		}
	}
	return 0;
}

size_t
strlen(const char *s)
{
	const char *p = s;

	while (*p) {
		p++;
	}
	return (size_t)(p - s);
}

int
strcmp(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return (unsigned char)*a - (unsigned char)*b;
}

char *
strcpy(char *dst, const char *src)
{
	char *d = dst;

	while ((*d++ = *src++) != 0) {
	}
	return dst;
}

char *
strchr(const char *s, int c)
{
	for (;; s++) {
		if (*s == (char)c) {
			return (char *)s;
		}
		if (*s == 0) {
			return NULL;
		}
	}
}

/* mbedTLS calls it when its pool is found corrupted. */
void
exit(int status)
{
	(void)status;
	pm_arm_fatal("pMail: ARM memory pool corrupted");
}
