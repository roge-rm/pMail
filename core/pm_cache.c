/* The mail cache, see pm_cache.h. */
#include <string.h>

#include "pm_cache.h"
#include "pm_plat.h"

#define MAGIC        "pMC1"
#define VERSION      2UL
#define DIR_VERSION  1UL
#define HDR_REC_MAX  192
#define ATT_BYTES    74       /* type 12, subtype 16, name 40, size 4, enc, cs */
#define BF_MORE      1
#define BF_RESUME    2
#define BF_TEXT      4
#define BODY_FIXED   42       /* bytes before the decoder state */
#define ENV_BYTES    (PM_ENV_ID + PM_ENV_REFS + 2 * PM_ENV_ADDR + 2 * PM_ENV_LIST \
	+ PM_ENV_DATE + PM_ENV_SUBJ)
#define BODY_HEAD    (BODY_FIXED + sizeof(pm_textdec) + PM_IMAP_PARTS * ATT_BYTES + ENV_BYTES)
#define BODY_VERSION 2        /* 1 had no reply fields; still read */
#define SQUEEZE_MARGIN 2048UL /* dropped past what's needed when the store is full */

static void
put32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static unsigned long
get32(const unsigned char *p)
{
	return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16)
		| ((unsigned long)p[2] << 8) | (unsigned long)p[3];
}

/* Copy s into a fixed field of n bytes, NUL padded. */
static void
put_str(unsigned char *p, const char *s, int n)
{
	int i;

	for (i = 0; i < n; i ++) {
		p[i] = 0;
	}
	for (i = 0; i < n - 1 && s[i] != 0; i ++) {
		p[i] = (unsigned char)s[i];
	}
}

static void
get_str(char *out, const unsigned char *p, int n)
{
	memcpy(out, p, (unsigned long)n);
	out[n - 1] = 0;
}

/* Record plumbing */

static int
rec_len(pm_cache *c, unsigned long rec, unsigned long *len)
{
	return pm_plat_store_get(c->store, rec, NULL, 0, len);
}

/* Write a record that exists (or is the next new one) and keep the byte count. */
static int
rec_put(pm_cache *c, unsigned long rec, const void *a, unsigned long alen,
	const void *b, unsigned long blen)
{
	unsigned long old;
	int err;

	old = 0;
	if ((long)rec < pm_plat_store_count(c->store)) {
		err = rec_len(c, rec, &old);
		if (err != PM_OK) {
			return err;
		}
		old += PM_CACHE_OVERHEAD;
	}
	err = pm_plat_store_put(c->store, rec, a, alen, b, blen);
	if (err != PM_OK) {
		return err == PM_ERR_PARAM ? err : PM_ERR_STORE;
	}
	c->meta.used = c->meta.used - old + alen + blen + PM_CACHE_OVERHEAD;
	c->dirty_meta = 1;
	return PM_OK;
}

/* A record number to write next: a free one, or one past the end. */
static int
rec_alloc(pm_cache *c, unsigned long *rec)
{
	unsigned char b[4];
	unsigned long len;
	int err;

	if (c->meta.freehead == 0) {
		*rec = (unsigned long)pm_plat_store_count(c->store);
		return PM_OK;
	}
	err = pm_plat_store_get(c->store, c->meta.freehead, b, sizeof b, &len);
	if (err != PM_OK || len != 4) {
		return PM_ERR_CORRUPT;
	}
	*rec = c->meta.freehead;
	/* The record is still counted as free-list size until it's written. */
	c->meta.freehead = get32(b);
	c->dirty_meta = 1;
	return PM_OK;
}

/* Hand a record back: a 4-byte stub pointing to the next free one. */
static int
rec_free(pm_cache *c, unsigned long rec)
{
	unsigned char b[4];
	unsigned long len;
	int err;

	err = rec_len(c, rec, &len);
	if (err != PM_OK) {
		return err;
	}
	put32(b, c->meta.freehead);
	err = pm_plat_store_put(c->store, rec, b, 4, NULL, 0);
	if (err != PM_OK) {
		return PM_ERR_STORE;
	}
	/* The stub counts as a record of its own. */
	c->meta.used = c->meta.used - len + 4;
	c->meta.freehead = rec;
	c->dirty_meta = 1;
	return PM_OK;
}

static int
write_meta(pm_cache *c)
{
	int err;

	err = pm_plat_store_put(c->store, 0, &c->meta, sizeof c->meta, NULL, 0);
	c->dirty_meta = 0;
	return err == PM_OK ? PM_OK : PM_ERR_STORE;
}

static int
write_dir(pm_cache *c)
{
	int err;

	if (c->cur < 0) {
		return PM_OK;
	}
	err = pm_plat_store_put(c->store, c->meta.dir[c->cur], &c->dir,
		sizeof c->dir, NULL, 0);
	c->dirty_dir = 0;
	if (c->meta.nrec[c->cur] != c->dir.nh + c->dir.nb) {
		c->meta.nrec[c->cur] = c->dir.nh + c->dir.nb;
		c->dirty_meta = 1;
	}
	return err == PM_OK ? PM_OK : PM_ERR_STORE;
}

/* Write out what changed: directory, then meta. */
static int
commit(pm_cache *c)
{
	int err;

	err = PM_OK;
	if (c->dirty_dir) {
		err = write_dir(c);
	}
	if (c->dirty_meta && err == PM_OK) {
		err = write_meta(c);
	}
	return err;
}

/* Meta and store set up */

static int
fresh(pm_cache *c)
{
	int err;

	err = pm_plat_store_cut(c->store, 0);
	if (err != PM_OK) {
		return PM_ERR_STORE;
	}
	memset(&c->meta, 0, sizeof c->meta);
	memcpy(c->meta.magic, MAGIC, 4);
	c->meta.ver = VERSION;
	memset(&c->dir, 0, sizeof c->dir);
	c->cur = -1;
	c->dirty_dir = 0;
	err = pm_plat_store_put(c->store, 0, &c->meta, sizeof c->meta, NULL, 0);
	if (err != PM_OK) {
		return PM_ERR_STORE;
	}
	c->meta.used = sizeof c->meta + PM_CACHE_OVERHEAD;
	c->dirty_meta = 1;
	return commit(c);
}

/* The meta record as read back: counts and names inside their arrays. */
static int
meta_ok(const pm_cache_meta *m)
{
	unsigned long i;

	if (memcmp(m->magic, MAGIC, 4) != 0 || m->ver != VERSION
		|| m->nfolders > PM_CACHE_FOLDERS)
	{
		return 0;
	}
	for (i = 0; i < m->nfolders; i ++) {
		if (m->name[i][PM_CACHE_NAME - 1] != 0) {
			return 0;
		}
	}
	return 1;
}

/* A directory as read back: counts inside their arrays. */
static int
dir_ok(const pm_cache_dir *d)
{
	return d->ver == DIR_VERSION && d->nh <= PM_CACHE_HDRS
		&& d->nb <= PM_CACHE_BODIES;
}

/* A decoder state as read back: lengths and indexes inside their buffers. */
static int
dec_ok(const pm_textdec *d)
{
	return d->cs.need >= 0 && d->cs.need <= 4 && d->cs.nsaved >= 0
		&& d->cs.nsaved <= 4 && d->te.n >= 0 && d->te.n <= 4
		&& d->te.hex >= 0 && d->te.hex < 16
		&& d->html.tlen >= 0 && d->html.tlen < (int)sizeof d->html.tag
		&& d->html.elen >= 0 && d->html.elen < (int)sizeof d->html.ent;
}

int
pm_cache_open(pm_cache *c, const char *store, unsigned long budget,
	unsigned long body_cap)
{
	unsigned long len;
	long h;
	int err;

	memset(c, 0, sizeof *c);
	c->cur = -1;
	c->budget = budget;
	c->body_cap = body_cap > PM_CACHE_BODY_MAX ? PM_CACHE_BODY_MAX : body_cap;
	h = pm_plat_store_open(store);
	if (h < 0) {
		return (int)h;
	}
	c->store = h;
	if (pm_plat_store_count(h) > 0
		&& pm_plat_store_get(h, 0, &c->meta, sizeof c->meta, &len) == PM_OK
		&& len == sizeof c->meta && meta_ok(&c->meta))
	{
		return PM_OK;
	}
	err = fresh(c);
	if (err != PM_OK) {
		pm_plat_store_close(h);
	}
	return err;
}

void
pm_cache_close(pm_cache *c)
{
	commit(c);
	pm_plat_store_close(c->store);
	c->store = -1;
}

int
pm_cache_clear(pm_cache *c)
{
	return fresh(c);
}

void
pm_cache_usage(const pm_cache *c, unsigned long *used, unsigned long *budget)
{
	*used = c->meta.used;
	*budget = c->budget;
}

/* Directory entries */

static int
drop_hdr(pm_cache *c, int i)
{
	int err;

	err = rec_free(c, c->dir.hdr[i].rec);
	memmove(&c->dir.hdr[i], &c->dir.hdr[i + 1],
		sizeof c->dir.hdr[0] * (c->dir.nh - (unsigned long)i - 1));
	c->dir.nh --;
	c->dirty_dir = 1;
	return err;
}

static int
drop_body(pm_cache *c, int i)
{
	int err;

	err = rec_free(c, c->dir.body[i].rec);
	memmove(&c->dir.body[i], &c->dir.body[i + 1],
		sizeof c->dir.body[0] * (c->dir.nb - (unsigned long)i - 1));
	c->dir.nb --;
	c->dirty_dir = 1;
	return err;
}

static int
oldest_body(const pm_cache *c)
{
	unsigned long i, best;

	best = 0;
	for (i = 1; i < c->dir.nb; i ++) {
		if (c->dir.body[i].seq < c->dir.body[best].seq) {
			best = i;
		}
	}
	return (int)best;
}

/* Read folder k's directory into c->dir. */
static int
dir_read(pm_cache *c, int k)
{
	unsigned long len;

	if (pm_plat_store_get(c->store, c->meta.dir[k], &c->dir, sizeof c->dir,
		&len) != PM_OK || len != sizeof c->dir || !dir_ok(&c->dir))
	{
		return PM_ERR_CORRUPT;
	}
	return PM_OK;
}

/* The folder other than the current one opened longest ago, with records if full is set; -1 if none. */
static int
lru_folder(const pm_cache *c, int full)
{
	unsigned long i;
	int best;

	best = -1;
	for (i = 0; i < c->meta.nfolders; i ++) {
		if ((int)i == c->cur || (full && c->meta.nrec[i] == 0)) {
			continue;
		}
		if (best < 0 || c->meta.last[i] < c->meta.last[best]) {
			best = (int)i;
		}
	}
	return best;
}

/*
 * Trim folder k, not the current one, until need more bytes fit (or it's
 * empty), or empty it all if need is ~0. Its directory takes c->dir for a
 * while: the current one is written first and read back after.
 */
static int
trim_folder(pm_cache *c, int k, unsigned long need)
{
	int cur, err, rerr;

	cur = c->cur;
	err = commit(c);
	if (err != PM_OK) {
		return err;
	}
	c->cur = k;
	err = dir_read(c, k);
	if (err != PM_OK) {
		/* Unreadable: leave its records until the cache is cleared. */
		c->meta.nrec[k] = 0;
		c->dirty_meta = 1;
		c->dir.nh = c->dir.nb = 0;
		err = PM_OK;
	} else {
		while ((need == ~0UL || c->meta.used + need > c->budget)
			&& (c->dir.nb > 0 || c->dir.nh > 0) && err == PM_OK)
		{
			if (c->dir.nb > 0) {
				err = drop_body(c, oldest_body(c));
			} else {
				err = drop_hdr(c, (int)c->dir.nh - 1);
			}
		}
		if (c->dir.nh == 0) {
			/* Emptied: fetch its newest again from scratch next time. */
			c->dir.highuid = 0;
			c->dirty_dir = 1;
		}
		rerr = commit(c);
		if (err == PM_OK) {
			err = rerr;
		}
	}
	c->cur = cur;
	if (cur >= 0) {
		rerr = dir_read(c, cur);
		if (err == PM_OK) {
			err = rerr;
		}
	}
	return err;
}

/*
 * Drop what's needed so need more bytes fit in the budget: other folders
 * first, the one opened longest ago first, then in the current folder
 * the bodies opened longest ago and then the oldest headers.
 */
static int
make_room(pm_cache *c, unsigned long need)
{
	int err, k;

	while (c->meta.used + need > c->budget) {
		k = lru_folder(c, 1);
		if (k >= 0) {
			err = trim_folder(c, k, need);
		} else if (c->cur < 0) {
			return PM_ERR_NOMEM;
		} else if (c->dir.nb > 0) {
			err = drop_body(c, oldest_body(c));
		} else if (c->dir.nh > 0) {
			err = drop_hdr(c, (int)c->dir.nh - 1);
			if (err == PM_OK && c->dir.nh == 0) {
				/* Emptied: fetch its newest again from scratch next time. */
				c->dir.highuid = 0;
				c->dirty_dir = 1;
			}
		} else {
			return PM_ERR_NOMEM;
		}
		if (err != PM_OK) {
			return err;
		}
	}
	return PM_OK;
}

/*
 * The store is full: drop what the budget would drop first until need
 * more bytes (and a margin) have gone. PM_OK if anything went.
 */
static int
squeeze(pm_cache *c, unsigned long need)
{
	unsigned long budget, before;

	budget = c->budget;
	before = c->meta.used;
	c->budget = c->meta.used;
	make_room(c, need + SQUEEZE_MARGIN);
	c->budget = budget;
	return c->meta.used < before ? PM_OK : PM_ERR_STORE;
}

int
pm_cache_squeeze(pm_cache *c, unsigned long need)
{
	int err;

	err = squeeze(c, need);
	commit(c);
	return err;
}

/* Undo rec_alloc of a record that couldn't be written: back on the free list if it came from there. */
static void
give_back(pm_cache *c, unsigned long rec, unsigned long head)
{
	if (rec == head) {
		c->meta.freehead = head;
		c->dirty_meta = 1;
	}
}

/*
 * A new record of a then b, in *rec. When the store is full the cache is
 * trimmed as the budget would and it's tried once more.
 */
static int
rec_new(pm_cache *c, unsigned long *rec, const void *a, unsigned long alen,
	const void *b, unsigned long blen)
{
	unsigned long head;
	int err, tries;

	for (tries = 0; ; tries ++) {
		head = c->meta.freehead;
		err = rec_alloc(c, rec);
		if (err != PM_OK) {
			return err;
		}
		err = rec_put(c, *rec, a, alen, b, blen);
		if (err == PM_OK) {
			return PM_OK;
		}
		give_back(c, *rec, head);
		if (err != PM_ERR_STORE || tries > 0
			|| squeeze(c, alen + blen + PM_CACHE_OVERHEAD) != PM_OK)
		{
			return err;
		}
	}
}

int
pm_cache_set_budget(pm_cache *c, unsigned long budget)
{
	int err;

	c->budget = budget;
	err = make_room(c, 0);
	if (err == PM_ERR_NOMEM) {
		err = PM_OK;
	}
	if (err == PM_OK) {
		err = commit(c);
	}
	return err;
}

/* Folders */

static void
wipe_dir(pm_cache *c)
{
	while (c->dir.nb > 0) {
		drop_body(c, 0);
	}
	while (c->dir.nh > 0) {
		drop_hdr(c, 0);
	}
}

/* Drop folder k, not the current one, and everything in it from the table. */
static int
drop_folder(pm_cache *c, int k)
{
	unsigned long n;
	int err;

	err = trim_folder(c, k, ~0UL);
	if (err == PM_OK) {
		err = rec_free(c, c->meta.dir[k]);
	}
	if (err != PM_OK) {
		return err;
	}
	n = c->meta.nfolders - (unsigned long)k - 1;
	memmove(c->meta.name[k], c->meta.name[k + 1], PM_CACHE_NAME * n);
	memmove(&c->meta.dir[k], &c->meta.dir[k + 1], sizeof c->meta.dir[0] * n);
	memmove(&c->meta.last[k], &c->meta.last[k + 1], sizeof c->meta.last[0] * n);
	memmove(&c->meta.nrec[k], &c->meta.nrec[k + 1], sizeof c->meta.nrec[0] * n);
	c->meta.nfolders --;
	if (c->cur > k) {
		c->cur --;
	}
	c->dirty_meta = 1;
	return PM_OK;
}

int
pm_cache_folder(pm_cache *c, const char *name)
{
	unsigned long i, rec, head;
	int err, tries;

	if (strlen(name) >= PM_CACHE_NAME) {
		return PM_ERR_PARAM;
	}
	err = commit(c);
	if (err != PM_OK) {
		return err;
	}
	c->cur = -1;
	for (i = 0; i < c->meta.nfolders; i ++) {
		if (strcmp(c->meta.name[i], name) == 0) {
			if (dir_read(c, (int)i) != PM_OK) {
				/* Not readable: the cache is only a copy, start again. */
				err = fresh(c);
				if (err != PM_OK) {
					return err;
				}
				break;
			}
			c->cur = (int)i;
			c->meta.last[i] = ++ c->meta.useseq;
			c->dirty_meta = 1;
			return commit(c);
		}
	}
	if (c->meta.nfolders >= PM_CACHE_FOLDERS) {
		err = drop_folder(c, lru_folder(c, 0));
		if (err != PM_OK) {
			return err;
		}
	}
	for (tries = 0; ; tries ++) {
		head = c->meta.freehead;
		err = rec_alloc(c, &rec);
		if (err != PM_OK) {
			return err;
		}
		memset(&c->dir, 0, sizeof c->dir);
		c->dir.ver = DIR_VERSION;
		err = rec_put(c, rec, &c->dir, sizeof c->dir, NULL, 0);
		if (err == PM_OK) {
			break;
		}
		give_back(c, rec, head);
		/* No folder is current, so only the others give way. */
		if (err != PM_ERR_STORE || tries > 0
			|| squeeze(c, sizeof c->dir + PM_CACHE_OVERHEAD) != PM_OK)
		{
			commit(c);
			return err;
		}
	}
	i = c->meta.nfolders;
	memset(c->meta.name[i], 0, PM_CACHE_NAME);
	strcpy(c->meta.name[i], name);
	c->meta.dir[i] = rec;
	c->meta.last[i] = ++ c->meta.useseq;
	c->meta.nrec[i] = 0;
	c->meta.nfolders ++;
	c->cur = (int)i;
	return commit(c);
}

unsigned long
pm_cache_uidvalidity(const pm_cache *c)
{
	return c->cur >= 0 ? c->dir.uidvalidity : 0;
}

unsigned long
pm_cache_highuid(const pm_cache *c)
{
	return c->cur >= 0 ? c->dir.highuid : 0;
}

int
pm_cache_count(const pm_cache *c)
{
	return c->cur >= 0 ? (int)c->dir.nh : 0;
}

int
pm_cache_body_count(const pm_cache *c)
{
	return c->cur >= 0 ? (int)c->dir.nb : 0;
}

/* Headers */

/* uid 4, size 4, when 4, flags 1, then from, subject and date, each NUL-ended. */
static unsigned long
hdr_pack(const pm_imap_hdr *h, unsigned char *p)
{
	unsigned long n;

	put32(p, h->uid);
	put32(p + 4, h->size);
	put32(p + 8, h->when);
	p[12] = h->flags;
	n = 13;
	strcpy((char *)p + n, h->from);
	n += strlen(h->from) + 1;
	strcpy((char *)p + n, h->subject);
	n += strlen(h->subject) + 1;
	strcpy((char *)p + n, h->date);
	n += strlen(h->date) + 1;
	return n;
}

/* 1 if there's a NUL in the n bytes at s. */
static int
has_nul(const char *s, unsigned long n)
{
	for (; n > 0; s ++, n --) {
		if (*s == 0) {
			return 1;
		}
	}
	return 0;
}

static void
copy_cut(char *dst, unsigned long max, const char *src)
{
	unsigned long n;

	n = strlen(src);
	if (n >= max) {
		n = max - 1;
	}
	memcpy(dst, src, n);
	dst[n] = 0;
}

static int
hdr_unpack(const unsigned char *p, unsigned long len, pm_imap_hdr *h)
{
	const char *s, *end;

	if (len < 16) {
		return PM_ERR_CORRUPT;
	}
	memset(h, 0, sizeof *h);
	h->uid = get32(p);
	h->size = get32(p + 4);
	h->when = get32(p + 8);
	h->flags = p[12];
	s = (const char *)p + 13;
	end = (const char *)p + len;
	if (!has_nul(s, (unsigned long)(end - s))) {
		return PM_ERR_CORRUPT;
	}
	copy_cut(h->from, sizeof h->from, s);
	s += strlen(s) + 1;
	if (s >= end || !has_nul(s, (unsigned long)(end - s))) {
		return PM_ERR_CORRUPT;
	}
	copy_cut(h->subject, sizeof h->subject, s);
	s += strlen(s) + 1;
	if (s >= end || !has_nul(s, (unsigned long)(end - s))) {
		return PM_ERR_CORRUPT;
	}
	copy_cut(h->date, sizeof h->date, s);
	return PM_OK;
}

static int
hdr_read(pm_cache *c, int i, pm_imap_hdr *h)
{
	unsigned char b[HDR_REC_MAX];
	unsigned long len;
	int err;

	err = pm_plat_store_get(c->store, c->dir.hdr[i].rec, b, sizeof b, &len);
	if (err != PM_OK) {
		return err;
	}
	if (len > sizeof b) {
		return PM_ERR_CORRUPT;
	}
	err = hdr_unpack(b, len, h);
	if (err == PM_OK && h->uid != c->dir.hdr[i].uid) {
		err = PM_ERR_CORRUPT;
	}
	return err;
}

int
pm_cache_hdr(pm_cache *c, int i, pm_imap_hdr *h)
{
	if (c->cur < 0 || i < 0 || (unsigned long)i >= c->dir.nh) {
		return PM_ERR_NOENT;
	}
	return hdr_read(c, i, h);
}

int
pm_cache_hdr_flags(pm_cache *c, unsigned long uid, unsigned char flags)
{
	unsigned char b[HDR_REC_MAX];
	pm_imap_hdr h;
	unsigned long i, len;
	int err;

	for (i = 0; c->cur >= 0 && i < c->dir.nh; i ++) {
		if (c->dir.hdr[i].uid != uid) {
			continue;
		}
		err = hdr_read(c, (int)i, &h);
		if (err != PM_OK || h.flags == flags) {
			return err;
		}
		h.flags = flags;
		len = hdr_pack(&h, b);
		err = rec_put(c, c->dir.hdr[i].rec, b, len, NULL, 0);
		return err != PM_OK ? err : commit(c);
	}
	return PM_ERR_NOENT;
}

static int body_find(const pm_cache *c, unsigned long uid);

int
pm_cache_hdr_find(const pm_cache *c, unsigned long uid)
{
	unsigned long i;

	for (i = 0; c->cur >= 0 && i < c->dir.nh; i ++) {
		if (c->dir.hdr[i].uid == uid) {
			return (int)i;
		}
	}
	return -1;
}

int
pm_cache_drop(pm_cache *c, unsigned long uid)
{
	int i, bi, err;

	i = pm_cache_hdr_find(c, uid);
	if (i < 0) {
		return PM_ERR_NOENT;
	}
	err = PM_OK;
	bi = body_find(c, uid);
	if (bi >= 0) {
		err = drop_body(c, bi);
	}
	if (err == PM_OK) {
		err = drop_hdr(c, i);
	}
	if (err == PM_OK) {
		err = commit(c);
	} else {
		commit(c);
	}
	return err;
}

int
pm_cache_refetch(pm_cache *c, const char *name)
{
	char prev[PM_CACHE_NAME];
	unsigned long i;
	int err, rerr;

	for (i = 0; i < c->meta.nfolders; i ++) {
		if (strcmp(c->meta.name[i], name) == 0) {
			break;
		}
	}
	if (i >= c->meta.nfolders) {
		return PM_OK;
	}
	prev[0] = 0;
	if (c->cur >= 0 && (unsigned long)c->cur != i) {
		strcpy(prev, c->meta.name[c->cur]);
	}
	if ((unsigned long)c->cur != i) {
		err = pm_cache_folder(c, name);
		if (err != PM_OK) {
			return err;
		}
	}
	wipe_dir(c);
	c->dir.highuid = 0;
	c->dirty_dir = 1;
	err = commit(c);
	if (prev[0] != 0) {
		rerr = pm_cache_folder(c, prev);
		if (err == PM_OK) {
			err = rerr;
		}
	}
	return err;
}

static int
hdrs_add(pm_cache *c, const pm_imap_hdr *h, int n)
{
	unsigned char b[HDR_REC_MAX];
	unsigned long len, rec;
	int i, err;

	/* Oldest of the new ones first, each going in at the front. */
	for (i = n - 1; i >= 0; i --) {
		if (h[i].uid <= c->dir.highuid) {
			continue;
		}
		if (h[i].flags & PM_IMAP_DELETED) {
			/* Moved away by a client without UIDPLUS, waiting for an expunge. */
			c->dir.highuid = h[i].uid;
			c->dirty_dir = 1;
			continue;
		}
		len = hdr_pack(&h[i], b);
		if (c->dir.nh >= PM_CACHE_HDRS) {
			int bi;

			bi = body_find(c, c->dir.hdr[c->dir.nh - 1].uid);
			if (bi >= 0) {
				err = drop_body(c, bi);
				if (err != PM_OK) {
					return err;
				}
			}
			err = drop_hdr(c, (int)c->dir.nh - 1);
			if (err != PM_OK) {
				return err;
			}
		}
		err = make_room(c, len + PM_CACHE_OVERHEAD);
		if (err != PM_OK) {
			return err;
		}
		err = rec_new(c, &rec, b, len, NULL, 0);
		if (err != PM_OK) {
			return err;
		}
		memmove(&c->dir.hdr[1], &c->dir.hdr[0],
			sizeof c->dir.hdr[0] * c->dir.nh);
		c->dir.hdr[0].uid = h[i].uid;
		c->dir.hdr[0].rec = rec;
		c->dir.nh ++;
		c->dir.highuid = h[i].uid;
		c->dirty_dir = 1;
	}
	return PM_OK;
}

int
pm_cache_hdr_add(pm_cache *c, const pm_imap_hdr *h, int n)
{
	int err;

	if (c->cur < 0) {
		return PM_ERR_PARAM;
	}
	err = hdrs_add(c, h, n);
	commit(c);
	return err;
}

int
pm_cache_check_validity(pm_cache *c, unsigned long uidvalidity)
{
	if (c->cur < 0) {
		return PM_ERR_PARAM;
	}
	if (c->dir.uidvalidity == uidvalidity) {
		return 0;
	}
	wipe_dir(c);
	c->dir.uidvalidity = uidvalidity;
	c->dir.highuid = 0;
	c->dirty_dir = 1;
	return commit(c) == PM_OK ? 1 : PM_ERR_STORE;
}

/* Sync */

int
pm_cache_sync(pm_cache *c, pm_imap *im, pm_imap_hdr *tmp, int tmpmax,
	int *nnew)
{
	pm_imap_flag *fl;
	pm_imap_hdr h;
	unsigned long over, lo, hi, fmax;
	int n, nf, i, j, err, found, initial;

	*nnew = 0;
	if (c->cur < 0 || tmpmax < 10) {
		return PM_ERR_PARAM;
	}
	if (pm_cache_check_validity(c, im->uidvalidity) < 0) {
		return PM_ERR_STORE;
	}

	n = 0;
	over = 0;
	initial = c->dir.highuid == 0;
	if (initial) {
		err = pm_imap_headers(im, 0, tmp, tmpmax < PM_CACHE_HDRS ? tmpmax
			: PM_CACHE_HDRS, &n);
	} else if (im->uidnext != 0 && im->uidnext <= c->dir.highuid + 1) {
		err = PM_OK;
	} else {
		err = pm_imap_headers_uid(im, c->dir.highuid + 1, tmp, tmpmax, &n,
			&over);
	}
	if (err != PM_OK) {
		return err;
	}
	if (over > 0) {
		/* Some new ones were left out: drop the old ones, no gap. */
		wipe_dir(c);
		c->dir.highuid = 0;
	}
	lo = c->dir.nh > 0 ? c->dir.hdr[c->dir.nh - 1].uid : 0;
	hi = c->dir.nh > 0 ? c->dir.hdr[0].uid : 0;
	err = hdrs_add(c, tmp, n);
	if (err != PM_OK) {
		commit(c);
		return err;
	}
	*nnew = n;

	/* Flags of the older ones, and whichever the server dropped. */
	if (!initial && over == 0 && lo != 0 && hi >= lo) {
		fl = (pm_imap_flag *)tmp;
		fmax = (unsigned long)tmpmax * sizeof *tmp / sizeof *fl;
		err = pm_imap_flags(im, lo, hi, fl, (int)fmax, &nf, &over);
		if (err != PM_OK) {
			commit(c);
			return err;
		}
		for (i = (int)c->dir.nh - 1; i >= 0; i --) {
			if (c->dir.hdr[i].uid > hi) {
				continue;   /* new ones, flags are fresh */
			}
			found = -1;
			for (j = 0; j < nf; j ++) {
				if (fl[j].uid == c->dir.hdr[i].uid) {
					found = j;
					break;
				}
			}
			if (found < 0) {
				if (over == 0) {
					/* Gone from the server. */
					for (j = 0; (unsigned long)j < c->dir.nb; j ++) {
						if (c->dir.body[j].uid == c->dir.hdr[i].uid) {
							drop_body(c, j);
							break;
						}
					}
					drop_hdr(c, i);
				}
				continue;
			}
			if (hdr_read(c, i, &h) == PM_OK && h.flags != fl[found].flags) {
				unsigned char b[HDR_REC_MAX];
				unsigned long len;

				h.flags = fl[found].flags;
				len = hdr_pack(&h, b);
				if (rec_put(c, c->dir.hdr[i].rec, b, len, NULL, 0) != PM_OK) {
					break;
				}
			}
		}
	}
	return commit(c);
}

/* Bodies */

static int
body_find(const pm_cache *c, unsigned long uid)
{
	unsigned long i;

	if (c->cur < 0) {
		return -1;
	}
	for (i = 0; i < c->dir.nb; i ++) {
		if (c->dir.body[i].uid == uid) {
			return (int)i;
		}
	}
	return -1;
}

int
pm_cache_has_body(const pm_cache *c, unsigned long uid)
{
	return body_find(c, uid) >= 0;
}

/*
 * Body record: 0 version, 1 flags, 2 parts dropped, 3 attachment count,
 * 4 transfer encoding, 5 charset, 6 html, 7 pad, 8 uid, 12 part size,
 * 16 offset, 20 text length, 24 section (16), 40 decoder state length (2),
 * then the decoder state, the attachments, the reply fields, the text.
 * The reply fields (version 2) are the pm_imap_env strings each ending
 * in a NUL, or nothing if they weren't fetched; their length is what's
 * left over.
 */

static char *
env_str(pm_imap_env *e, int f)
{
	switch (f) {
	case 0: return e->msgid;
	case 1: return e->refs;
	case 2: return e->from;
	case 3: return e->replyto;
	case 4: return e->to;
	case 5: return e->cc;
	case 6: return e->date;
	default: return e->subject;
	}
}

static const unsigned short env_max[PM_ENV_FIELDS] = {
	PM_ENV_ID, PM_ENV_REFS, PM_ENV_ADDR, PM_ENV_ADDR, PM_ENV_LIST, PM_ENV_LIST,
	PM_ENV_DATE, PM_ENV_SUBJ
};

/* Reads n bytes of reply fields into e. 0 if they don't parse. */
static int
env_get(pm_imap_env *e, const unsigned char *p, unsigned long n)
{
	unsigned long pos, i;
	int f;

	memset(e, 0, sizeof *e);
	if (n == 0) {
		return 1;
	}
	pos = 0;
	for (f = 0; f < PM_ENV_FIELDS; f ++) {
		for (i = pos; i < n && p[i] != 0; i ++) {
		}
		if (i >= n || i - pos >= env_max[f]) {
			return 0;
		}
		memcpy(env_str(e, f), p + pos, i - pos + 1);
		pos = i + 1;
	}
	if (pos != n) {
		return 0;
	}
	e->have = 1;
	return 1;
}
int
pm_cache_body_put(pm_cache *c, const pm_imap_msg *m, const pm_imap_body *b,
	const char *text, unsigned long len)
{
	unsigned char head[BODY_HEAD], *p;
	unsigned long rec, total, flags, elen, cap;
	int i, err, na;

	if (c->cur < 0) {
		return PM_ERR_PARAM;
	}
	na = 0;
	for (i = 0; i < m->nparts; i ++) {
		if (m->part[i].attach) {
			na ++;
		}
	}
	elen = 0;
	if (m->env.have) {
		for (i = 0; i < PM_ENV_FIELDS; i ++) {
			elen += strlen(env_str((pm_imap_env *)&m->env, i)) + 1;
		}
	}
	/* The whole record, decoder state and all, has to fit the reader's buffer. */
	cap = PM_CACHE_BODY_BUF - 1 - BODY_FIXED - sizeof b->dec
		- (unsigned long)na * ATT_BYTES - elen;
	if (cap > c->body_cap) {
		cap = c->body_cap;
	}
	flags = 0;
	if (b->more) {
		flags |= BF_MORE;
	}
	flags |= BF_RESUME;
	if (len > cap) {
		len = cap;
		flags |= BF_MORE;
		flags &= ~(unsigned long)BF_RESUME;
	}
	if (m->text >= 0) {
		flags |= BF_TEXT;
	}
	memset(head, 0, BODY_FIXED);
	head[0] = BODY_VERSION;
	head[1] = (unsigned char)flags;
	head[2] = (unsigned char)m->dropped;
	head[3] = (unsigned char)na;
	head[4] = (unsigned char)b->dec.te.te;
	head[5] = (unsigned char)b->dec.cs.cs;
	head[6] = (unsigned char)b->dec.is_html;
	put32(head + 8, b->uid);
	put32(head + 12, b->size);
	put32(head + 16, b->offset);
	put32(head + 20, len);
	put_str(head + 24, b->section, 16);
	p = head + BODY_FIXED;
	if (flags & BF_RESUME) {
		head[40] = (unsigned char)(sizeof b->dec >> 8);
		head[41] = (unsigned char)sizeof b->dec;
		memcpy(p, &b->dec, sizeof b->dec);
		p += sizeof b->dec;
	}
	for (i = 0; i < m->nparts; i ++) {
		const pm_imap_part *a;

		a = &m->part[i];
		if (!a->attach) {
			continue;
		}
		put_str(p, a->type, 12);
		put_str(p + 12, a->subtype, 16);
		put_str(p + 28, a->name, PM_IMAP_NAME);
		put32(p + 68, a->size);
		p[72] = a->enc;
		p[73] = a->cs;
		p += ATT_BYTES;
	}
	if (m->env.have) {
		pm_imap_env *e = (pm_imap_env *)&m->env;

		for (i = 0; i < PM_ENV_FIELDS; i ++) {
			unsigned long n = strlen(env_str(e, i)) + 1;

			memcpy(p, env_str(e, i), n);
			p += n;
		}
	}
	if ((unsigned long)(p - head) > sizeof head) {
		return PM_ERR_PARAM;
	}
	total = (unsigned long)(p - head) + len;

	i = body_find(c, b->uid);
	if (i >= 0) {
		err = drop_body(c, i);
		if (err != PM_OK) {
			return err;
		}
	}
	if (c->dir.nb >= PM_CACHE_BODIES) {
		err = drop_body(c, oldest_body(c));
		if (err != PM_OK) {
			return err;
		}
	}
	err = make_room(c, total + PM_CACHE_OVERHEAD);
	if (err == PM_OK) {
		err = rec_new(c, &rec, head, (unsigned long)(p - head), text, len);
	}
	if (err != PM_OK) {
		commit(c);
		return err;
	}
	c->dir.body[c->dir.nb].uid = b->uid;
	c->dir.body[c->dir.nb].rec = rec;
	c->dir.body[c->dir.nb].seq = ++ c->dir.seq;
	c->dir.nb ++;
	c->dirty_dir = 1;
	return commit(c);
}

int
pm_cache_body_get(pm_cache *c, unsigned long uid, pm_imap_msg *m,
	pm_imap_body *b, char *buf, unsigned long max, unsigned long *len,
	int *restart)
{
	const unsigned char *p;
	unsigned long total, tlen, dlen, elen, flags;
	int i, k, na, err;

	*len = 0;
	*restart = 0;
	i = body_find(c, uid);
	if (i < 0) {
		return PM_ERR_NOENT;
	}
	err = pm_plat_store_get(c->store, c->dir.body[i].rec, buf, max, &total);
	if (err != PM_OK) {
		return err;
	}
	if (total > max - 1 || total < BODY_FIXED) {
		return PM_ERR_CORRUPT;
	}
	p = (const unsigned char *)buf;
	flags = p[1];
	na = p[3];
	tlen = get32(p + 20);
	dlen = ((unsigned long)p[40] << 8) | p[41];
	if ((p[0] != 1 && p[0] != BODY_VERSION) || na > PM_IMAP_PARTS || dlen > total
		|| get32(p + 8) != uid
		|| BODY_FIXED + dlen + (unsigned long)na * ATT_BYTES + tlen > total
		|| (p[0] == 1 && BODY_FIXED + dlen + (unsigned long)na * ATT_BYTES + tlen != total))
	{
		return PM_ERR_CORRUPT;
	}
	elen = total - BODY_FIXED - dlen - (unsigned long)na * ATT_BYTES - tlen;

	memset(m, 0, sizeof *m);
	m->uid = uid;
	m->nparts = na;
	m->dropped = p[2];
	m->text = (flags & BF_TEXT) ? 0 : -1;
	m->text_html = p[6];
	memset(b, 0, sizeof *b);
	b->uid = uid;
	b->size = get32(p + 12);
	b->offset = get32(p + 16);
	b->more = (flags & BF_MORE) != 0;
	get_str(b->section, p + 24, 16);
	if ((flags & BF_RESUME) && dlen == sizeof b->dec) {
		memcpy(&b->dec, p + BODY_FIXED, sizeof b->dec);
		if (!dec_ok(&b->dec)) {
			return PM_ERR_CORRUPT;
		}
	} else {
		pm_textdec_init(&b->dec, p[4], p[5], p[6]);
		if (b->more) {
			b->offset = 0;
			*restart = 1;
		}
	}
	p += BODY_FIXED + dlen;
	for (k = 0; k < na; k ++) {
		pm_imap_part *a;

		a = &m->part[k];
		get_str(a->type, p, 12);
		get_str(a->subtype, p + 12, 16);
		get_str(a->name, p + 28, PM_IMAP_NAME);
		a->size = get32(p + 68);
		a->enc = p[72];
		a->cs = p[73];
		a->attach = 1;
		p += ATT_BYTES;
	}
	if (!env_get(&m->env, p, elen)) {
		return PM_ERR_CORRUPT;
	}
	p += elen;
	memmove(buf, p, tlen);
	buf[tlen] = 0;
	*len = tlen;

	c->dir.body[i].seq = ++ c->dir.seq;
	c->dirty_dir = 1;
	return commit(c);
}
