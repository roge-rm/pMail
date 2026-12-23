/* See pm_util.h. */
#include "pm_mime.h"
#include "pm_util.h"

void
pm_strcut(char *dst, const char *src, unsigned long max)
{
	unsigned long n;

	for (n = 0; n + 1 < max && src[n] != 0; n ++) {
		dst[n] = src[n];
	}
	dst[n] = 0;
}

void
pm_put32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

unsigned long
pm_get32(const unsigned char *p)
{
	return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16)
		| ((unsigned long)p[2] << 8) | (unsigned long)p[3];
}

static int
lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

int
pm_mime_ieq(const char *a, const char *b)
{
	while (*a != 0 && lower((unsigned char)*a) == lower((unsigned char)*b)) {
		a ++;
		b ++;
	}
	return *a == 0 && *b == 0;
}
