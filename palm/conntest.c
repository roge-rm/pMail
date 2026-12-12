/*
 * The step 2c connection test: connects to imap.gmail.com:993 through
 * the TLS helper (Pollen) or with TLS on the device, and shows the
 * times and the greeting. Used when there is no account yet.
 *
 * The helper's address comes from the "pMail Helper" database if there
 * is one (record 0: "HOST PORT", or "direct" for TLS on the device),
 * else from PM_HELPER_HOST and PM_HELPER_PORT.
 */
#include <PalmOS.h>
#include "applog.h"
#include "conntest.h"
#include "plat_palm.h"
#include "bench.h"
#include "pm_tls.h"
#include "pm_plat.h"
#include "pm_conn.h"

#define CONF_DB_NAME "pMail Helper"

#define HOST  "imap.gmail.com"
#define PORT  993
#define TIMEOUT_MS  30000UL

/* 16 KB in, 512 out: the smallest buffer Gmail works with. */
#define TLS_BUFSIZE  (BR_SSL_BUFSIZE_INPUT + 597)

/* Ticks spent in each kind of EC work during a handshake. */
static UInt32 ec_ticks[4];
static UInt16 ec_calls[4];

/*
 * EC calls timed by curve: 0 X25519, 1 P-256, 2 P-384, 3 other. The
 * handshake does the X25519 key exchange and verifies the chain and
 * the server's signature with muladd.
 */
static int
curve_slot(int curve)
{
	switch (curve) {
	case BR_EC_curve25519: return 0;
	case BR_EC_secp256r1:  return 1;
	case BR_EC_secp384r1:  return 2;
	default:               return 3;
	}
}

static uint32_t
timed_mul(unsigned char *G, size_t Glen, const unsigned char *x,
	size_t xlen, int curve)
{
	UInt32 t0;
	uint32_t r;
	int i;

	i = curve_slot(curve);
	t0 = TimGetTicks();
	r = br_ec_all_m15.mul(G, Glen, x, xlen, curve);
	ec_ticks[i] += TimGetTicks() - t0;
	ec_calls[i] ++;
	return r;
}

static size_t
timed_mulgen(unsigned char *R, const unsigned char *x, size_t xlen,
	int curve)
{
	UInt32 t0;
	size_t r;
	int i;

	i = curve_slot(curve);
	t0 = TimGetTicks();
	r = br_ec_all_m15.mulgen(R, x, xlen, curve);
	ec_ticks[i] += TimGetTicks() - t0;
	ec_calls[i] ++;
	return r;
}

static uint32_t
timed_muladd(unsigned char *A, const unsigned char *B, size_t len,
	const unsigned char *x, size_t xlen, const unsigned char *y,
	size_t ylen, int curve)
{
	UInt32 t0;
	uint32_t r;
	int i;

	i = curve_slot(curve);
	t0 = TimGetTicks();
	r = br_ec_all_m15.muladd(A, B, len, x, xlen, y, ylen, curve);
	ec_ticks[i] += TimGetTicks() - t0;
	ec_calls[i] ++;
	return r;
}

static br_ec_impl timed_ec;

static void
say_error(const char *what, int err, pm_tls *t)
{
	char s[96];

	if (t != NULL) {
		StrPrintF(s, "%s: %s (%ld, BearSSL %ld)", what, pm_err_text(err),
			(long)err, (long)br_ssl_engine_last_error(&t->cc.eng));
	} else {
		StrPrintF(s, "%s: %s (%ld)", what, pm_err_text(err), (long)err);
	}
	say(s);
}

/*
 * Settings from the "pMail Helper" database, record 0: "HOST PORT" for
 * the helper, or "direct". Leaves cfg as it is when there's none.
 */
static void
load_conf(pm_conn_cfg *cfg)
{
	LocalID id;
	DmOpenRef db;
	MemHandle h;
	char *p, *q;
	UInt32 size, i;
	UInt32 port;

	id = DmFindDatabase(0, CONF_DB_NAME);
	if (id == 0) {
		return;
	}
	db = DmOpenDatabase(0, id, dmModeReadOnly);
	if (db == NULL) {
		return;
	}
	h = DmQueryRecord(db, 0);
	if (h != NULL) {
		p = (char *)MemHandleLock(h);
		size = MemHandleSize(h);
		if (size >= 6 && MemCmp(p, "direct", 6) == 0) {
			cfg->via = PM_VIA_DIRECT;
		} else {
			for (i = 0; i < size && p[i] != ' ' && p[i] != 0; i ++) {
			}
			if (i > 0 && i < sizeof cfg->helper_host && i < size) {
				MemMove(cfg->helper_host, p, (Int32)i);
				cfg->helper_host[i] = 0;
				port = 0;
				for (q = p + i + 1; q < p + size && *q >= '0' && *q <= '9'; q ++) {
					port = port * 10 + (UInt32)(*q - '0');
				}
				if (port > 0 && port < 65536) {
					cfg->helper_port = (UInt16)port;
				}
				cfg->via = PM_VIA_HELPER;
			}
		}
		MemHandleUnlock(h);
	}
	DmCloseDatabase(db);
}

/* Time spent in the EC code by curve during the last handshake. */
static void
say_ec(void)
{
	static const char *const names[3] = { "X25519", "P-256", "P-384" };
	char s[48], a[16];
	int i;

	for (i = 0; i < 3; i ++) {
		fmt_secs(a, ec_ticks[i]);
		StrPrintF(s, "  %s: %s s in %ld calls", names[i], a,
			(long)ec_calls[i]);
		say(s);
	}
}

/*
 * The whole step: NetLib, then through the helper (or random and the
 * handshake on the device), greeting, logout. force_direct uses TLS on
 * the device whatever the setting.
 */
void
conntest_run(Boolean force_direct)
{
	pm_conn_cfg cfg;
	pm_conn *c;
	pm_tls *t;
	pm_rand *r;
	unsigned char *buf;
	char s[100], a[16], b[16];
	UInt32 t0, t1;
	Err nerr;
	int err;

	say_on_screen = true;
	say_clear();
	applog_open();
	say_clock();
	say_heap("at start");

	pm_conn_cfg_default(&cfg);
	load_conf(&cfg);
	if (force_direct) {
		cfg.via = PM_VIA_DIRECT;
	}
	t = NULL;
	r = NULL;
	buf = NULL;
	c = (pm_conn *)MemPtrNew(sizeof *c);
	if (c == NULL) {
		say_error("Memory", PM_ERR_NOMEM, NULL);
		goto done;
	}
	if (cfg.via == PM_VIA_DIRECT) {
		t = (pm_tls *)MemPtrNew(sizeof *t);
		r = (pm_rand *)MemPtrNew(sizeof *r);
		buf = (unsigned char *)MemPtrNew(TLS_BUFSIZE);
		if (t == NULL || r == NULL || buf == NULL) {
			say_error("Memory", PM_ERR_NOMEM, NULL);
			goto done;
		}
		StrPrintF(s, "TLS on the device. Sizes: pm_tls %lu, buffer %lu, rand %lu",
			(unsigned long)sizeof *t, (unsigned long)TLS_BUFSIZE,
			(unsigned long)sizeof *r);
	} else {
		StrPrintF(s, "Through Pollen at %s:%lu", cfg.helper_host,
			(unsigned long)cfg.helper_port);
	}
	say(s);

	say("Opening NetLib");
	nerr = pm_palm_net_open();
	if (nerr != errNone) {
		StrPrintF(s, "NetLib open failed: 0x%lx", (unsigned long)nerr);
		say(s);
		goto done;
	}
	say_heap("NetLib open");

	t0 = TimGetTicks();
	if (cfg.via == PM_VIA_DIRECT) {
		err = pm_rand_init(r);
		if (err != PM_OK) {
			say_error("Random", err, NULL);
			goto done;
		}
		pm_tls_init(t, buf, TLS_BUFSIZE);
		MemSet(ec_ticks, sizeof ec_ticks, 0);
		MemSet(ec_calls, sizeof ec_calls, 0);
		t->ec = &timed_ec;
		t1 = TimGetTicks();
		fmt_secs(a, t1 - t0);
		StrPrintF(s, "Random seeded in %s s", a);
		say(s);
	}
	pm_conn_init(c, &cfg, t, r);

	err = pm_conn_open(c, HOST, PORT, TIMEOUT_MS);
	if (err != PM_OK) {
		say_error(cfg.via == PM_VIA_DIRECT ? "TLS" : "Connect", err, t);
		if (cfg.via == PM_VIA_DIRECT) {
			say_ec();
		}
		goto done;
	}
	fmt_ms(a, c->connect_ms);
	fmt_ms(b, c->ready_ms);
	if (cfg.via == PM_VIA_DIRECT) {
		StrPrintF(s, "Connect %s s, handshake %s s", a, b);
		say(s);
		say_ec();
		StrPrintF(s, "Suite %s", pm_tls_suite_name(pm_tls_suite(t)));
		say(s);
		StrPrintF(s, "Curve %s", pm_tls_curve_name(pm_tls_curve(t)));
		say(s);
	} else {
		StrPrintF(s, "Connect %s s, OK %s s later", a, b);
		say(s);
	}

	if (pm_conn_read_line(c, s, sizeof s) < 0) {
		say_error("Read", t != NULL ? t->err : c->err, t);
		pm_conn_close(c);
		goto done;
	}
	say(s);
	pm_conn_write(c, "a1 LOGOUT\r\n", 11);
	pm_conn_flush(c);
	pm_conn_close(c);
	fmt_secs(b, TimGetTicks() - t0);
	StrPrintF(s, "Done in %s s", b);
	say(s);
	say_heap("after");

done:
	say_stack();
	if (buf != NULL) {
		MemSet(buf, TLS_BUFSIZE, 0);
		MemPtrFree(buf);
	}
	if (r != NULL) {
		MemSet(r, sizeof *r, 0);
		MemPtrFree(r);
	}
	if (t != NULL) {
		MemSet(t, sizeof *t, 0);   /* holds the session keys */
		MemPtrFree(t);
	}
	if (c != NULL) {
		MemPtrFree(c);
	}
	applog_close();
}

void
conntest_init(void)
{
	timed_ec = br_ec_all_m15;
	timed_ec.mul = timed_mul;
	timed_ec.mulgen = timed_mulgen;
	timed_ec.muladd = timed_muladd;
}

void
conntest_bench(void)
{
	say_on_screen = true;
	say_clear();
	applog_open();
	pm_palm_bench(say);
	applog_close();
}
