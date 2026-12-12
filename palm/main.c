/*
 * pMail, step 2c: connects to imap.gmail.com:993 on launch, through the
 * TLS helper (Pollen) by default, and shows the times and the greeting.
 * Connect (or Enter) connects again the same way, D connects with TLS on
 * the device, Bench (or B) runs the crypto benchmarks. Every line shown
 * also goes into the "pMail Log" database, one record per line.
 *
 * The helper's address comes from the "pMail Helper" database if there
 * is one (record 0: "HOST PORT", or "direct" for TLS on the device),
 * else from PM_HELPER_HOST and PM_HELPER_PORT.
 */
#include <PalmOS.h>
#include "pMailRsc.h"
#include "plat_palm.h"
#include "bench.h"
#include "pm_tls.h"
#include "pm_plat.h"
#include "pm_conn.h"

#define appCreator   'RMRF'
#define LOG_DB_NAME  "pMail Log"
#define LOG_DB_TYPE  'log '
#define CONF_DB_NAME "pMail Helper"

#define HOST  "imap.gmail.com"
#define PORT  993
#define TIMEOUT_MS  30000UL

/* 16 KB in, 512 out: the smallest buffer Gmail works with. */
#define TLS_BUFSIZE  (BR_SSL_BUFSIZE_INPUT + 597)

#define LINE_H     11
#define TOP        16
#define COL_W      280
#define MAX_LINES  ((160 - TOP) / LINE_H)

#define STACK_FILL  0x55

static UInt16 line_no;
static DmOpenRef log_db;
static Boolean started;

/* Stack bounds from SysGetStackInfo and how much the TLS run used. */
static UInt8 *stack_lo, *stack_hi;

/* Ticks spent in each kind of EC work during a handshake. */
static UInt32 ec_ticks[4];
static UInt16 ec_calls[4];

/* Grows the form to the whole display, 560 x 160 on a Dana with the wTap resource. */
static void
FormFillScreen(FormPtr frm)
{
	RectangleType r;

	r.topLeft.x = 0;
	r.topLeft.y = 0;
	WinGetDisplayExtent(&r.extent.x, &r.extent.y);
	WinSetWindowBounds(FrmGetWindowHandle(frm), &r);
}

static void
log_open(void)
{
	LocalID id;

	id = DmFindDatabase(0, LOG_DB_NAME);
	if (id != 0) {
		DmDeleteDatabase(0, id);
	}
	if (DmCreateDatabase(0, LOG_DB_NAME, appCreator, LOG_DB_TYPE, false)
		!= errNone)
	{
		return;
	}
	id = DmFindDatabase(0, LOG_DB_NAME);
	if (id != 0) {
		log_db = DmOpenDatabase(0, id, dmModeReadWrite);
	}
}

static void
log_close(void)
{
	if (log_db != NULL) {
		DmCloseDatabase(log_db);
		log_db = NULL;
	}
}

/* Shows a line (two columns of MAX_LINES) and adds it to the log. */
static void
say(const char *s)
{
	RectangleType r;
	UInt16 len, at;
	Coord x, y;
	MemHandle h;

	len = (UInt16)StrLen(s);
	if (line_no >= 2 * MAX_LINES) {
		line_no = 0;
	}
	x = (Coord)(line_no < MAX_LINES ? 4 : COL_W + 4);
	y = (Coord)(TOP + (line_no % MAX_LINES) * LINE_H);
	r.topLeft.x = x;
	r.topLeft.y = y;
	r.extent.x = COL_W - 6;
	r.extent.y = LINE_H;
	WinEraseRectangle(&r, 0);
	FntSetFont(stdFont);
	WinDrawTruncChars(s, (Int16)len, x, y, COL_W - 6);
	line_no ++;

	if (log_db != NULL) {
		at = dmMaxRecordIndex;
		h = DmNewRecord(log_db, &at, (UInt32)len + 1);
		if (h != NULL) {
			DmWrite(MemHandleLock(h), 0, s, (UInt32)len + 1);
			MemHandleUnlock(h);
			DmReleaseRecord(log_db, at, true);
		}
	}
}

static void
clear_lines(void)
{
	RectangleType r;

	r.topLeft.x = 0;
	r.topLeft.y = TOP;
	r.extent.x = 560;
	r.extent.y = 160 - TOP;
	WinEraseRectangle(&r, 0);
	line_no = 0;
}

static void
say_heap(const char *when)
{
	char s[80];
	UInt32 freeb, maxb;

	MemHeapFreeBytes(0, &freeb, &maxb);
	StrPrintF(s, "Heap %s: %lu free, %lu max chunk", when,
		(unsigned long)freeb, (unsigned long)maxb);
	say(s);
}

/* Hundredths of a second as "S.HH". */
static void
fmt_secs(char *s, UInt32 ticks)
{
	UInt32 tps, cs;

	tps = SysTicksPerSecond();
	cs = (ticks / tps) * 100 + (ticks % tps) * 100 / tps;
	StrPrintF(s, "%lu.%s%lu", (unsigned long)(cs / 100),
		cs % 100 < 10 ? "0" : "", (unsigned long)(cs % 100));
}

/*
 * Fills the unused part of the stack with STACK_FILL, below the
 * current frame with some room to spare.
 */
static void
stack_paint(void)
{
	MemPtr lo, hi;
	UInt8 here, *p;

	if (!SysGetStackInfo(&lo, &hi)) {
		stack_lo = NULL;
		return;
	}
	stack_lo = (UInt8 *)lo;
	stack_hi = (UInt8 *)hi;
	if (stack_lo > stack_hi) {
		p = stack_lo;
		stack_lo = stack_hi;
		stack_hi = p;
	}
	for (p = stack_lo + 32; p < &here - 256; p ++) {
		*p = STACK_FILL;
	}
}

/* Bytes of stack used so far, from the top to the lowest touched byte. */
static UInt32
stack_used(void)
{
	UInt8 *p;

	if (stack_lo == NULL) {
		return 0;
	}
	for (p = stack_lo + 32; p < stack_hi && *p == STACK_FILL; p ++) {
	}
	return (UInt32)(stack_hi - p);
}

static void
status_line(const char *msg)
{
	say(msg);
}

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

/* Milliseconds as "S.MMM". */
static void
fmt_ms(char *s, UInt32 ms)
{
	StrPrintF(s, "%lu.%s%lu", (unsigned long)(ms / 1000),
		ms % 1000 < 100 ? (ms % 1000 < 10 ? "00" : "0") : "",
		(unsigned long)(ms % 1000));
}

static void
say_clock(void)
{
	char s[64];
	DateTimeType dt;
	unsigned long now;

	now = pm_plat_time();
	TimSecondsToDateTime(TimGetSeconds(), &dt);
	StrPrintF(s, "Clock %ld-%s%ld-%s%ld %s%ld:%s%ld (unix %lu)",
		(long)dt.year, dt.month < 10 ? "0" : "", (long)dt.month,
		dt.day < 10 ? "0" : "", (long)dt.day,
		dt.hour < 10 ? "0" : "", (long)dt.hour,
		dt.minute < 10 ? "0" : "", (long)dt.minute, now);
	say(s);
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
static void
run_connect(Boolean force_direct)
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

	clear_lines();
	log_close();
	log_open();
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
	StrPrintF(s, "Stack used %lu of %lu", stack_used(),
		(unsigned long)(stack_hi - stack_lo));
	say(s);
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
	log_close();
}

/* Two tap targets in the title bar, right side. */
#define BTN_Y      1
#define BTN_H      11
#define CONNECT_X  420
#define CONNECT_W  60
#define BENCH_X    490
#define BENCH_W    60

static void
draw_button(const char *label, Coord x, Coord w)
{
	RectangleType r;
	Int16 len;

	r.topLeft.x = x;
	r.topLeft.y = BTN_Y;
	r.extent.x = w;
	r.extent.y = BTN_H;
	WinEraseRectangle(&r, 3);
	WinDrawRectangleFrame(roundFrame, &r);
	FntSetFont(stdFont);
	len = (Int16)StrLen(label);
	WinDrawChars(label, len, (Coord)(x + (w - FntCharsWidth(label, len)) / 2),
		BTN_Y);
}

static void
FormDraw(FormPtr frm)
{
	FrmDrawForm(frm);
	draw_button("Connect", CONNECT_X, CONNECT_W);
	draw_button("Bench", BENCH_X, BENCH_W);
}

static void
run_bench(void)
{
	clear_lines();
	log_close();
	log_open();
	pm_palm_bench(say);
	log_close();
}

static Boolean
MainFormHandleEvent(EventPtr e)
{
	FormPtr frm = FrmGetActiveForm();

	switch (e->eType) {
	case frmOpenEvent:
		FormFillScreen(frm);
		FormDraw(frm);
		return true;
	case frmUpdateEvent:
		FormDraw(frm);
		return true;
	case keyDownEvent:
		if (e->data.keyDown.chr == chrLineFeed
			|| e->data.keyDown.chr == chrCarriageReturn)
		{
			run_connect(false);
			return true;
		}
		if (e->data.keyDown.chr == 'd' || e->data.keyDown.chr == 'D') {
			run_connect(true);
			return true;
		}
		if (e->data.keyDown.chr == 'b' || e->data.keyDown.chr == 'B') {
			run_bench();
			return true;
		}
		return false;
	case penDownEvent:
		if (e->screenY >= BTN_Y && e->screenY < BTN_Y + BTN_H + 2) {
			if (e->screenX >= CONNECT_X && e->screenX < CONNECT_X + CONNECT_W) {
				run_connect(false);
				return true;
			}
			if (e->screenX >= BENCH_X && e->screenX < BENCH_X + BENCH_W) {
				run_bench();
				return true;
			}
		}
		return false;
	default:
		return false;
	}
}

static Boolean
AppHandleEvent(EventPtr e)
{
	if (e->eType == frmLoadEvent) {
		FormPtr frm = FrmInitForm(e->data.frmLoad.formID);

		FrmSetActiveForm(frm);
		FrmSetEventHandler(frm, MainFormHandleEvent);
		return true;
	}
	return false;
}

UInt32
PilotMain(UInt16 cmd, void *params, UInt16 flags)
{
	EventType e;
	Err err;

	if (cmd != sysAppLaunchCmdNormalLaunch) {
		return 0;
	}
	stack_paint();
	timed_ec = br_ec_all_m15;
	timed_ec.mul = timed_mul;
	timed_ec.mulgen = timed_mulgen;
	timed_ec.muladd = timed_muladd;
	pm_palm_status = status_line;

	FrmGotoForm(MainForm);
	do {
		/* Connect once the form is up, then wait for keys. */
		EvtGetEvent(&e, started ? evtWaitForever : 10);
		pm_palm_stir((UInt32)e.eType);
		if (e.eType == nilEvent && !started && FrmGetActiveForm() != NULL) {
			started = true;
			run_connect(false);
#ifdef PM_PALM_BENCH
			/* Test builds: the benchmarks right after, for scripted runs. */
			run_bench();
#endif
			continue;
		}
		if (SysHandleEvent(&e))
			continue;
		if (MenuHandleEvent(0, &e, &err))
			continue;
		if (AppHandleEvent(&e))
			continue;
		FrmDispatchEvent(&e);
	} while (e.eType != appStopEvent);

	FrmCloseAllForms();
	pm_palm_net_close();
	return 0;
}
