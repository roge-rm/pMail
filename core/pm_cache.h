/*
 * The mail cache, one per account, in a pm_plat record store.
 *
 * Per folder it keeps the UIDVALIDITY, the highest UID seen, the headers
 * of the newest PM_CACHE_HDRS messages and the bodies of the last
 * PM_CACHE_BODIES opened, each cut to the body cap, with the decoder state
 * so "load the rest" carries on. A byte budget covers all the folders;
 * when it's full the folder opened longest ago gives way first (its bodies
 * opened longest ago, then its oldest headers, until it's empty), then the
 * next, and the current folder last. Up to PM_CACHE_FOLDERS folders are
 * kept; opening one more drops the one opened longest ago.
 *
 * Only a small directory of the current folder (about 2 KB) is held in
 * memory; headers and bodies are read from the store one at a time.
 *
 * Store layout, record by record:
 *   0     meta: magic, byte count used, free list head, folder table
 *         (name, directory record, when last opened, records held)
 *   other a folder's directory (UID, record number and flags of each
 *         header, UID and record number of each body), a header, a body,
 *         or a free record holding the number of the next free one
 * Directory and meta records are the structs below as they sit in memory,
 * so a store only reads back on the platform and build that wrote it; one
 * that doesn't match is cleared. Header and body records are byte by byte.
 * Nothing in a record points anywhere. Writes go record first, then the
 * directory, then meta, so a power loss leaves at worst a record no
 * directory lists (it stays until the cache is cleared).
 *
 * With pm_lock_stores' seal key set, meta, header and body records are
 * written sealed (pm_lock_rec_seal; the kind and record number as the
 * associated data); directories hold only UIDs, record numbers and flags
 * and stay plain, so a sync's flags pass opens no header. The flags in the
 * directory are the ones that count; a header record keeps those it came
 * with. Either kind of record reads back, so a store can be half
 * converted, unless pm_lock_stores.strict is set: then a plain meta record
 * clears the store, a plain header empties its folder (the next sync
 * fetches it again) and a plain body is dropped. A sealed meta record
 * without the key makes open give PM_ERR_LOCKED and leaves the store as
 * it is. A directory from before the flags were kept (version 1) is
 * brought up to date when it's read, its flags taken from the headers.
 */
#ifndef PM_CACHE_H
#define PM_CACHE_H

#include "pm_imap.h"

#define PM_CACHE_HDRS      200
#define PM_CACHE_BODIES    50
#define PM_CACHE_FOLDERS   8
#define PM_CACHE_NAME      PM_IMAP_BOX
#define PM_CACHE_BUDGET    300000UL   /* default bytes, 100 KB and 1 MB too */
#define PM_CACHE_BODY_CAP  4096UL     /* default, bytes of text kept per body */
#define PM_CACHE_BODY_MAX  30000UL    /* most text a body can keep */
#define PM_CACHE_BODY_BUF  32000UL    /* buffer that always holds a body record */
#define PM_CACHE_OVERHEAD  8          /* what a record costs beyond its bytes */
#define PM_CACHE_CONV_BUF  (PM_CACHE_BODY_BUF + 32)   /* scratch for pm_cache_convert */

/* The body reader's buffer, PM_CACHE_BODY_BUF unless set smaller at start (4000 at least). */
extern unsigned long pm_cache_body_buf;

typedef struct {
	unsigned long uid, rec;
	unsigned char flags;                   /* PM_IMAP_SEEN etc. */
} pm_cache_hent;

typedef struct {
	unsigned long uid, rec, seq;
} pm_cache_bent;

typedef struct {
	char magic[4];
	unsigned long ver, used, freehead, nfolders, useseq;
	char name[PM_CACHE_FOLDERS][PM_CACHE_NAME];
	unsigned long dir[PM_CACHE_FOLDERS];
	unsigned long last[PM_CACHE_FOLDERS];  /* useseq when last made current */
	unsigned long nrec[PM_CACHE_FOLDERS];  /* headers and bodies held */
} pm_cache_meta;

typedef struct {
	unsigned long ver, uidvalidity, highuid, seq, nh, nb;
	pm_cache_hent hdr[PM_CACHE_HDRS];     /* newest first */
	pm_cache_bent body[PM_CACHE_BODIES];  /* any order; seq says when opened */
} pm_cache_dir;

typedef struct {
	long store;
	unsigned long budget, body_cap;
	int cur;                               /* folder in dir, -1 for none */
	int dirty_dir, dirty_meta;
	pm_cache_meta meta;
	pm_cache_dir dir;
} pm_cache;

/*
 * Open the cache in the named store. budget is in bytes. body_cap is how
 * many bytes of text a body keeps (cut to PM_CACHE_BODY_MAX). A store
 * that can't be read is cleared.
 */
int pm_cache_open(pm_cache *c, const char *store, unsigned long budget,
	unsigned long body_cap);
void pm_cache_close(pm_cache *c);

/* Drop everything. Select a folder again afterwards. */
int pm_cache_clear(pm_cache *c);

/* Bytes used (all records, with their overhead) and the budget. */
void pm_cache_usage(const pm_cache *c, unsigned long *used,
	unsigned long *budget);

/*
 * The device's storage is full: drop what the budget would drop first
 * until need bytes and a little more are free, as the cache does itself
 * before it gives up on a write. PM_OK if anything went.
 */
int pm_cache_squeeze(pm_cache *c, unsigned long need);

/* New budget; drops what no longer fits. */
int pm_cache_set_budget(pm_cache *c, unsigned long budget);

/*
 * Make the folder current, adding it if the cache hasn't seen it. With
 * PM_CACHE_FOLDERS already kept, the one opened longest ago is dropped.
 */
int pm_cache_folder(pm_cache *c, const char *name);

/*
 * Empty the named folder, so the next sync fetches it again from the
 * server (a message that was dropped for a change the server never took
 * comes back). The current folder stays the same. Nothing if the cache
 * has no such folder.
 */
int pm_cache_refetch(pm_cache *c, const char *name);

/* Of the current folder. */
unsigned long pm_cache_uidvalidity(const pm_cache *c);
unsigned long pm_cache_highuid(const pm_cache *c);
int pm_cache_count(const pm_cache *c);        /* headers held */
int pm_cache_body_count(const pm_cache *c);

/* Header i, 0 the newest. seq is 0. */
int pm_cache_hdr(pm_cache *c, int i, pm_imap_hdr *h);

/* Headers without PM_IMAP_SEEN, from the directory alone (no records read). */
int pm_cache_unread(const pm_cache *c);

/* Set the flags kept for a header (the list shows them). PM_ERR_NOENT if not held. */
int pm_cache_hdr_flags(pm_cache *c, unsigned long uid, unsigned char flags);

/* Index of the header with this UID, -1 if it isn't held. */
int pm_cache_hdr_find(const pm_cache *c, unsigned long uid);

/*
 * Drop a message from the current folder, header and body, as when it's
 * deleted or archived. PM_ERR_NOENT if it isn't held.
 */
int pm_cache_drop(pm_cache *c, unsigned long uid);

/* Does the folder have this body cached? */
int pm_cache_has_body(const pm_cache *c, unsigned long uid);

/*
 * Add headers, newest first (more than the highest UID seen; others are
 * skipped, and so are those marked \Deleted). Past PM_CACHE_HDRS the
 * oldest go. Bodies and then older headers go too if the budget needs it.
 */
int pm_cache_hdr_add(pm_cache *c, const pm_imap_hdr *h, int n);

/*
 * The folder's UIDVALIDITY as the server says now. If it differs from the
 * cached one everything in the folder is dropped. Returns 1 if it was,
 * 0 if not, or an error.
 */
int pm_cache_check_validity(pm_cache *c, unsigned long uidvalidity);

/*
 * Bring the current folder up to date from the server, which has to be
 * logged in with the same folder selected. A different UIDVALIDITY wipes
 * the folder first. Fetches only headers with a UID above the highest
 * seen (the newest 200 the first time), then the flags of the older ones
 * cached, and drops those the server no longer has. tmp is scratch for
 * headers, tmpmax of them (at least 10); *nnew is how many new headers
 * came. If more than tmpmax are new the old cached headers go, so the
 * list never has a gap.
 */
int pm_cache_sync(pm_cache *c, pm_imap *im, pm_imap_hdr *tmp, int tmpmax,
	int *nnew);

/*
 * Keep a body: m (its attachments, whether it has text and the reply
 * fields if they came), b (where the fetch is up to, with the decoder)
 * and the decoded text of len bytes. Text past the body cap, or past what
 * fits pm_cache_body_buf with the rest of the record, is cut and the
 * entry says more can be loaded (from the start again). Replaces an
 * earlier copy of the same message.
 */
int pm_cache_body_put(pm_cache *c, const pm_imap_msg *m, const pm_imap_body *b,
	const char *text, unsigned long len);

/*
 * Read a body into m, b and buf (max bytes, NUL-terminated, len gets the
 * text length; max has to be at least pm_cache_body_buf).
 * Marks it as just opened. If *restart comes back 1 the decoder state
 * wasn't kept: the text shown is fine, but loading the rest means
 * dropping it and fetching from b->offset 0 again. PM_ERR_NOENT if the
 * message isn't cached. m->text is 0 if there's text, else -1, and only
 * the attachments are in m->part. m->env.have is 0 for a body kept
 * before the reply fields were (record version 1). In PM_CACHE_PART builds
 * a record bigger than max (kept when the buffer was bigger) gives the start
 * of its text, with b->more and *restart set.
 */
int pm_cache_body_get(pm_cache *c, unsigned long uid, pm_imap_msg *m,
	pm_imap_body *b, char *buf, unsigned long max, unsigned long *len,
	int *restart);

/*
 * Rewrite every meta, header and body record sealed or plain as
 * pm_lock_stores says (sealed with an older key counts as not), leaving
 * those already right. buf is scratch of max bytes, at least
 * pm_cache_body_buf + 32. A record that can't be opened, or a body too big to
 * seal, is dropped (in PM_CACHE_PART builds a body bigger than max is
 * rewritten in pieces instead). Calls pm_prog(PM_PROG_COUNT) as it goes. No folder is
 * current afterwards. PM_ERR_LOCKED if the key is gone midway; run it
 * again to finish.
 */
int pm_cache_convert(pm_cache *c, unsigned char *buf, unsigned long max);

#endif
