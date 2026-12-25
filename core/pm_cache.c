/* The mail cache, see pm_cache.h. */
#include <stddef.h>
#include <string.h>

#include "pm_cache.h"
#include "pm_lock.h"
#include "pm_plat.h"
#include "pm_prog.h"
#include "pm_util.h"

#define MAGIC        "pMC1"
#define VERSION      2UL
#define DIR_VERSION  2UL      /* 1 had no flags in the header entries; brought up to date */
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
#define SH           PM_LOCK_REC_HEAD      /* room left before plain bytes for the seal */
#define HDR_BUF      (SH + HDR_REC_MAX + 16)
#define META_BUF     (SH + sizeof(pm_cache_meta) + 16)
#define PIECE        256      /* text sealed and written at a time */
#define ERR_PLAIN    (-1000)  /* rec_get: a plain record refused under pm_lock_stores.strict */

/* A version 1 directory's header entry. */
typedef struct {
	unsigned long uid, rec;
} hent1;

#define DIR1_LEN     (offsetof(pm_cache_dir, hdr) + PM_CACHE_HDRS * sizeof(hent1) \
	+ PM_CACHE_BODIES * sizeof(pm_cache_bent))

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
	c->meta.freehead = pm_get32(b);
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
	pm_put32(b, c->meta.freehead);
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

/* Sealed or plain as pm_lock_stores says; the folder names are in it. */
static int
write_meta(pm_cache *c)
{
	unsigned char b[META_BUF];
	int err;

	c->dirty_meta = 0;
	if (pm_lock_stores.seal == NULL) {
		err = pm_plat_store_put(c->store, 0, &c->meta, sizeof c->meta, NULL, 0);
		return err == PM_OK ? PM_OK : PM_ERR_STORE;
	}
	memcpy(b + SH, &c->meta, sizeof c->meta);
	err = pm_lock_rec_seal(&pm_lock_stores, PM_LOCK_KIND_META, 0, b, sizeof c->meta);
	if (err == PM_OK) {
		err = pm_plat_store_put(c->store, 0, b, sizeof b, NULL, 0);
		err = err == PM_OK ? PM_OK : PM_ERR_STORE;
	}
	pm_wipe(b, sizeof b);
	return err;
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
	err = write_meta(c);
	if (err != PM_OK) {
		return err;
	}
	c->meta.used = sizeof c->meta + PM_CACHE_OVERHEAD;
	if (pm_lock_stores.seal != NULL) {
		c->meta.used += PM_LOCK_REC_OVERHEAD;
	}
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

unsigned long pm_cache_body_buf = PM_CACHE_BODY_BUF;

int
pm_cache_open(pm_cache *c, const char *store, unsigned long budget,
	unsigned long body_cap)
{
	unsigned char b[META_BUF];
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
		&& pm_plat_store_get(h, 0, b, sizeof b, &len) == PM_OK)
	{
		if (len == sizeof b && pm_lock_rec_sealed(b, len)) {
			/* Sealed: without the key it stays as it is. */
			err = pm_lock_rec_open(&pm_lock_stores, PM_LOCK_KIND_META, 0, b, len, NULL);
			if (err == PM_ERR_LOCKED) {
				pm_plat_store_close(h);
				return err;
			}
			if (err == PM_OK) {
				memcpy(&c->meta, b + SH, sizeof c->meta);
				len = sizeof c->meta;
			}
			pm_wipe(b, sizeof b);
		} else if (len == sizeof c->meta && !pm_lock_stores.strict) {
			memcpy(&c->meta, b, sizeof c->meta);
		}
		if (len == sizeof c->meta && meta_ok(&c->meta)) {
			return PM_OK;
		}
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

static int hdr_read(pm_cache *c, int i, pm_imap_hdr *h);

/*
 * A version 1 directory read into c->dir as it was stored: the entries
 * are spread out in place to take their flags, read from each header
 * (0 for one that can't be read). k becomes the current folder for it.
 */
static void
dir_upgrade(pm_cache *c, int k)
{
	static pm_imap_hdr h;
	unsigned char *p;
	hent1 e;
	int i;

	p = (unsigned char *)&c->dir;
	memmove(c->dir.body, p + offsetof(pm_cache_dir, hdr) + PM_CACHE_HDRS * sizeof(hent1),
		PM_CACHE_BODIES * sizeof(pm_cache_bent));
	for (i = PM_CACHE_HDRS - 1; i >= 0; i --) {
		memcpy(&e, p + offsetof(pm_cache_dir, hdr) + (unsigned long)i * sizeof(hent1),
			sizeof e);
		memset(&c->dir.hdr[i], 0, sizeof c->dir.hdr[i]);
		c->dir.hdr[i].uid = e.uid;
		c->dir.hdr[i].rec = e.rec;
	}
	c->dir.ver = DIR_VERSION;
	c->cur = k;
	c->meta.used += sizeof c->dir - DIR1_LEN;
	c->dirty_meta = 1;
	for (i = 0; (unsigned long)i < c->dir.nh; i ++) {
		if (hdr_read(c, i, &h) == PM_OK) {
			c->dir.hdr[i].flags = h.flags;
		}
	}
	pm_wipe(&h, sizeof h);
	c->dirty_dir = 1;
}

/*
 * Read folder k's directory into c->dir. One from before the flags were
 * kept is brought up to date, k current while it is (the caller makes k
 * current or puts the current one back after).
 */
static int
dir_read(pm_cache *c, int k)
{
	unsigned long len;

	if (pm_plat_store_get(c->store, c->meta.dir[k], &c->dir, sizeof c->dir,
		&len) != PM_OK)
	{
		return PM_ERR_CORRUPT;
	}
	if (len == DIR1_LEN && c->dir.ver == 1 && c->dir.nh <= PM_CACHE_HDRS
		&& c->dir.nb <= PM_CACHE_BODIES)
	{
		dir_upgrade(c, k);
		return PM_OK;
	}
	if (len != sizeof c->dir || !dir_ok(&c->dir)) {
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

#define TRIM_CLEARED 1

/*
 * Trim folder k, not the current one, until need more bytes fit (or it's
 * empty), or empty it all if need is ~0. Its directory takes c->dir for a
 * while: the current one is written first and read back after. TRIM_CLEARED
 * if k couldn't be read and the whole cache was started again, the current
 * folder empty.
 */
static int
trim_folder(pm_cache *c, int k, unsigned long need)
{
	char name[PM_CACHE_NAME];
	int cur, err, rerr;

	cur = c->cur;
	err = commit(c);
	if (err != PM_OK) {
		return err;
	}
	c->cur = k;
	err = dir_read(c, k);
	if (err != PM_OK) {
		/* Its records can't be found to free them: the cache is only a copy, start again. */
		if (cur >= 0) {
			memcpy(name, c->meta.name[cur], PM_CACHE_NAME);
		}
		err = fresh(c);
		if (err == PM_OK && cur >= 0) {
			err = pm_cache_folder(c, name);
		}
		return err == PM_OK ? TRIM_CLEARED : err;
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
			if (err == TRIM_CLEARED) {
				err = PM_OK;
			}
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

/*
 * A new record of the len plain bytes at b + SH (b has room for the seal
 * around them) and then tlen bytes of text (none if NULL), sealed with
 * kind and its record number if the stores are sealed. Sealed, the
 * record is made empty first and written a piece at a time, so the text
 * isn't copied whole. The bytes at b are changed.
 */
static int
rec_add(pm_cache *c, unsigned long *rec, unsigned char kind, unsigned char *b,
	unsigned long len, const char *text, unsigned long tlen)
{
	pm_lock_stream st;
	unsigned char piece[PIECE];
	unsigned long off, n;
	int err;

	if (pm_lock_stores.seal == NULL) {
		return rec_new(c, rec, b + SH, len, text, tlen);
	}
	if (!pm_lock_key_ok(pm_lock_stores.seal)) {
		return PM_ERR_LOCKED;
	}
	err = rec_new(c, rec, NULL, 0, NULL, PM_LOCK_REC_OVERHEAD + len + tlen);
	if (err != PM_OK) {
		return err;
	}
	err = pm_lock_stream_start(&st, &pm_lock_stores, kind, (pm_u32)*rec, b);
	if (err != PM_OK) {
		rec_free(c, *rec);
		return err;
	}
	pm_lock_stream_data(&st, b + SH, len);
	err = pm_plat_store_write(c->store, *rec, 0, b, SH + len);
	off = SH + len;
	while (err == PM_OK && tlen > 0) {
		n = tlen < PIECE ? tlen : PIECE;
		memcpy(piece, text, n);
		pm_lock_stream_data(&st, piece, n);
		err = pm_plat_store_write(c->store, *rec, off, piece, n);
		off += n;
		text += n;
		tlen -= n;
	}
	pm_lock_stream_end(&st, piece);
	if (err == PM_OK) {
		err = pm_plat_store_write(c->store, *rec, off, piece, 16);
	}
	pm_wipe(piece, sizeof piece);
	if (err != PM_OK) {
		rec_free(c, *rec);
		return PM_ERR_STORE;
	}
	return PM_OK;
}

/* Rewrite record rec with the len plain bytes at b + SH, sealed if the stores are. */
static int
rec_rewrite(pm_cache *c, unsigned long rec, unsigned char kind, unsigned char *b,
	unsigned long len)
{
	int err;

	if (pm_lock_stores.seal == NULL) {
		return rec_put(c, rec, b + SH, len, NULL, 0);
	}
	err = pm_lock_rec_seal(&pm_lock_stores, kind, (pm_u32)rec, b, len);
	if (err != PM_OK) {
		return err;
	}
	return rec_put(c, rec, b, len + PM_LOCK_REC_OVERHEAD, NULL, 0);
}

/*
 * Is the record at b sealed? A plain header starts with its UID, a plain
 * body with its version (1 or 2).
 */
static int
rec_is_sealed(unsigned char kind, const unsigned char *b, unsigned long len,
	unsigned long uid)
{
	return pm_lock_rec_sealed(b, len) && (kind != PM_LOCK_KIND_HDR || pm_get32(b) != uid);
}

/*
 * Read record rec into b (max bytes) and open it if it's sealed: *p and
 * *len are the plain bytes, *which the key that opened it (-1 if plain).
 * ERR_PLAIN for a plain one under pm_lock_stores.strict.
 */
static int
rec_get(pm_cache *c, unsigned long rec, unsigned char kind, unsigned long uid,
	unsigned char *b, unsigned long max, unsigned char **p, unsigned long *len,
	int *which)
{
	int err;

	*which = -1;
	*p = b;
	err = pm_plat_store_get(c->store, rec, b, max, len);
	if (err != PM_OK) {
		return err;
	}
	if (*len > max) {
		return PM_ERR_CORRUPT;
	}
	if (!rec_is_sealed(kind, b, *len, uid)) {
		if (pm_lock_stores.strict) {
			pm_wipe(b, *len);
			return ERR_PLAIN;
		}
		return PM_OK;
	}
	err = pm_lock_rec_open(&pm_lock_stores, kind, (pm_u32)rec, b, *len, which);
	if (err != PM_OK) {
		return err;
	}
	*p = b + SH;
	*len -= PM_LOCK_REC_OVERHEAD;
	return PM_OK;
}

#ifdef PM_CACHE_PART
/*
 * Records bigger than this launch's buffer (the lowres build sizes it from
 * the free heap, which can shrink between launches) are read in part.
 */
typedef struct rec_at {
	pm_cache *c;
	unsigned long rec;
} rec_at;

static int
rec_read(void *arg, unsigned long off, unsigned char *b, unsigned long n)
{
	rec_at *r = (rec_at *)arg;

	return pm_plat_store_read(r->c->store, r->rec, off, b, n);
}

/*
 * As rec_get, but a record longer than max gives its first bytes: *len of
 * them at *p, *whole the plain length of all of it. A sealed one has its
 * tag checked in pieces first.
 */
static int
rec_get_head(pm_cache *c, unsigned long rec, unsigned char kind, unsigned long uid,
	unsigned char *b, unsigned long max, unsigned char **p, unsigned long *len,
	unsigned long *whole, int *which)
{
	rec_at at;
	unsigned long rlen;
	int err;

	err = pm_plat_store_get(c->store, rec, b, max, &rlen);
	if (err != PM_OK) {
		return err;
	}
	if (rlen <= max) {
		err = rec_get(c, rec, kind, uid, b, max, p, len, which);
		*whole = *len;
		return err;
	}
	*which = -1;
	*p = b;
	if (!rec_is_sealed(kind, b, rlen, uid)) {
		if (pm_lock_stores.strict) {
			pm_wipe(b, max);
			return ERR_PLAIN;
		}
		*len = max;
		*whole = rlen;
		return PM_OK;
	}
	if (max <= SH) {
		return PM_ERR_CORRUPT;
	}
	at.c = c;
	at.rec = rec;
	err = pm_lock_rec_check(&pm_lock_stores, kind, (pm_u32)rec, rec_read, &at, rlen, which);
	if (err != PM_OK) {
		return err;
	}
	pm_lock_rec_xor(&pm_lock_stores, *which, b + 1, 0, b + SH, max - SH);
	*p = b + SH;
	*len = max - SH;
	*whole = rlen - PM_LOCK_REC_OVERHEAD;
	return PM_OK;
}
#endif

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
	if (err == TRIM_CLEARED) {
		return PM_OK;   /* the table is empty, k with it */
	}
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

	pm_put32(p, h->uid);
	pm_put32(p + 4, h->size);
	pm_put32(p + 8, h->when);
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

static int
hdr_unpack(const unsigned char *p, unsigned long len, pm_imap_hdr *h)
{
	const char *s, *end;

	if (len < 16) {
		return PM_ERR_CORRUPT;
	}
	memset(h, 0, sizeof *h);
	h->uid = pm_get32(p);
	h->size = pm_get32(p + 4);
	h->when = pm_get32(p + 8);
	h->flags = p[12];
	s = (const char *)p + 13;
	end = (const char *)p + len;
	if (!has_nul(s, (unsigned long)(end - s))) {
		return PM_ERR_CORRUPT;
	}
	pm_strcut(h->from, s, sizeof h->from);
	s += strlen(s) + 1;
	if (s >= end || !has_nul(s, (unsigned long)(end - s))) {
		return PM_ERR_CORRUPT;
	}
	pm_strcut(h->subject, s, sizeof h->subject);
	s += strlen(s) + 1;
	if (s >= end || !has_nul(s, (unsigned long)(end - s))) {
		return PM_ERR_CORRUPT;
	}
	pm_strcut(h->date, s, sizeof h->date);
	return PM_OK;
}

static int
hdr_read(pm_cache *c, int i, pm_imap_hdr *h)
{
	unsigned char b[HDR_BUF], *p;
	unsigned long len;
	int err, which;

	err = rec_get(c, c->dir.hdr[i].rec, PM_LOCK_KIND_HDR, c->dir.hdr[i].uid, b,
		sizeof b, &p, &len, &which);
	if (err == PM_OK) {
		err = hdr_unpack(p, len, h);
	}
	if (err == PM_OK && h->uid != c->dir.hdr[i].uid) {
		err = PM_ERR_CORRUPT;
	}
	pm_wipe(b, sizeof b);
	return err;
}

int
pm_cache_hdr(pm_cache *c, int i, pm_imap_hdr *h)
{
	int err;

	if (c->cur < 0 || i < 0 || (unsigned long)i >= c->dir.nh) {
		return PM_ERR_NOENT;
	}
	err = hdr_read(c, i, h);
	if (err == ERR_PLAIN) {
		/* Plain where it should be sealed: the folder is fetched again. */
		memset(h, 0, sizeof *h);
		wipe_dir(c);
		c->dir.highuid = 0;
		c->dirty_dir = 1;
		commit(c);
		return PM_ERR_NOENT;
	}
	if (err == PM_OK) {
		h->flags = c->dir.hdr[i].flags;
	}
	return err;
}

int
pm_cache_unread(const pm_cache *c)
{
	unsigned long i;
	int n = 0;

	for (i = 0; c->cur >= 0 && i < c->dir.nh; i ++) {
		if (!(c->dir.hdr[i].flags & PM_IMAP_SEEN)) {
			n ++;
		}
	}
	return n;
}

int
pm_cache_hdr_flags(pm_cache *c, unsigned long uid, unsigned char flags)
{
	int i;

	i = pm_cache_hdr_find(c, uid);
	if (i < 0) {
		return PM_ERR_NOENT;
	}
	if (c->dir.hdr[i].flags != flags) {
		c->dir.hdr[i].flags = flags;
		c->dirty_dir = 1;
	}
	return commit(c);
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
	unsigned char b[HDR_BUF];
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
		len = hdr_pack(&h[i], b + SH);
		if (pm_lock_stores.seal != NULL) {
			len += PM_LOCK_REC_OVERHEAD;   /* for make_room */
		}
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
		if (pm_lock_stores.seal != NULL) {
			len -= PM_LOCK_REC_OVERHEAD;
		}
		err = rec_add(c, &rec, PM_LOCK_KIND_HDR, b, len, NULL, 0);
		pm_wipe(b, sizeof b);
		if (err != PM_OK) {
			return err;
		}
		memmove(&c->dir.hdr[1], &c->dir.hdr[0],
			sizeof c->dir.hdr[0] * c->dir.nh);
		c->dir.hdr[0].uid = h[i].uid;
		c->dir.hdr[0].rec = rec;
		c->dir.hdr[0].flags = h[i].flags;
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
			if (c->dir.hdr[i].flags != fl[found].flags) {
				c->dir.hdr[i].flags = fl[found].flags;
				c->dirty_dir = 1;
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

/* Reads n bytes of reply fields into e. 0 if they don't parse. */
static int
env_get(pm_imap_env *e, const unsigned char *p, unsigned long n)
{
	unsigned long pos, i;
	unsigned max;
	char *to;
	int f;

	memset(e, 0, sizeof *e);
	if (n == 0) {
		return 1;
	}
	pos = 0;
	for (f = 0; f < PM_ENV_FIELDS; f ++) {
		for (i = pos; i < n && p[i] != 0; i ++) {
		}
		to = pm_imap_env_field(e, f, &max);
		if (i >= n || i - pos >= max) {
			return 0;
		}
		memcpy(to, p + pos, i - pos + 1);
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
	unsigned char hb[SH + BODY_HEAD], *head, *p;
	unsigned long rec, oldrec, old, need, total, flags, elen, cap;
	unsigned max;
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
			elen += strlen(pm_imap_env_field((pm_imap_env *)&m->env, i, &max)) + 1;
		}
	}
	/* The whole record, decoder state, seal and all, has to fit the reader's buffer. */
	head = hb + SH;
	need = 1 + PM_LOCK_REC_OVERHEAD + BODY_FIXED + sizeof b->dec
		+ (unsigned long)na * ATT_BYTES + elen;
	cap = pm_cache_body_buf > need ? pm_cache_body_buf - need : 0;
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
	pm_put32(head + 8, b->uid);
	pm_put32(head + 12, b->size);
	pm_put32(head + 16, b->offset);
	pm_put32(head + 20, len);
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
		pm_put32(p + 68, a->size);
		p[72] = a->enc;
		p[73] = a->cs;
		p += ATT_BYTES;
	}
	if (m->env.have) {
		pm_imap_env *e = (pm_imap_env *)&m->env;

		for (i = 0; i < PM_ENV_FIELDS; i ++) {
			const char *v = pm_imap_env_field(e, i, &max);
			unsigned long n = strlen(v) + 1;

			memcpy(p, v, n);
			p += n;
		}
	}
	if ((unsigned long)(p - head) > BODY_HEAD) {
		return PM_ERR_PARAM;
	}
	total = (unsigned long)(p - head) + len;
	if (pm_lock_stores.seal != NULL) {
		total += PM_LOCK_REC_OVERHEAD;
	}

	/* An earlier copy stays until the new one is written; its bytes count as free. */
	old = 0;
	i = body_find(c, b->uid);
	if (i >= 0) {
		if (rec_len(c, c->dir.body[i].rec, &old) != PM_OK) {
			old = 0;
		}
	} else if (c->dir.nb >= PM_CACHE_BODIES) {
		err = drop_body(c, oldest_body(c));
		if (err != PM_OK) {
			return err;
		}
	}
	need = total + PM_CACHE_OVERHEAD;
	/* Freed, it leaves a 4-byte stub. */
	if (old > 4) {
		need = need > old - 4 ? need - (old - 4) : 0;
	}
	err = make_room(c, need);
	if (err == PM_OK && old > 0 && body_find(c, b->uid) < 0) {
		err = make_room(c, total + PM_CACHE_OVERHEAD);   /* it went to make room */
	}
	if (err == PM_OK) {
		err = rec_add(c, &rec, PM_LOCK_KIND_BODY, hb, (unsigned long)(p - head), text, len);
	}
	pm_wipe(hb, sizeof hb);
	if (err != PM_OK) {
		commit(c);
		return err;
	}
	i = body_find(c, b->uid);
	if (i < 0) {
		i = (int)c->dir.nb ++;
		c->dir.body[i].uid = b->uid;
		oldrec = 0;
	} else {
		oldrec = c->dir.body[i].rec;
	}
	c->dir.body[i].rec = rec;
	c->dir.body[i].seq = ++ c->dir.seq;
	c->dirty_dir = 1;
	err = commit(c);
	/* Freed only once the directory on the store has the new record. */
	if (err == PM_OK && oldrec != 0) {
		err = rec_free(c, oldrec);
		if (err == PM_OK) {
			err = commit(c);
		}
	}
	return err;
}

int
pm_cache_body_get(pm_cache *c, unsigned long uid, pm_imap_msg *m,
	pm_imap_body *b, char *buf, unsigned long max, unsigned long *len,
	int *restart)
{
	unsigned char *p;
	unsigned long total, tlen, dlen, elen, flags;
#ifdef PM_CACHE_PART
	unsigned long have;
#endif
	int i, k, na, err, which;

	*len = 0;
	*restart = 0;
	i = body_find(c, uid);
	if (i < 0) {
		return PM_ERR_NOENT;
	}
#ifdef PM_CACHE_PART
	err = rec_get_head(c, c->dir.body[i].rec, PM_LOCK_KIND_BODY, uid, (unsigned char *)buf,
		max - 1, &p, &have, &total, &which);
#else
	err = rec_get(c, c->dir.body[i].rec, PM_LOCK_KIND_BODY, uid, (unsigned char *)buf,
		max - 1, &p, &total, &which);
#endif
	if (err == ERR_PLAIN) {
		/* Plain where it should be sealed: dropped, so it's fetched again. */
		drop_body(c, i);
		commit(c);
		return PM_ERR_NOENT;
	}
	if (err != PM_OK) {
		return err;
	}
	if (total < BODY_FIXED) {
		return PM_ERR_CORRUPT;
	}
	flags = p[1];
	na = p[3];
	tlen = pm_get32(p + 20);
	dlen = ((unsigned long)p[40] << 8) | p[41];
	if ((p[0] != 1 && p[0] != BODY_VERSION) || na > PM_IMAP_PARTS || dlen > total
		|| pm_get32(p + 8) != uid
		|| BODY_FIXED + dlen + (unsigned long)na * ATT_BYTES + tlen > total
		|| (p[0] == 1 && BODY_FIXED + dlen + (unsigned long)na * ATT_BYTES + tlen != total))
	{
		return PM_ERR_CORRUPT;
	}
	elen = total - BODY_FIXED - dlen - (unsigned long)na * ATT_BYTES - tlen;
#ifdef PM_CACHE_PART
	if (have < total) {
		/* Only the start was read: the text is cut and loads again from the start. */
		if (have < total - tlen) {
			return PM_ERR_CORRUPT;
		}
		tlen -= total - have;
	}
#endif

	memset(m, 0, sizeof *m);
	m->uid = uid;
	m->nparts = na;
	m->dropped = p[2];
	m->text = (flags & BF_TEXT) ? 0 : -1;
	m->text_html = p[6];
	memset(b, 0, sizeof *b);
	b->uid = uid;
	b->size = pm_get32(p + 12);
	b->offset = pm_get32(p + 16);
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
#ifdef PM_CACHE_PART
	if (have < total) {
		pm_textdec_init(&b->dec, p[4], p[5], p[6]);
		b->more = 1;
		b->offset = 0;
		*restart = 1;
	}
#endif
	p += BODY_FIXED + dlen;
	for (k = 0; k < na; k ++) {
		pm_imap_part *a;

		a = &m->part[k];
		get_str(a->type, p, 12);
		get_str(a->subtype, p + 12, 16);
		get_str(a->name, p + 28, PM_IMAP_NAME);
		a->size = pm_get32(p + 68);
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

/* Sealing and unsealing */

/*
 * Rewrites record rec as pm_lock_stores says. 1 if it was rewritten, 0 if
 * it already was as wanted, PM_ERR_CORRUPT if it can't be read and
 * PM_ERR_PARAM for a body too big to seal (the caller drops those).
 */
static int
conv_rec(pm_cache *c, unsigned long rec, unsigned char kind, unsigned long uid,
	unsigned char *buf, unsigned long max)
{
	unsigned char *p;
	unsigned long len;
	int err, which;

	err = rec_get(c, rec, kind, uid, buf, max, &p, &len, &which);
	if (err == ERR_PLAIN) {
		return PM_ERR_CORRUPT;
	}
	if (err != PM_OK) {
		return err;
	}
	if (which >= 0) {
		if (pm_lock_stores.seal != NULL
			&& pm_lock_stores.open[which] == pm_lock_stores.seal)
		{
			return 0;
		}
	} else {
		if (pm_lock_stores.seal == NULL) {
			return 0;
		}
		if (len + PM_LOCK_REC_OVERHEAD > max) {
			return PM_ERR_PARAM;
		}
		memmove(buf + SH, buf, len);
	}
#ifndef PM_CACHE_PART
	if (pm_lock_stores.seal != NULL && kind == PM_LOCK_KIND_BODY
		&& len + PM_LOCK_REC_OVERHEAD > pm_cache_body_buf - 1)
	{
		return PM_ERR_PARAM;
	}
#endif
	err = rec_rewrite(c, rec, kind, buf, len);
	return err == PM_OK ? 1 : err;
}

#ifdef PM_CACHE_PART
/*
 * conv_rec for a body longer than the buffer: rewritten a piece at a time
 * into a new record, which takes the place of body i's once written.
 */
static int
conv_big(pm_cache *c, int i, unsigned long rlen)
{
	unsigned char head[SH], piece[PIECE], tag[16];
	pm_lock_stream st;
	rec_at at;
	unsigned long rec, nrec, fhead, plen, from, to, off, n;
	int err, which, seal;

	rec = c->dir.body[i].rec;
	err = pm_plat_store_read(c->store, rec, 0, head, SH);
	if (err != PM_OK) {
		return PM_ERR_CORRUPT;
	}
	which = -1;
	if (rec_is_sealed(PM_LOCK_KIND_BODY, head, rlen, c->dir.body[i].uid)) {
		at.c = c;
		at.rec = rec;
		err = pm_lock_rec_check(&pm_lock_stores, PM_LOCK_KIND_BODY, (pm_u32)rec,
			rec_read, &at, rlen, &which);
		if (err != PM_OK) {
			return err;
		}
		if (pm_lock_stores.seal != NULL && pm_lock_stores.open[which] == pm_lock_stores.seal) {
			return 0;
		}
		plen = rlen - PM_LOCK_REC_OVERHEAD;
		from = SH;
	} else {
		if (pm_lock_stores.strict) {
			return PM_ERR_CORRUPT;
		}
		if (pm_lock_stores.seal == NULL) {
			return 0;
		}
		plen = rlen;
		from = 0;
	}
	seal = pm_lock_stores.seal != NULL;
	if (seal && !pm_lock_key_ok(pm_lock_stores.seal)) {
		return PM_ERR_LOCKED;
	}
	/* No squeeze here: it could drop bodies from under the loop. */
	fhead = c->meta.freehead;
	err = rec_alloc(c, &nrec);
	if (err != PM_OK) {
		return err;
	}
	err = rec_put(c, nrec, NULL, 0, NULL, seal ? plen + PM_LOCK_REC_OVERHEAD : plen);
	if (err != PM_OK) {
		give_back(c, nrec, fhead);
		return PM_ERR_PARAM;
	}
	to = 0;
	if (seal) {
		err = pm_lock_stream_start(&st, &pm_lock_stores, PM_LOCK_KIND_BODY, (pm_u32)nrec, piece);
		if (err == PM_OK) {
			err = pm_plat_store_write(c->store, nrec, 0, piece, SH);
		}
		to = SH;
	}
	for (off = 0; err == PM_OK && off < plen; off += n) {
		n = plen - off < PIECE ? plen - off : PIECE;
		err = pm_plat_store_read(c->store, rec, from + off, piece, n);
		if (err != PM_OK) {
			break;
		}
		if (which >= 0) {
			pm_lock_rec_xor(&pm_lock_stores, which, head + 1, off, piece, n);
		}
		if (seal) {
			pm_lock_stream_data(&st, piece, n);
		}
		err = pm_plat_store_write(c->store, nrec, to + off, piece, n);
	}
	if (seal) {
		pm_lock_stream_end(&st, tag);
		if (err == PM_OK) {
			err = pm_plat_store_write(c->store, nrec, to + plen, tag, 16);
		}
	}
	pm_wipe(piece, sizeof piece);
	if (err != PM_OK) {
		rec_free(c, nrec);
		return PM_ERR_PARAM;
	}
	c->dir.body[i].rec = nrec;
	c->dirty_dir = 1;
	err = commit(c);
	/* Freed only once the directory on the store has the new record. */
	if (err == PM_OK) {
		err = rec_free(c, rec);
	}
	return err == PM_OK ? 1 : err;
}
#endif

int
pm_cache_convert(pm_cache *c, unsigned char *buf, unsigned long max)
{
	unsigned long total, done, i, uid;
#ifdef PM_CACHE_PART
	unsigned long rlen;
#endif
	int k, r, err;

	err = commit(c);
	if (err != PM_OK) {
		return err;
	}
	total = 0;
	for (k = 0; k < (int)c->meta.nfolders; k ++) {
		total += c->meta.nrec[k];
	}
	done = 0;
	c->cur = -1;
	for (k = 0; k < (int)c->meta.nfolders && err == PM_OK; k ++) {
		if (dir_read(c, k) != PM_OK) {
			continue;
		}
		c->cur = k;
		for (i = 0; i < c->dir.nh && err == PM_OK; ) {
			uid = c->dir.hdr[i].uid;
			r = conv_rec(c, c->dir.hdr[i].rec, PM_LOCK_KIND_HDR, uid, buf, max);
			if (r == PM_ERR_CORRUPT || r == PM_ERR_PARAM) {
				r = body_find(c, uid);
				err = r >= 0 ? drop_body(c, r) : PM_OK;
				/*
				 * The newer headers go with it, and highuid goes below it,
				 * so the next sync fetches from here up with no gap.
				 */
				if (c->dir.highuid >= uid) {
					c->dir.highuid = uid - 1;
				}
				for (i ++; i > 0 && err == PM_OK; i --) {
					err = drop_hdr(c, 0);
				}
				continue;
			}
			if (r < 0) {
				err = r;
				break;
			}
			i ++;
			pm_prog(PM_PROG_COUNT, ++ done, total);
		}
		for (i = 0; i < c->dir.nb && err == PM_OK; ) {
#ifdef PM_CACHE_PART
			if (rec_len(c, c->dir.body[i].rec, &rlen) == PM_OK && rlen > max) {
				r = conv_big(c, (int)i, rlen);
			} else
#endif
			r = conv_rec(c, c->dir.body[i].rec, PM_LOCK_KIND_BODY, c->dir.body[i].uid,
				buf, max);
			if (r == PM_ERR_CORRUPT || r == PM_ERR_PARAM) {
				err = drop_body(c, (int)i);
				continue;
			}
			if (r < 0) {
				err = r;
				break;
			}
			i ++;
			pm_prog(PM_PROG_COUNT, ++ done, total);
		}
		r = commit(c);
		if (err == PM_OK) {
			err = r;
		}
		c->cur = -1;
	}
	pm_wipe(buf, max);
	memset(&c->dir, 0, sizeof c->dir);
	c->cur = -1;
	if (err == PM_OK) {
		err = write_meta(c);
	}
	return err;
}
