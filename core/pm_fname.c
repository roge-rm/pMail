/*
 * Folder names: finding one in the list and showing it, see pm_folders.h.
 * No storage or crypto, so the Palm OS 5 build's 68k side links it too.
 */
#include <string.h>

#include "pm_folders.h"

int
pm_folders_is_inbox(const char *s)
{
	const char *t = "INBOX";
	char c;

	for (; *t != 0; s ++, t ++) {
		c = *s;
		if (c >= 'a' && c <= 'z') {
			c = (char)(c - 'a' + 'A');
		}
		if (c != *t) {
			return 0;
		}
	}
	return *s == 0;
}

int
pm_folders_find(const pm_folders *f, const char *name)
{
	int i;

	for (i = 0; i < f->n; i ++) {
		if (strcmp(f->b[i].name, name) == 0
			|| (pm_folders_is_inbox(name) && pm_folders_is_inbox(f->b[i].name)))
		{
			return i;
		}
	}
	return -1;
}

static int
b64val(char c)
{
	if (c >= 'A' && c <= 'Z') {
		return c - 'A';
	}
	if (c >= 'a' && c <= 'z') {
		return c - 'a' + 26;
	}
	if (c >= '0' && c <= '9') {
		return c - '0' + 52;
	}
	if (c == '+') {
		return 62;
	}
	if (c == ',') {
		return 63;
	}
	return -1;
}

void
pm_utf7_decode(const char *in, char *out, unsigned long max)
{
	unsigned long o, bits, u;
	int nbits, v;

	if (max == 0) {
		return;
	}
	o = 0;
	while (*in != 0 && o + 1 < max) {
		if (*in != '&') {
			out[o ++] = *in ++;
			continue;
		}
		in ++;
		if (*in == '-') {
			out[o ++] = '&';
			in ++;
			continue;
		}
		bits = 0;
		nbits = 0;
		while (*in != 0 && *in != '-' && o + 1 < max) {
			v = b64val(*in);
			if (v < 0) {
				out[o ++] = '?';
				break;
			}
			in ++;
			bits = ((bits << 6) | (unsigned long)v) & 0xFFFFFFUL;
			nbits += 6;
			if (nbits >= 16) {
				nbits -= 16;
				u = (bits >> nbits) & 0xFFFFUL;
				if (u >= 0xDC00UL && u <= 0xDFFFUL) {
					continue;   /* the second half of a pair, its '?' is out */
				}
				out[o ++] = (char)(u == 0 || u > 0xFFUL ? '?' : u);
			}
		}
		/* Past a bad character, skip to the end of the run. */
		while (*in != 0 && *in != '-') {
			in ++;
		}
		if (*in == '-') {
			in ++;
		}
	}
	out[o] = 0;
}

void
pm_folders_show(const char *name, int flags, char delim, char *out,
	unsigned long max)
{
	const char *p, *q;

	if (pm_folders_is_inbox(name)) {
		p = "Inbox";
	} else {
		p = name;
		/* Gmail's specials by their last part: "[Gmail]/Sent Mail" as "Sent Mail". */
		for (q = name; flags != 0 && name[0] == '[' && delim != 0 && *q != 0; q ++) {
			if (*q == delim && q[1] != 0) {
				p = q + 1;
			}
		}
	}
	pm_utf7_decode(p, out, max);
}
