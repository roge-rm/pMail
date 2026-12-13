/* The folder list, see pm_folders.h. */
#include <string.h>

#include "pm_folders.h"
#include "pm_plat.h"

#define MAGIC    "pMF1"
#define HEAD     6
#define REC_MAX  (HEAD + PM_FOLDERS_MAX * (1 + PM_IMAP_BOX))

static unsigned char rb[REC_MAX];   /* the record, read or being written */

/* Specials in the order they're listed, after INBOX. */
static const unsigned char order[] = {
	PM_BOX_FLAGGED, PM_BOX_SENT, PM_BOX_DRAFTS, PM_BOX_ARCHIVE, PM_BOX_ALL, PM_BOX_JUNK,
	PM_BOX_TRASH, PM_BOX_IMPORTANT
};

static int
is_inbox(const char *s)
{
	return pm_mime_ieq(s, "INBOX");
}

/* 0 for INBOX, 1 to 8 for the specials in order, 9 for the rest. */
static int
rank(const pm_imap_box *b)
{
	int i;

	if (is_inbox(b->name)) {
		return 0;
	}
	for (i = 0; i < (int)sizeof order; i ++) {
		if (b->flags & order[i]) {
			return i + 1;
		}
	}
	return (int)sizeof order + 1;
}

void
pm_folders_init(pm_folders *f)
{
	memset(f, 0, sizeof *f);
	f->n = 1;
	f->delim = '/';
	strcpy(f->b[0].name, "INBOX");
}

void
pm_folders_order(pm_folders *f)
{
	pm_imap_box t;
	int i, j;

	if (pm_folders_find(f, "INBOX") < 0) {
		if (f->n >= PM_FOLDERS_MAX) {
			f->n = PM_FOLDERS_MAX - 1;
		}
		memset(&f->b[f->n], 0, sizeof f->b[0]);
		strcpy(f->b[f->n].name, "INBOX");
		f->n ++;
	}
	/* Insertion sort by rank, which keeps the server's order within each. */
	for (i = 1; i < f->n; i ++) {
		t = f->b[i];
		for (j = i; j > 0 && rank(&f->b[j - 1]) > rank(&t); j --) {
			f->b[j] = f->b[j - 1];
		}
		f->b[j] = t;
	}
}

int
pm_folders_find(const pm_folders *f, const char *name)
{
	int i;

	for (i = 0; i < f->n; i ++) {
		if (strcmp(f->b[i].name, name) == 0
			|| (is_inbox(name) && is_inbox(f->b[i].name)))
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

	if (is_inbox(name)) {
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

int
pm_folders_load(pm_folders *f, char *cur, const char *store)
{
	unsigned long len, i, k, nl;
	long h;
	int n;

	pm_folders_init(f);
	strcpy(cur, "INBOX");
	h = pm_plat_store_open(store);
	if (h < 0) {
		return (int)h;
	}
	if (pm_plat_store_get(h, 1, rb, PM_IMAP_BOX, &len) == PM_OK && len > 1
		&& len <= PM_IMAP_BOX && rb[len - 1] == 0)
	{
		memcpy(cur, rb, len);
	}
	if (pm_plat_store_get(h, 0, rb, sizeof rb, &len) != PM_OK || len < HEAD
		|| len > sizeof rb || memcmp(rb, MAGIC, 4) != 0)
	{
		pm_plat_store_close(h);
		return PM_OK;
	}
	pm_plat_store_close(h);
	n = rb[5];
	if (n < 1 || n > PM_FOLDERS_MAX) {
		return PM_OK;
	}
	f->delim = (char)rb[4];
	i = HEAD;
	for (k = 0; k < (unsigned long)n; k ++) {
		if (i + 2 > len) {
			break;
		}
		nl = strlen((const char *)rb + i + 1);
		if (nl == 0 || nl >= PM_IMAP_BOX || i + 2 + nl > len) {
			break;
		}
		f->b[k].flags = rb[i];
		memcpy(f->b[k].name, rb + i + 1, nl + 1);
		i += nl + 2;
	}
	if (k < (unsigned long)n || i != len) {
		pm_folders_init(f);
		return PM_OK;
	}
	f->n = n;
	pm_folders_order(f);
	return PM_OK;
}

int
pm_folders_save(const pm_folders *f, const char *store)
{
	unsigned long i, nl;
	long h;
	int k, err;

	memcpy(rb, MAGIC, 4);
	rb[4] = (unsigned char)f->delim;
	rb[5] = (unsigned char)f->n;
	i = HEAD;
	for (k = 0; k < f->n; k ++) {
		nl = strlen(f->b[k].name);
		rb[i] = f->b[k].flags;
		memcpy(rb + i + 1, f->b[k].name, nl + 1);
		i += nl + 2;
	}
	h = pm_plat_store_open(store);
	if (h < 0) {
		return (int)h;
	}
	err = pm_plat_store_put(h, 0, rb, i, NULL, 0);
	pm_plat_store_close(h);
	return err == PM_OK ? PM_OK : PM_ERR_STORE;
}

int
pm_folders_save_cur(const char *cur, const char *store)
{
	unsigned long len;
	long h;
	int err;

	h = pm_plat_store_open(store);
	if (h < 0) {
		return (int)h;
	}
	err = PM_OK;
	if (pm_plat_store_count(h) == 0) {
		/* Record 1 needs a record 0; an empty one reads as no list. */
		err = pm_plat_store_put(h, 0, "", 1, NULL, 0);
	}
	if (err == PM_OK) {
		len = strlen(cur) + 1;
		err = pm_plat_store_put(h, 1, cur, len, NULL, 0);
	}
	pm_plat_store_close(h);
	return err == PM_OK ? PM_OK : PM_ERR_STORE;
}

int
pm_folders_specials(const pm_folders *f, pm_imap *im)
{
	int i, t, a;

	/* Just INBOX: not listed yet. */
	if (f->n <= 1) {
		return 0;
	}
	t = a = -1;
	for (i = 0; i < f->n; i ++) {
		if ((f->b[i].flags & PM_BOX_TRASH) && (t < 0 || !(f->b[t].flags & PM_BOX_TRASH))) {
			t = i;
		} else if (t < 0 && pm_imap_trash_name(f->b[i].name, f->delim)) {
			t = i;   /* a list kept before a Trash by name was marked */
		}
		if ((f->b[i].flags & PM_BOX_ARCHIVE) && (a < 0 || !(f->b[a].flags & PM_BOX_ARCHIVE))) {
			a = i;
		} else if ((f->b[i].flags & PM_BOX_ALL) && a < 0) {
			a = i;
		}
	}
	/* Gmail lists both; without them it LISTs again, as Gmail's names are the fallback. */
	if ((t < 0 || a < 0) && (im->caps & PM_CAP_GMAIL)) {
		return 0;
	}
	strcpy(im->trash, t >= 0 ? f->b[t].name : "");
	strcpy(im->allmail, a >= 0 ? f->b[a].name : "");
	im->specials = 1;
	return 1;
}
