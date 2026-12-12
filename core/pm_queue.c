/* The queue of changes for the server, see pm_queue.h. */
#include <string.h>

#include "pm_queue.h"
#include "pm_plat.h"

/*
 * Record 0: "pMQ1", entry count (2 bytes), then each entry: uid 4,
 * uidvalidity 4, op 1, tries 1, folder (PM_CACHE_NAME, NUL padded).
 */
#define MAGIC     "pMQ1"
#define HEAD      6
#define ENT       (10 + PM_CACHE_NAME)
#define REC_MAX   (HEAD + PM_QUEUE_MAX * ENT)

static unsigned char b[REC_MAX];   /* the record, read or being written */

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

int
pm_queue_open(pm_queue *q, const char *store)
{
	pm_queue_ent *e;
	unsigned long len;
	long h;
	int i, n;

	memset(q, 0, sizeof *q);
	if (strlen(store) >= sizeof q->store) {
		return PM_ERR_PARAM;
	}
	strcpy(q->store, store);
	h = pm_plat_store_open(store);
	if (h < 0) {
		return (int)h;
	}
	if (pm_plat_store_get(h, 0, b, sizeof b, &len) != PM_OK || len < HEAD
		|| len > sizeof b || memcmp(b, MAGIC, 4) != 0)
	{
		pm_plat_store_close(h);
		return PM_OK;
	}
	pm_plat_store_close(h);
	n = (b[4] << 8) | b[5];
	if (n > PM_QUEUE_MAX || len != HEAD + (unsigned long)n * ENT) {
		return PM_OK;
	}
	for (i = 0; i < n; i ++) {
		const unsigned char *p = b + HEAD + i * ENT;

		e = &q->e[q->n];
		e->uid = get32(p);
		e->uidvalidity = get32(p + 4);
		e->op = p[8];
		e->tries = p[9];
		memcpy(e->folder, p + 10, PM_CACHE_NAME);
		e->folder[PM_CACHE_NAME - 1] = 0;
		if (e->op >= PM_Q_SEEN && e->op <= PM_Q_ARCHIVE && e->uid != 0) {
			q->n ++;
		}
	}
	return PM_OK;
}

static int
save(const pm_queue *q)
{
	const pm_queue_ent *e;
	unsigned long len;
	long h;
	int i, err;

	memcpy(b, MAGIC, 4);
	b[4] = (unsigned char)(q->n >> 8);
	b[5] = (unsigned char)q->n;
	for (i = 0; i < q->n; i ++) {
		unsigned char *p = b + HEAD + i * ENT;

		e = &q->e[i];
		put32(p, e->uid);
		put32(p + 4, e->uidvalidity);
		p[8] = e->op;
		p[9] = e->tries;
		memset(p + 10, 0, PM_CACHE_NAME);
		strcpy((char *)p + 10, e->folder);
	}
	len = HEAD + (unsigned long)q->n * ENT;
	h = pm_plat_store_open(q->store);
	if (h < 0) {
		return (int)h;
	}
	err = pm_plat_store_put(h, 0, b, len, NULL, 0);
	pm_plat_store_close(h);
	return err == PM_OK ? PM_OK : PM_ERR_STORE;
}

int
pm_queue_add(pm_queue *q, int op, const char *folder,
	unsigned long uidvalidity, unsigned long uid)
{
	pm_queue_ent *e;
	int i;

	if (uid == 0 || op < PM_Q_SEEN || op > PM_Q_ARCHIVE
		|| strlen(folder) >= PM_CACHE_NAME)
	{
		return PM_ERR_PARAM;
	}
	for (i = 0; i < q->n; i ++) {
		e = &q->e[i];
		if (e->uid == uid && e->op == op && e->uidvalidity == uidvalidity
			&& strcmp(e->folder, folder) == 0)
		{
			return PM_OK;
		}
	}
	if (q->n >= PM_QUEUE_MAX) {
		return PM_ERR_NOMEM;
	}
	e = &q->e[q->n ++];
	memset(e, 0, sizeof *e);
	e->uid = uid;
	e->uidvalidity = uidvalidity;
	e->op = (unsigned char)op;
	strcpy(e->folder, folder);
	if (save(q) != PM_OK) {
		q->n --;
		return PM_ERR_STORE;
	}
	return PM_OK;
}

int
pm_queue_count(const pm_queue *q, const char *folder)
{
	int i, n;

	n = 0;
	for (i = 0; i < q->n; i ++) {
		if (folder == NULL || strcmp(q->e[i].folder, folder) == 0) {
			n ++;
		}
	}
	return n;
}

int
pm_queue_apply(const pm_queue *q, pm_cache *c, const char *folder)
{
	const pm_queue_ent *e;
	pm_imap_hdr h;
	int i, k, err;

	for (i = 0; i < q->n; i ++) {
		e = &q->e[i];
		if (strcmp(e->folder, folder) != 0
			|| e->uidvalidity != pm_cache_uidvalidity(c))
		{
			continue;
		}
		k = pm_cache_hdr_find(c, e->uid);
		if (k < 0) {
			continue;
		}
		if (e->op == PM_Q_SEEN) {
			err = pm_cache_hdr(c, k, &h);
			if (err == PM_OK && !(h.flags & PM_IMAP_SEEN)) {
				err = pm_cache_hdr_flags(c, e->uid, (unsigned char)(h.flags
					| PM_IMAP_SEEN));
			}
		} else {
			err = pm_cache_drop(c, e->uid);
		}
		if (err != PM_OK && err != PM_ERR_NOENT) {
			return err;
		}
	}
	return PM_OK;
}

/* Is the message still in the selected folder? 1, 0 or an error. */
static int
still_there(pm_imap *im, unsigned long uid)
{
	pm_imap_flag f;
	unsigned long over;
	int n, err;

	err = pm_imap_flags(im, uid, uid, &f, 1, &n, &over);
	if (err != PM_OK) {
		return err;
	}
	return n > 0 || over > 0;
}

int
pm_queue_send(pm_queue *q, pm_imap *im, const char *folder,
	unsigned long uid, int *sent)
{
	pm_queue_ent *e;
	int i, err, there, drop, changed;

	*sent = 0;
	changed = 0;
	err = PM_OK;
	i = 0;
	while (i < q->n) {
		e = &q->e[i];
		if (strcmp(e->folder, folder) != 0 || (uid != 0 && e->uid != uid)) {
			i ++;
			continue;
		}
		drop = 1;
		if (e->uidvalidity == im->uidvalidity) {
			if (e->op == PM_Q_SEEN) {
				err = pm_imap_seen(im, e->uid);
			} else if (e->op == PM_Q_TRASH) {
				err = pm_imap_trash(im, e->uid);
			} else {
				err = pm_imap_archive(im, e->uid);
			}
			if (err == PM_OK) {
				(*sent) ++;
			} else if (err == PM_ERR_IMAP_NO || err == PM_ERR_IMAP_BAD) {
				there = still_there(im, e->uid);
				if (there < 0) {
					err = there;
					break;
				}
				if (there && e->tries + 1 < PM_QUEUE_TRIES) {
					e->tries ++;
					drop = 0;
				}
				changed = 1;
				err = PM_OK;
			} else {
				break;
			}
		}
		if (drop) {
			memmove(e, e + 1, sizeof *e * (unsigned long)(q->n - i - 1));
			q->n --;
			changed = 1;
		} else {
			i ++;
		}
	}
	if (changed) {
		int serr = save(q);

		if (err == PM_OK) {
			err = serr;
		}
	}
	return err;
}
