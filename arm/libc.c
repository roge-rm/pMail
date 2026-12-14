/* The libc calls core/ and mbedTLS use, for the ARM blob (no libc there). */
#include <string.h>
#include <stdlib.h>
#include "arm68k.h"

void *
memcpy(void *dst, const void *src, size_t len)
{
	unsigned char *d = (unsigned char *)dst;
	const unsigned char *s = (const unsigned char *)src;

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
	while (len-- > 0) {
		d[len] = s[len];
	}
	return dst;
}

void *
memset(void *dst, int c, size_t len)
{
	unsigned char *d = (unsigned char *)dst;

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
