/*
 * The libc calls core/, mbedTLS and the tests use, for the CE 2.0 build:
 * CE 2.0's coredll has almost none of the C library. malloc is LocalAlloc.
 * Built twice: with PM_CE_TEST the tests also get rand, printf and sscanf;
 * printf goes to pm_ce_out, which they point at their results file.
 */
#include <stddef.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

/* SHCL treats these as intrinsics unless told they are real functions. */
#pragma function(memcpy, strcpy, abs)
#ifdef ARM
/* and CLARM these too */
#pragma function(memset, memcmp, strcat, strcmp, strlen)
#endif

/* From coredll; declared here so this file needs no windows.h. */
void *LocalAlloc(unsigned int flags, unsigned int bytes);
void *LocalFree(void *mem);
#define LMEM_FIXED     0
#define LMEM_ZEROINIT  0x40

#ifdef PM_CE_TEST
/* Where printf's text goes; nothing if NULL. */
void (*pm_ce_out)(const char *s, unsigned long len);
#endif

void *
memcpy(void *dst, const void *src, size_t len)
{
	unsigned char *d = (unsigned char *)dst;
	const unsigned char *s = (const unsigned char *)src;

	if ((((unsigned long)d | (unsigned long)s) & 3) == 0) {
		while (len >= 4) {
			*(unsigned long *)d = *(const unsigned long *)s;
			d += 4;
			s += 4;
			len -= 4;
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

	if (d <= s || d >= s + len) {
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
	unsigned long w;

	if (((unsigned long)d & 3) == 0 && len >= 4) {
		w = (unsigned char)c;
		w |= w << 8;
		w |= w << 16;
		while (len >= 4) {
			*(unsigned long *)d = w;
			d += 4;
			len -= 4;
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

void *
memchr(const void *s, int c, size_t len)
{
	const unsigned char *p = (const unsigned char *)s;

	for (; len > 0; len--, p++) {
		if (*p == (unsigned char)c) {
			return (void *)p;
		}
	}
	return NULL;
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

int
strncmp(const char *a, const char *b, size_t n)
{
	for (; n > 0; n--, a++, b++) {
		if (*a != *b || *a == 0) {
			return (unsigned char)*a - (unsigned char)*b;
		}
	}
	return 0;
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
strncpy(char *dst, const char *src, size_t n)
{
	size_t i;

	for (i = 0; i < n && src[i]; i++) {
		dst[i] = src[i];
	}
	for (; i < n; i++) {
		dst[i] = 0;
	}
	return dst;
}

char *
strcat(char *dst, const char *src)
{
	strcpy(dst + strlen(dst), src);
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

char *
strrchr(const char *s, int c)
{
	const char *last = NULL;

	for (;; s++) {
		if (*s == (char)c) {
			last = s;
		}
		if (*s == 0) {
			return (char *)last;
		}
	}
}

char *
strstr(const char *s, const char *find)
{
	size_t n = strlen(find);

	for (; *s; s++) {
		if (strncmp(s, find, n) == 0) {
			return (char *)s;
		}
	}
	return n == 0 ? (char *)s : NULL;
}

void *
malloc(size_t n)
{
	return LocalAlloc(LMEM_FIXED, n == 0 ? 1 : n);
}

void *
calloc(size_t n, size_t size)
{
	if (size != 0 && n > 0xffffffffUL / size) {
		return NULL;
	}
	return LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, n * size == 0 ? 1 : n * size);
}

void
free(void *p)
{
	if (p != NULL) {
		LocalFree(p);
	}
}

int
abs(int v)
{
	return v < 0 ? -v : v;
}

#ifdef PM_CE_TEST
static unsigned long rand_state = 1;

int
rand(void)
{
	rand_state = rand_state * 1103515245UL + 12345UL;
	return (int)((rand_state >> 16) & RAND_MAX);
}

void
srand(unsigned int seed)
{
	rand_state = seed;
}
#endif

unsigned long
strtoul(const char *s, char **end, int base)
{
	unsigned long v = 0;
	int d;

	while (*s == ' ' || *s == '\t') {
		s++;
	}
	if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		s += 2;
		base = 16;
	} else if (base == 0) {
		base = s[0] == '0' ? 8 : 10;
	}
	for (;; s++) {
		if (*s >= '0' && *s <= '9') {
			d = *s - '0';
		} else if (*s >= 'a' && *s <= 'z') {
			d = *s - 'a' + 10;
		} else if (*s >= 'A' && *s <= 'Z') {
			d = *s - 'A' + 10;
		} else {
			break;
		}
		if (d >= base) {
			break;
		}
		v = v * (unsigned long)base + (unsigned long)d;
	}
	if (end != NULL) {
		*end = (char *)s;
	}
	return v;
}

long
strtol(const char *s, char **end, int base)
{
	while (*s == ' ' || *s == '\t') {
		s++;
	}
	if (*s == '-') {
		return -(long)strtoul(s + 1, end, base);
	}
	if (*s == '+') {
		s++;
	}
	return (long)strtoul(s, end, base);
}

int
atoi(const char *s)
{
	return (int)strtol(s, NULL, 10);
}

/* ---- printf ---- */

typedef struct {
	char *s;
	size_t n, len;   /* room, characters written (or that would have been) */
} outbuf;

static void
put(outbuf *o, char c)
{
	if (o->len + 1 < o->n) {
		o->s[o->len] = c;
	}
	o->len++;
}

static void
pad(outbuf *o, char c, int n)
{
	while (n-- > 0) {
		put(o, c);
	}
}

int
vsnprintf(char *s, size_t n, const char *fmt, va_list ap)
{
	outbuf o;
	char num[24], *p;
	const char *str;
	int left, zero, width, prec, longs, neg, i, len;
	unsigned long v, base;
	char c;

	o.s = s;
	o.n = n;
	o.len = 0;
	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			put(&o, *fmt);
			continue;
		}
		fmt++;
		left = zero = 0;
		for (;; fmt++) {
			if (*fmt == '-') {
				left = 1;
			} else if (*fmt == '0') {
				zero = 1;
			} else if (*fmt != '+' && *fmt != ' ' && *fmt != '#') {
				break;
			}
		}
		width = 0;
		if (*fmt == '*') {
			width = va_arg(ap, int);
			if (width < 0) {
				left = 1;
				width = -width;
			}
			fmt++;
		}
		while (*fmt >= '0' && *fmt <= '9') {
			width = width * 10 + (*fmt++ - '0');
		}
		prec = -1;
		if (*fmt == '.') {
			fmt++;
			prec = 0;
			if (*fmt == '*') {
				prec = va_arg(ap, int);
				fmt++;
			}
			while (*fmt >= '0' && *fmt <= '9') {
				prec = prec * 10 + (*fmt++ - '0');
			}
		}
		longs = 0;
		while (*fmt == 'l' || *fmt == 'h' || *fmt == 'z') {
			longs += *fmt == 'l';
			fmt++;
		}
		c = *fmt;
		if (c == 0) {
			break;
		}
		switch (c) {
		case 's':
			str = va_arg(ap, const char *);
			if (str == NULL) {
				str = "(null)";
			}
			for (len = 0; str[len] && (prec < 0 || len < prec); len++) {
			}
			if (!left) {
				pad(&o, ' ', width - len);
			}
			for (i = 0; i < len; i++) {
				put(&o, str[i]);
			}
			if (left) {
				pad(&o, ' ', width - len);
			}
			break;
		case 'c':
			if (!left) {
				pad(&o, ' ', width - 1);
			}
			put(&o, (char)va_arg(ap, int));
			if (left) {
				pad(&o, ' ', width - 1);
			}
			break;
		case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'p':
			if (longs >= 2) {
				/* %lld: only the low word is shown */
				v = va_arg(ap, unsigned long);
				(void)va_arg(ap, unsigned long);
			} else {
				v = va_arg(ap, unsigned long);
			}
			neg = 0;
			if ((c == 'd' || c == 'i') && (long)v < 0) {
				neg = 1;
				v = 0 - v;
			}
			base = c == 'x' || c == 'X' || c == 'p' ? 16 : c == 'o' ? 8 : 10;
			p = num + sizeof num;
			do {
				i = (int)(v % base);
				*--p = (char)(i < 10 ? '0' + i : (c == 'X' ? 'A' : 'a') + i - 10);
				v /= base;
			} while (v != 0);
			len = (int)(num + sizeof num - p);
			while (prec > len) {
				*--p = '0';
				len++;
			}
			if (neg) {
				len++;
			}
			if (!left && !zero) {
				pad(&o, ' ', width - len);
			}
			if (neg) {
				put(&o, '-');
			}
			if (!left && zero) {
				pad(&o, '0', width - len);
			}
			for (; p < num + sizeof num; p++) {
				put(&o, *p);
			}
			if (left) {
				pad(&o, ' ', width - len);
			}
			break;
		default:
			put(&o, c);
			break;
		}
	}
	if (n > 0) {
		o.s[o.len < n ? o.len : n - 1] = 0;
	}
	return (int)o.len;
}

int
snprintf(char *s, size_t n, const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = vsnprintf(s, n, fmt, ap);
	va_end(ap);
	return r;
}

int
sprintf(char *s, const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = vsnprintf(s, 0x7fffffff, fmt, ap);
	va_end(ap);
	return r;
}

#ifdef PM_CE_TEST
static char line[1024];

static int
out(const char *fmt, va_list ap)
{
	int r = vsnprintf(line, sizeof line, fmt, ap);

	if (pm_ce_out != NULL) {
		pm_ce_out(line, (unsigned long)(r < (int)sizeof line ? r : (int)sizeof line - 1));
	}
	return r;
}

int
printf(const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = out(fmt, ap);
	va_end(ap);
	return r;
}

int
puts(const char *s)
{
	return printf("%s\n", s);
}

int
putchar(int c)
{
	printf("%c", c);
	return c;
}

/* sscanf with %d, %u and %x (with a width and l), for the tests. */
int
sscanf(const char *s, const char *fmt, ...)
{
	va_list ap;
	int got = 0, width, neg, d, any;
	unsigned long v, base;

	va_start(ap, fmt);
	for (; *fmt; fmt++) {
		if (*fmt == ' ') {
			while (*s == ' ' || *s == '\t' || *s == '\n') {
				s++;
			}
			continue;
		}
		if (*fmt != '%') {
			if (*s != *fmt) {
				break;
			}
			s++;
			continue;
		}
		fmt++;
		width = 0;
		while (*fmt >= '0' && *fmt <= '9') {
			width = width * 10 + (*fmt++ - '0');
		}
		if (width == 0) {
			width = 64;
		}
		if (*fmt == 'l') {
			fmt++;          /* int and long are both 32 bits */
		}
		base = *fmt == 'x' ? 16 : 10;
		neg = 0;
		if (*fmt == 'd' && *s == '-') {
			neg = 1;
			s++;
			width--;
		}
		v = 0;
		any = 0;
		for (; width > 0; width--, s++) {
			if (*s >= '0' && *s <= '9') {
				d = *s - '0';
			} else if (base == 16 && *s >= 'a' && *s <= 'f') {
				d = *s - 'a' + 10;
			} else if (base == 16 && *s >= 'A' && *s <= 'F') {
				d = *s - 'A' + 10;
			} else {
				break;
			}
			v = v * base + (unsigned long)d;
			any = 1;
		}
		if (!any) {
			break;
		}
		*va_arg(ap, unsigned int *) = (unsigned int)(neg ? 0 - v : v);
		got++;
	}
	va_end(ap);
	return got;
}
#endif
