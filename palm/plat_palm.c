/*
 * pm_plat on Palm OS 4: NetLib sockets, the RTC, tick-count entropy and
 * the random seed in a small database.
 */
#include <PalmOS.h>
#include "plat_palm.h"
#include "pm_plat.h"
#include "pm_tls.h"
#include "bearssl.h"

#define SEED_DB_NAME  "pMail Seed"
#define SEED_DB_TYPE  'seed'
#define SEED_CREATOR  'RMRF'

/* Seconds from 1904-01-01 (Palm OS) to 1970-01-01. */
#define EPOCH_1904_TO_1970  2082844800UL

/* Largest single NetLibSend; NetLib takes a UInt16 length. */
#define SEND_MAX  4096

/* Tick samples gathered by pm_palm_stir, drained by pm_plat_entropy. */
#define POOL_LEN  32

UInt16 pm_palm_netref;
void (*pm_palm_status)(const char *msg);

static Boolean net_open;
static UInt32 pool[POOL_LEN];
static UInt16 pool_pos;
static UInt32 pool_count;
static NetHostInfoBufType hostbuf;

static void
status(const char *msg)
{
	if (pm_palm_status != NULL) {
		pm_palm_status(msg);
	}
}

#ifdef PM_PALM_TRACE
static void
trace(const char *what, long n, Err err)
{
	char s[48];

	StrPrintF(s, "%s %ld err 0x%lx t %lu", what, n, (unsigned long)err,
		(unsigned long)TimGetTicks());
	status(s);
}
#else
#define trace(what, n, err)
#endif

void
pm_palm_stir(UInt32 v)
{
	pool[pool_pos] ^= TimGetTicks() ^ (v << 8) ^ (pool_count << 24);
	pool_pos = (UInt16)((pool_pos + 1) % POOL_LEN);
	pool_count ++;
}

/* Turns a timeout in ms into NetLib ticks; 0 means no limit. */
static Int32
ticks_for(unsigned long ms)
{
	UInt32 tps;

	if (ms == 0) {
		return -1;
	}
	tps = SysTicksPerSecond();
	return (Int32)((ms / 1000) * tps + (ms % 1000) * tps / 1000 + 1);
}

static int
map_net_err(Err err, int dflt)
{
	switch (err) {
	case netErrTimeout:
	case netErrDNSTimeout:
		return PM_ERR_TIMEOUT;
	case netErrSocketClosedByRemote:
		return PM_ERR_RESET;
	case netErrSocketInputShutdown:
		return PM_ERR_CLOSED;
	case netErrOutOfMemory:
	case netErrDNSAllocationFailure:
		return PM_ERR_NOMEM;
	default:
		return dflt;
	}
}

Err
pm_palm_net_open(void)
{
	UInt16 iferr;
	Err err;

	if (net_open) {
		return errNone;
	}
	err = SysLibFind("Net.lib", &pm_palm_netref);
	if (err != errNone) {
		return err;
	}
	iferr = 0;
	err = NetLibOpen(pm_palm_netref, &iferr);
	if (err == netErrAlreadyOpen) {
		err = errNone;
	}
	if (err == errNone && iferr != 0) {
		NetLibClose(pm_palm_netref, true);
		return iferr;
	}
	if (err == errNone) {
		net_open = true;
	}
	return err;
}

void
pm_palm_net_close(void)
{
	if (net_open) {
		NetLibClose(pm_palm_netref, false);
		net_open = false;
	}
}

long
pm_plat_connect(const char *host, unsigned short port,
	unsigned long timeout_ms)
{
	NetHostInfoPtr hi;
	NetSocketAddrINType addr;
	NetSocketRef sock;
	char msg[16 + PM_TLS_HOST_MAX];
	UInt8 *a;
	Err err;

	if (!net_open && pm_palm_net_open() != errNone) {
		return PM_ERR_CONNECT;
	}
	StrPrintF(msg, "Looking up %s", host);
	status(msg);
	pm_palm_stir(1);
	err = 0;
	hi = NetLibGetHostByName(pm_palm_netref, host, &hostbuf,
		ticks_for(timeout_ms), &err);
	pm_palm_stir(2);
	if (hi == NULL || hi->addrListP == NULL || hi->addrListP[0] == NULL) {
		return map_net_err(err, PM_ERR_DNS);
	}
	a = hi->addrListP[0];
	/* Palm's StrPrintF takes %ld for 32-bit values; int is 32 bits here. */
	StrPrintF(msg, "Connecting to %ld.%ld.%ld.%ld port %ld", (long)a[0],
		(long)a[1], (long)a[2], (long)a[3], (long)port);
	status(msg);

	sock = NetLibSocketOpen(pm_palm_netref, netSocketAddrINET,
		netSocketTypeStream, 0, ticks_for(timeout_ms), &err);
	trace("socket", sock, err);
	if (sock < 0) {
		return map_net_err(err, PM_ERR_CONNECT);
	}
	MemSet(&addr, sizeof addr, 0);
	addr.family = netSocketAddrINET;
	addr.port = port;               /* big-endian host, so already NBO */
	MemMove(&addr.addr, a, 4);
	if (NetLibSocketConnect(pm_palm_netref, sock, (NetSocketAddrType *)&addr,
		sizeof addr, ticks_for(timeout_ms), &err) < 0)
	{
		Err cerr;

		NetLibSocketClose(pm_palm_netref, sock, ticks_for(timeout_ms), &cerr);
		return map_net_err(err, PM_ERR_CONNECT);
	}
	trace("connected", sock, err);
	pm_palm_stir(3);
	return (long)sock;
}

long
pm_plat_send(long sock, const void *buf, unsigned long len,
	unsigned long timeout_ms)
{
	Int16 n;
	Err err;

	if (len > SEND_MAX) {
		len = SEND_MAX;
	}
	err = 0;
	n = NetLibSend(pm_palm_netref, (NetSocketRef)sock, (void *)buf,
		(UInt16)len, 0, NULL, 0, ticks_for(timeout_ms), &err);
	trace("send", n, err);
	pm_palm_stir((UInt32)n);
	if (n < 0) {
		return map_net_err(err, PM_ERR_LOST);
	}
	if (n == 0) {
		return PM_ERR_LOST;
	}
	return (long)n;
}

long
pm_plat_recv(long sock, void *buf, unsigned long len,
	unsigned long timeout_ms)
{
	Int16 n;
	Err err;

	if (len > 0x7FFF) {
		len = 0x7FFF;
	}
	err = 0;
	n = NetLibReceive(pm_palm_netref, (NetSocketRef)sock, buf, (UInt16)len,
		0, NULL, NULL, ticks_for(timeout_ms), &err);
	trace("recv", n, err);
	pm_palm_stir((UInt32)n);
	if (n < 0) {
		return map_net_err(err, PM_ERR_LOST);
	}
	if (n == 0) {
		return PM_ERR_CLOSED;
	}
	return (long)n;
}

void
pm_plat_close(long sock)
{
	Err err;

	if (sock >= 0) {
		NetLibSocketClose(pm_palm_netref, (NetSocketRef)sock,
			ticks_for(5000), &err);
	}
}

unsigned long
pm_plat_time(void)
{
	UInt32 local;
	Int32 off;

	local = TimGetSeconds();
	/* The RTC runs on local time; minutes east of GMT plus DST. */
	off = (Int32)PrefGetPreference(prefTimeZone)
		+ (Int32)PrefGetPreference(prefDaylightSavingAdjustment);
	if (local < EPOCH_1904_TO_1970) {
		return 0;
	}
	return (unsigned long)(local - EPOCH_1904_TO_1970 - off * 60);
}

unsigned long
pm_plat_msec(void)
{
	UInt32 t, tps;

	t = TimGetTicks();
	tps = SysTicksPerSecond();
	return (unsigned long)((t / tps) * 1000 + (t % tps) * 1000 / tps);
}

static void
put32(unsigned char *p, UInt32 v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

unsigned long
pm_plat_entropy(unsigned char *buf, unsigned long len)
{
	UInt32 v[POOL_LEN + 8];
	unsigned long i, n;
	Int16 x, y;
	Boolean down;
	UInt32 freeb, maxb;

	MemMove(v, pool, sizeof pool);
	v[POOL_LEN] = TimGetTicks();
	v[POOL_LEN + 1] = TimGetSeconds();
	v[POOL_LEN + 2] = pool_count;
	EvtGetPen(&x, &y, &down);
	v[POOL_LEN + 3] = ((UInt32)(UInt16)x << 16) | (UInt16)y;
	v[POOL_LEN + 4] = KeyCurrentState();
	MemHeapFreeBytes(0, &freeb, &maxb);
	v[POOL_LEN + 5] = freeb ^ (maxb << 7);
	v[POOL_LEN + 6] = (UInt32)&x;
	v[POOL_LEN + 7] = TimGetTicks();

	/* Pack as bytes; pm_rand hashes whatever it gets. */
	n = 0;
	for (i = 0; i < POOL_LEN + 8 && n + 4 <= len; i ++) {
		put32(buf + n, v[i]);
		n += 4;
	}
	MemSet(pool, sizeof pool, 0);
	return n;
}

static DmOpenRef
seed_open(Boolean create)
{
	LocalID id;

	id = DmFindDatabase(0, SEED_DB_NAME);
	if (id == 0) {
		if (!create || DmCreateDatabase(0, SEED_DB_NAME, SEED_CREATOR,
			SEED_DB_TYPE, false) != errNone)
		{
			return NULL;
		}
		id = DmFindDatabase(0, SEED_DB_NAME);
		if (id == 0) {
			return NULL;
		}
	}
	return DmOpenDatabase(0, id, dmModeReadWrite);
}

unsigned long
pm_plat_seed_load(unsigned char *buf, unsigned long len)
{
	DmOpenRef db;
	MemHandle h;
	UInt32 size;

	db = seed_open(false);
	if (db == NULL) {
		return 0;
	}
	size = 0;
	if (DmNumRecords(db) > 0) {
		h = DmQueryRecord(db, 0);
		if (h != NULL) {
			size = MemHandleSize(h);
			if (size > len) {
				size = len;
			}
			MemMove(buf, MemHandleLock(h), (Int32)size);
			MemHandleUnlock(h);
		}
	}
	DmCloseDatabase(db);
	return size;
}

int
pm_plat_seed_save(const unsigned char *buf, unsigned long len)
{
	DmOpenRef db;
	MemHandle h;
	UInt16 at;
	Err err;

	db = seed_open(true);
	if (db == NULL) {
		return PM_ERR_RANDOM;
	}
	if (DmNumRecords(db) > 0) {
		h = DmGetRecord(db, 0);
		if (h != NULL && MemHandleSize(h) != len) {
			DmReleaseRecord(db, 0, false);
			h = DmResizeRecord(db, 0, len);
			if (h != NULL) {
				h = DmGetRecord(db, 0);
			}
		}
	} else {
		at = 0;
		h = DmNewRecord(db, &at, len);
	}
	if (h == NULL) {
		DmCloseDatabase(db);
		return PM_ERR_RANDOM;
	}
	err = DmWrite(MemHandleLock(h), 0, buf, len);
	MemHandleUnlock(h);
	DmReleaseRecord(db, 0, true);
	DmCloseDatabase(db);
	return err == errNone ? PM_OK : PM_ERR_RANDOM;
}

/*
 * Stands in for BearSSL's sysrng.c, which needs /dev/urandom. There is
 * no system source here; pm_rand injects the engine's entropy instead.
 */
br_prng_seeder
br_prng_seeder_system(const char **name)
{
	if (name != NULL) {
		*name = "none";
	}
	return 0;
}

/*
 * Record stores for the cache: one Palm database per store (type 'cach').
 * Records are written with DmWrite, as the storage heap needs.
 */
#define STORE_DB_TYPE  'cach'
#define MAX_STORES     2

static DmOpenRef stores[MAX_STORES];

long
pm_plat_store_open(const char *name)
{
	LocalID id;
	long h;

	for (h = 0; h < MAX_STORES && stores[h] != NULL; h ++) {
	}
	if (h == MAX_STORES) {
		return PM_ERR_PARAM;
	}
	id = DmFindDatabase(0, name);
	if (id == 0) {
		if (DmCreateDatabase(0, name, SEED_CREATOR, STORE_DB_TYPE, false)
			!= errNone)
		{
			return PM_ERR_STORE;
		}
		id = DmFindDatabase(0, name);
		if (id == 0) {
			return PM_ERR_STORE;
		}
	}
	stores[h] = DmOpenDatabase(0, id, dmModeReadWrite);
	return stores[h] != NULL ? h : PM_ERR_STORE;
}

void
pm_plat_store_close(long h)
{
	if (h >= 0 && h < MAX_STORES && stores[h] != NULL) {
		DmCloseDatabase(stores[h]);
		stores[h] = NULL;
	}
}

long
pm_plat_store_count(long h)
{
	if (h < 0 || h >= MAX_STORES || stores[h] == NULL) {
		return PM_ERR_PARAM;
	}
	return (long)DmNumRecords(stores[h]);
}

int
pm_plat_store_get(long h, unsigned long idx, void *buf, unsigned long max,
	unsigned long *len)
{
	MemHandle mh;
	UInt32 size;

	if (h < 0 || h >= MAX_STORES || stores[h] == NULL) {
		return PM_ERR_PARAM;
	}
	if (idx >= DmNumRecords(stores[h])) {
		return PM_ERR_NOENT;
	}
	mh = DmQueryRecord(stores[h], (UInt16)idx);
	if (mh == NULL) {
		return PM_ERR_STORE;
	}
	size = MemHandleSize(mh);
	if (max > 0 && buf != NULL) {
		MemMove(buf, MemHandleLock(mh), (Int32)(size < max ? size : max));
		MemHandleUnlock(mh);
	}
	*len = size;
	return PM_OK;
}

int
pm_plat_store_put(long h, unsigned long idx, const void *a, unsigned long alen,
	const void *b, unsigned long blen)
{
	MemHandle mh;
	UInt16 at;
	UInt8 *p;
	Err err;
	UInt32 total;

	if (h < 0 || h >= MAX_STORES || stores[h] == NULL) {
		return PM_ERR_PARAM;
	}
	total = alen + blen;
	if (total > PM_STORE_REC_MAX || idx > DmNumRecords(stores[h])) {
		return PM_ERR_PARAM;
	}
	if (total == 0) {
		total = 1;   /* no empty records on Palm OS */
	}
	at = (UInt16)idx;
	if (idx == DmNumRecords(stores[h])) {
		if (pm_plat_alloc_fails()) {
			return PM_ERR_STORE;
		}
		mh = DmNewRecord(stores[h], &at, total);
		if (mh == NULL) {
			return PM_ERR_STORE;
		}
	} else {
		mh = DmQueryRecord(stores[h], at);
		if (mh == NULL) {
			return PM_ERR_STORE;
		}
		if (MemHandleSize(mh) != total) {
			if (total > MemHandleSize(mh) && pm_plat_alloc_fails()) {
				return PM_ERR_STORE;
			}
			mh = DmResizeRecord(stores[h], at, total);
			if (mh == NULL) {
				return PM_ERR_STORE;
			}
		}
		mh = DmGetRecord(stores[h], at);
		if (mh == NULL) {
			return PM_ERR_STORE;
		}
	}
	p = (UInt8 *)MemHandleLock(mh);
	err = errNone;
	if (alen > 0) {
		err = DmWrite(p, 0, a, alen);
	}
	if (err == errNone && blen > 0) {
		err = DmWrite(p, alen, b, blen);
	}
	MemHandleUnlock(mh);
	DmReleaseRecord(stores[h], at, true);
	return err == errNone ? PM_OK : PM_ERR_STORE;
}

int
pm_plat_store_cut(long h, unsigned long n)
{
	UInt16 count;

	if (h < 0 || h >= MAX_STORES || stores[h] == NULL) {
		return PM_ERR_PARAM;
	}
	count = DmNumRecords(stores[h]);
	while (count > n) {
		count --;
		if (DmRemoveRecord(stores[h], count) != errNone) {
			return PM_ERR_STORE;
		}
	}
	return PM_OK;
}

/* Low memory test switch and the debug settings */

long pm_plat_fail_after = -1;
UInt32 pm_palm_idle_ms;

int
pm_plat_alloc_fails(void)
{
	if (pm_plat_fail_after < 0) {
		return 0;
	}
	if (pm_plat_fail_after == 0) {
		return 1;
	}
	pm_plat_fail_after --;
	return 0;
}

MemPtr
pm_palm_new(UInt32 size)
{
	return pm_plat_alloc_fails() ? NULL : MemPtrNew(size);
}

MemHandle
pm_palm_hnew(UInt32 size)
{
	return pm_plat_alloc_fails() ? NULL : MemHandleNew(size);
}

Err
pm_palm_hresize(MemHandle h, UInt32 size)
{
	if (size > MemHandleSize(h) && pm_plat_alloc_fails()) {
		return memErrNotEnoughSpace;
	}
	return MemHandleResize(h, size);
}

MemHandle
pm_palm_newrec(DmOpenRef db, UInt16 *at, UInt32 size)
{
	return pm_plat_alloc_fails() ? NULL : DmNewRecord(db, at, size);
}

Boolean
pm_palm_debug_load(void)
{
	DmOpenRef db;
	LocalID id;
	MemHandle h;
	const UInt8 *p;
	Boolean got;

	got = false;
	id = DmFindDatabase(0, PM_PALM_DEBUG_DB);
	if (id == 0) {
		return false;
	}
	db = DmOpenDatabase(0, id, dmModeReadOnly);
	if (db == NULL) {
		return false;
	}
	if (DmNumRecords(db) > 0) {
		h = DmQueryRecord(db, 0);
		if (h != NULL && MemHandleSize(h) >= 12) {
			p = (const UInt8 *)MemHandleLock(h);
			if (p[0] == 'p' && p[1] == 'M' && p[2] == 'D' && p[3] == '1') {
				pm_palm_idle_ms = (((UInt32)p[4] << 24) | ((UInt32)p[5] << 16)
					| ((UInt32)p[6] << 8) | p[7]) * 1000UL;
				pm_plat_fail_after = (long)(((UInt32)p[8] << 24) | ((UInt32)p[9] << 16)
					| ((UInt32)p[10] << 8) | p[11]);
				got = true;
			}
			MemHandleUnlock(h);
		}
	}
	DmCloseDatabase(db);
	return got;
}
