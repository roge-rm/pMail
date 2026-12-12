/*
 * The libc calls core/ and BearSSL use. prc-tools' libc.a is built
 * with 16-bit int, so it can't be linked into this -mnoshort build.
 * Copies and fills go to Palm OS's MemMove and MemSet.
 */
#include <PalmOS.h>
#include "libc/string.h"

void *
memcpy(void *dst, const void *src, size_t len)
{
	if (len > 0) {
		MemMove(dst, src, (Int32)len);
	}
	return dst;
}

void *
memmove(void *dst, const void *src, size_t len)
{
	if (len > 0) {
		MemMove(dst, src, (Int32)len);
	}
	return dst;
}

void *
memset(void *dst, int c, size_t len)
{
	if (len > 0) {
		MemSet(dst, (Int32)len, (UInt8)c);
	}
	return dst;
}

int
memcmp(const void *a, const void *b, size_t len)
{
	const unsigned char *p, *q;

	p = (const unsigned char *)a;
	q = (const unsigned char *)b;
	while (len -- > 0) {
		if (*p != *q) {
			return (int)*p - (int)*q;
		}
		p ++;
		q ++;
	}
	return 0;
}

size_t
strlen(const char *s)
{
	const char *p;

	p = s;
	while (*p) {
		p ++;
	}
	return (size_t)(p - s);
}

int
strcmp(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a ++;
		b ++;
	}
	return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

char *
strcpy(char *dst, const char *src)
{
	char *d;

	d = dst;
	while ((*d ++ = *src ++) != 0) {
	}
	return dst;
}

char *
strchr(const char *s, int c)
{
	for (;; s ++) {
		if (*s == (char)c) {
			return (char *)s;
		}
		if (*s == 0) {
			return NULL;
		}
	}
}
