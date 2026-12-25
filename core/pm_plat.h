/*
 * What core/ needs from the platform. One implementation per platform:
 * host/plat_posix.c on Linux, palm/ later.
 * Sizes are unsigned long so nothing depends on size_t or int width.
 * Errors are the negative PM_ERR_* codes from pm_err.h.
 */
#ifndef PM_PLAT_H
#define PM_PLAT_H

#include "pm_err.h"

/* Open a TCP connection. Returns a socket handle >= 0, or an error. */
long pm_plat_connect(const char *host, unsigned short port,
	unsigned long timeout_ms);

/* Send up to len bytes. Returns bytes sent (> 0) or an error. */
long pm_plat_send(long sock, const void *buf, unsigned long len,
	unsigned long timeout_ms);

/*
 * Receive up to len bytes, waiting at most timeout_ms. Returns bytes
 * received (> 0), PM_ERR_CLOSED at end of stream, or an error.
 */
long pm_plat_recv(long sock, void *buf, unsigned long len,
	unsigned long timeout_ms);

void pm_plat_close(long sock);

/* Wall clock, seconds since 1970-01-01 UTC. */
unsigned long pm_plat_time(void);

/* Millisecond counter for timing; wraps. */
unsigned long pm_plat_msec(void);

/*
 * Is the network link under the connections still up, as far as the
 * platform can tell without sending anything? 1 if it can't tell.
 */
int pm_plat_link_up(void);

/*
 * Fill buf with whatever entropy the platform has (timers, input
 * timing, etc.). Returns how many bytes were written; they don't have
 * to be fully random, they get hashed.
 */
unsigned long pm_plat_entropy(unsigned char *buf, unsigned long len);

/* Load the saved random seed. Returns bytes loaded, 0 if none. */
unsigned long pm_plat_seed_load(unsigned char *buf, unsigned long len);

/* Save the random seed. Returns PM_OK or an error. */
int pm_plat_seed_save(const unsigned char *buf, unsigned long len);

/*
 * Record stores, for the cache. A store is a named list of records
 * (a Palm database, a directory of files on the host), each at most
 * PM_STORE_REC_MAX bytes. Record indexes run from 0 to count - 1 and
 * stay put; the only way to remove records is to cut the list short.
 */
#define PM_STORE_REC_MAX  60000UL

/* Open the store, making it if it isn't there. Returns a handle >= 0 or an error. */
long pm_plat_store_open(const char *name);
void pm_plat_store_close(long h);

/* Number of records, or an error. */
long pm_plat_store_count(long h);

/*
 * Read record idx into buf (at most max bytes, buf may be NULL if max is
 * 0). *len gets the record's whole length. PM_ERR_NOENT if it isn't there.
 */
int pm_plat_store_get(long h, unsigned long idx, void *buf, unsigned long max,
	unsigned long *len);

#ifdef PM_CACHE_PART
/* Read n bytes of record idx from byte off. */
int pm_plat_store_read(long h, unsigned long idx, unsigned long off,
	void *buf, unsigned long n);
#endif

/*
 * Write record idx as a followed by b (either may be empty; b NULL with
 * blen > 0 leaves blen zero bytes to fill with pm_plat_store_write).
 * idx == count adds a record, a smaller idx replaces one (it may change
 * size).
 */
int pm_plat_store_put(long h, unsigned long idx, const void *a,
	unsigned long alen, const void *b, unsigned long blen);

/* Write len bytes into record idx from byte off; the record keeps its size. */
int pm_plat_store_write(long h, unsigned long idx, unsigned long off,
	const void *data, unsigned long len);

/* Remove the records from index n up. */
int pm_plat_store_cut(long h, unsigned long n);

/*
 * Test switch for low memory: when 0 or more, that many more allocations
 * succeed (store writes that need more room, and on the Palm the app's
 * memory blocks) and every one after fails. -1, the default, is off.
 */
extern long pm_plat_fail_after;

/* Counts an allocation against pm_plat_fail_after: 1 if it's to fail. */
int pm_plat_alloc_fails(void);

#endif
