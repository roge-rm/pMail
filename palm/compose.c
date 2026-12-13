/*
 * Compose and send (see compose.h). The four texts live in Palm fields
 * on the ComposeForm and nowhere else: the send reads them in place and a
 * draft is written to its record straight from them. While the form is
 * closed the text handles are held here.
 */
#include <PalmOS.h>
#include "pMailRsc.h"
#include "compose.h"
#include "mailview.h"
#include "progress.h"
#include "account.h"
#include "applog.h"
#include "plat_palm.h"
#include "pm_conn.h"
#include "pm_err.h"
#include "pm_plat.h"
#include "pm_smtp.h"

#define TIMEOUT_MS   30000UL
#define BODY_MAX     32000UL

/* Screen: a header row and its rule, a row each for To, Cc and Subject, the body. */
#define SCR_W     560
#define HEAD_H    12
#define ROW_H     11
#define LABEL_X   2
#define ROW_TO    14
#define RULE_Y    50

/* Dana keyboard events: chr AS_VIRTUAL_KEY, keyCode an icode with modifiers. */
#define AS_VIRTUAL_KEY    0x2000
#define ICODE_DOWN_ARROW  0x0D
#define ICODE_UP_ARROW    0x4B
#define ICODE_LEFT_ARROW  0x49
#define ICODE_RIGHT_ARROW 0x4A
#define ICODE_RETURN      0x40
#define ICODE_ESC         0x48
#define ICODE_TAB         0x06
#define ICODE_BACKSPACE   0x03
#define ICODE_FUNCTION    0x2000

#define DRAFT_VERSION  2   /* 1 had no In-Reply-To and References; still read */
#define DRAFT_STRS     (1 + F_COUNT + 2)

enum { F_TO, F_CC, F_SUBJ, F_BODY, F_COUNT };
enum { M_EDIT, M_ASK, M_ERR };

static const UInt16 field_id[F_COUNT] = { FldTo, FldCc, FldSubject, FldBody };
static const char *const label[3] = { "To:", "Cc:", "Subject:" };

static MemHandle held[F_COUNT];   /* text while the form is closed */
static Boolean is_open;           /* compose has the screen, or is about to */
static Boolean leaving;           /* going back to the list */
static Boolean busy;              /* sending */
static int mode;
static Int32 draft_idx;           /* the draft this came from or was saved as, -1 if none */
static char note[100];            /* right of the header row */
static Boolean note_err;
static char errtext[400];         /* shown in the error panel */
static char leave_note[48];
static Boolean leave_err;
static void (*old_status)(const char *);
static char irt[PM_ENV_ID];       /* In-Reply-To of a reply, "" if none */
static char refs[PM_ENV_REFS];    /* its References */
static const char *what = "New message";
static Boolean body_first;        /* the cursor starts at the top of the body */

/* Drafts */

static DmOpenRef
drafts_open(Boolean create)
{
	LocalID id;

	id = DmFindDatabase(0, COMPOSE_DB_NAME);
	if (id == 0 && create) {
		if (DmCreateDatabase(0, COMPOSE_DB_NAME, 'RMRF', COMPOSE_DB_TYPE, false) != errNone) {
			return NULL;
		}
		id = DmFindDatabase(0, COMPOSE_DB_NAME);
	}
	if (id == 0) {
		return NULL;
	}
	return DmOpenDatabase(0, id, dmModeReadWrite);
}

/*
 * The record's strings: address, the four texts, In-Reply-To and
 * References ("" in a version 1 draft). False if it's not a draft.
 */
static Boolean
draft_parse(const UInt8 *p, UInt32 size, const char *s[DRAFT_STRS])
{
	UInt32 pos, i;
	int k, n;

	if (size < 2 || (p[0] != 1 && p[0] != DRAFT_VERSION)) {
		return false;
	}
	n = p[0] == 1 ? 1 + F_COUNT : DRAFT_STRS;
	s[DRAFT_STRS - 2] = s[DRAFT_STRS - 1] = "";
	pos = 2;
	for (k = 0; k < n; k ++) {
		s[k] = (const char *)p + pos;
		for (i = pos; i < size && p[i] != 0; i ++) {
		}
		if (i >= size) {
			return false;
		}
		pos = i + 1;
	}
	return true;
}

UInt16
compose_drafts(const char *address)
{
	DmOpenRef db;
	MemHandle h;
	const char *s[DRAFT_STRS];
	UInt16 i, n, count;

	db = drafts_open(false);
	if (db == NULL) {
		return 0;
	}
	count = 0;
	n = DmNumRecords(db);
	for (i = 0; i < n; i ++) {
		h = DmQueryRecord(db, i);
		if (h != NULL) {
			if (draft_parse((const UInt8 *)MemHandleLock(h), MemHandleSize(h), s)
				&& StrCaselessCompare(s[0], address) == 0)
			{
				count ++;
			}
			MemHandleUnlock(h);
		}
	}
	DmCloseDatabase(db);
	return count;
}

static void
draft_delete(Int32 idx)
{
	DmOpenRef db;

	if (idx < 0) {
		return;
	}
	db = drafts_open(false);
	if (db != NULL) {
		if (idx < DmNumRecords(db)) {
			DmRemoveRecord(db, (UInt16)idx);
		}
		DmCloseDatabase(db);
	}
}

/* Bytes in the draft record of these texts. */
static UInt32
draft_size(const char *t[F_COUNT])
{
	UInt32 size;
	int k;

	size = 2 + StrLen(mail_acct()->address) + 1 + StrLen(irt) + 1 + StrLen(refs) + 1;
	for (k = 0; k < F_COUNT; k ++) {
		size += StrLen(t[k]) + 1;
	}
	return size;
}

/* Writes the texts as the draft (a new record, or replacing draft_idx). */
static Err
draft_write(const char *t[F_COUNT])
{
	DmOpenRef db;
	MemHandle h;
	UInt8 *p;
	const char *addr;
	UInt32 size, off, len;
	UInt16 n;
	Boolean replace;
	Err err;
	int k;
	static const UInt8 head[2] = { DRAFT_VERSION, 0 };

	addr = mail_acct()->address;
	size = draft_size(t);
	db = drafts_open(true);
	if (db == NULL) {
		return dmErrCantOpen;
	}
	replace = draft_idx >= 0 && draft_idx < DmNumRecords(db);
	n = replace ? (UInt16)draft_idx : dmMaxRecordIndex;
	h = pm_palm_newrec(db, &n, size);
	if (h == NULL) {
		err = DmGetLastErr();
		DmCloseDatabase(db);
		return err != errNone ? err : memErrNotEnoughSpace;
	}
	p = (UInt8 *)MemHandleLock(h);
	err = DmWrite(p, 0, head, 2);
	off = 2;
	len = StrLen(addr) + 1;
	if (err == errNone) {
		err = DmWrite(p, off, addr, len);
	}
	off += len;
	for (k = 0; k < F_COUNT && err == errNone; k ++) {
		len = StrLen(t[k]) + 1;
		err = DmWrite(p, off, t[k], len);
		off += len;
	}
	len = StrLen(irt) + 1;
	if (err == errNone) {
		err = DmWrite(p, off, irt, len);
	}
	off += len;
	if (err == errNone) {
		err = DmWrite(p, off, refs, StrLen(refs) + 1);
	}
	MemHandleUnlock(h);
	DmReleaseRecord(db, n, true);
	if (err != errNone) {
		DmRemoveRecord(db, n);
	} else {
		if (replace) {
			DmRemoveRecord(db, (UInt16)(n + 1));
		}
		draft_idx = n;
	}
	DmCloseDatabase(db);
	return err;
}

/* A handle holding s (len bytes), or NULL for an empty one. */
static MemHandle
text_handle(const char *s, UInt32 len)
{
	MemHandle h;
	char *p;

	if (len == 0) {
		return NULL;
	}
	h = pm_palm_hnew(len + 1);
	if (h == NULL) {
		return NULL;
	}
	p = (char *)MemHandleLock(h);
	MemMove(p, s, (Int32)len);
	p[len] = 0;
	MemHandleUnlock(h);
	return h;
}

static void
free_held(void)
{
	int k;

	for (k = 0; k < F_COUNT; k ++) {
		if (held[k] != NULL) {
			MemHandleFree(held[k]);
			held[k] = NULL;
		}
	}
}

static Boolean draft_nomem;      /* the last draft_load had no memory for it */

/* Loads the newest draft of the account into held. False if there isn't one or no memory (draft_nomem). */
static Boolean
draft_load(void)
{
	DmOpenRef db;
	MemHandle h;
	const char *s[DRAFT_STRS];
	const char *address;
	UInt16 i;
	Boolean ok;
	int k;

	address = mail_acct()->address;
	draft_nomem = false;
	db = drafts_open(false);
	if (db == NULL) {
		return false;
	}
	ok = false;
	for (i = DmNumRecords(db); i > 0 && !ok && !draft_nomem; i --) {
		h = DmQueryRecord(db, (UInt16)(i - 1));
		if (h == NULL) {
			continue;
		}
		if (draft_parse((const UInt8 *)MemHandleLock(h), MemHandleSize(h), s)
			&& StrCaselessCompare(s[0], address) == 0)
		{
			ok = true;
			draft_idx = i - 1;
			for (k = 0; k < F_COUNT; k ++) {
				held[k] = text_handle(s[1 + k], StrLen(s[1 + k]));
				if (held[k] == NULL && s[1 + k][0] != 0) {
					ok = false;
					draft_nomem = true;
				}
			}
			StrNCopy(irt, s[1 + F_COUNT], sizeof irt - 1);
			irt[sizeof irt - 1] = 0;
			StrNCopy(refs, s[2 + F_COUNT], sizeof refs - 1);
			refs[sizeof refs - 1] = 0;
		}
		MemHandleUnlock(h);
	}
	DmCloseDatabase(db);
	if (!ok) {
		free_held();
		draft_idx = -1;
	}
	return ok;
}

/* Fields */

static FieldPtr
fld(FormPtr f, int k)
{
	return (FieldPtr)FrmGetObjectPtr(f, FrmGetObjectIndex(f, field_id[k]));
}

/* The field's text, locked (the handle goes in *h), or "". */
static const char *
lock_text(FieldPtr fp, MemHandle *h)
{
	*h = FldGetTextHandle(fp);
	if (*h == NULL) {
		return "";
	}
	return (const char *)MemHandleLock(*h);
}

static void
unlock_text(MemHandle h)
{
	if (h != NULL) {
		MemHandleUnlock(h);
	}
}

static int
focus_field(FormPtr f)
{
	UInt16 i;
	int k;

	i = FrmGetFocus(f);
	for (k = 0; k < F_COUNT; k ++) {
		if (i == FrmGetObjectIndex(f, field_id[k])) {
			return k;
		}
	}
	return -1;
}

static void
focus_to(FormPtr f, int k)
{
	FieldPtr fp;

	if (k < 0 || k >= F_COUNT) {
		return;
	}
	FrmSetFocus(f, FrmGetObjectIndex(f, field_id[k]));
	fp = fld(f, k);
	FldSetInsertionPoint(fp, FldGetTextLength(fp));
}

static Boolean
any_text(FormPtr f)
{
	int k;

	for (k = 0; k < F_COUNT; k ++) {
		if (FldGetTextLength(fld(f, k)) > 0) {
			return true;
		}
	}
	return false;
}

static Boolean
any_dirty(FormPtr f)
{
	int k;

	for (k = 0; k < F_COUNT; k ++) {
		if (FldDirty(fld(f, k))) {
			return true;
		}
	}
	return false;
}

static char errline[48];

/* Saves the draft from the fields. When storage is full the cache gives way and it's tried once more. */
static Err
save_fields(FormPtr f)
{
	MemHandle h[F_COUNT];
	const char *t[F_COUNT];
	Err err;
	int k;

	for (k = 0; k < F_COUNT; k ++) {
		t[k] = lock_text(fld(f, k), &h[k]);
	}
	err = draft_write(t);
	if (err != errNone && mail_squeeze(draft_size(t))) {
		err = draft_write(t);
	}
	if (err != errNone) {
		StrPrintF(errline, "Compose: draft not saved (0x%lx)", (unsigned long)err);
		applog(errline);
	}
	for (k = 0; k < F_COUNT; k ++) {
		unlock_text(h[k]);
		if (err == errNone) {
			FldSetDirty(fld(f, k), false);
		}
	}
	return err;
}

/* Drawing */

static void
erase(Coord x, Coord y, Coord w, Coord h)
{
	RectangleType r;

	r.topLeft.x = x;
	r.topLeft.y = y;
	r.extent.x = w;
	r.extent.y = h;
	WinEraseRectangle(&r, 0);
}

static void
draw_head(void)
{
	char l[PM_IMAP_USER_MAX + 24];
	const char *right;
	Int16 len, tw;

	erase(0, 0, SCR_W, HEAD_H + 1);
	FntSetFont(boldFont);
	if (note_err) {
		WinDrawTruncChars(note, (Int16)StrLen(note), 2, 0, SCR_W - 4);
	} else {
		StrPrintF(l, "%s, from %s", draft_idx >= 0 ? "Draft" : what,
			mail_acct()->address);
		WinDrawTruncChars(l, (Int16)StrLen(l), 2, 0, 300);
		FntSetFont(stdFont);
		right = note[0] != 0 ? note : "Tab: next field, Ctrl-Enter: send, Ctrl-S: save, Esc: close";
		len = (Int16)StrLen(right);
		tw = FntCharsWidth(right, len);
		if (tw > SCR_W - 310) {
			WinDrawTruncChars(right, len, 306, 0, SCR_W - 310);
		} else {
			WinDrawChars(right, len, (Coord)(SCR_W - 2 - tw), 0);
		}
	}
	FntSetFont(stdFont);
	WinDrawLine(0, HEAD_H, SCR_W - 1, HEAD_H);
}

static void
set_note(const char *s, Boolean err)
{
	char line[16 + sizeof note];

	StrNCopy(note, s, sizeof note - 1);
	note[sizeof note - 1] = 0;
	note_err = err;
	if (err && note[0] != 0) {
		StrPrintF(line, "Compose note: %s", note);
		applog(line);
	}
	draw_head();
}

static void
draw_form(FormPtr f)
{
	int k;

	FrmDrawForm(f);
	FntSetFont(stdFont);
	for (k = 0; k < 3; k ++) {
		WinDrawChars(label[k], (Int16)StrLen(label[k]), LABEL_X, (Coord)(ROW_TO + k * ROW_H));
	}
	WinDrawLine(0, RULE_Y, SCR_W - 1, RULE_Y);
	draw_head();
}

/* A box over the body with text wrapped to it, for errors. */
static void
draw_panel(FormPtr f, const char *s)
{
	RectangleType r;
	Coord y;
	UInt16 n;
	Int16 lines;

	(void)f;
	FntSetFont(stdFont);
	r.topLeft.x = 20;
	r.topLeft.y = 64;
	r.extent.x = 520;
	r.extent.y = 6 * ROW_H + 8;
	WinEraseRectangle(&r, 0);
	WinDrawRectangleFrame(simpleFrame, &r);
	y = (Coord)(r.topLeft.y + 4);
	for (lines = 0; lines < 5 && *s != 0; lines ++) {
		n = FntWordWrap(s, 504);
		if (n == 0) {
			break;
		}
		while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == ' ')) {
			n --;
		}
		WinDrawChars(s, (Int16)n, (Coord)(r.topLeft.x + 8), y);
		y = (Coord)(y + ROW_H);
		s += n;
		while (*s == '\n' || *s == ' ') {
			s ++;
		}
	}
	y = (Coord)(r.topLeft.y + 4 + 5 * ROW_H);
	WinDrawChars("Press a key.", 12, (Coord)(r.topLeft.x + 8), y);
}

/* Sending */

static Boolean
is_escape(WChar c, UInt16 code)
{
	return c == chrEscape || (c == AS_VIRTUAL_KEY && (code & 0xFF) == ICODE_ESC);
}

typedef struct {
	pm_conn conn;
	pm_smtp sm;
} send_state;

static int
send_progress(void *ctx, unsigned long bytes)
{
	SysEventType e;

	(void)ctx;
	pm_palm_stir((UInt32)bytes);
	/* Keys typed during a send are dropped, so an Esc behind them is still seen. */
	while (!EvtKeyQueueEmpty() && EvtDequeueKeyEvent(&e, 1) == errNone
		&& !is_escape(e.data.keyDown.chr, e.data.keyDown.keyCode))
	{
		EvtDequeueKeyEvent(&e, 0);
	}
	return prog_alive() ? 1 : 0;
}

/* The Palm's zone: minutes east of UTC, daylight saving included. */
static long
zone_minutes(void)
{
	return (long)PrefGetPreference(prefTimeZone)
		+ (long)PrefGetPreference(prefDaylightSavingAdjustment);
}

static void
leave(const char *s, Boolean err)
{
	StrNCopy(leave_note, s, sizeof leave_note - 1);
	leave_note[sizeof leave_note - 1] = 0;
	leave_err = err;
	leaving = true;
	FrmGotoForm(MainForm);
}

/* Adds s to errtext, cut to fit. */
static void
err_add(const char *s)
{
	UInt16 n;

	n = StrLen(errtext);
	while (*s != 0 && n < sizeof errtext - 1) {
		errtext[n ++] = *s ++;
	}
	errtext[n] = 0;
}

/* What went wrong, for the panel: the error, the address, the server's words. */
static void
error_text(int err, const pm_smtp *sm, Boolean reached)
{
	errtext[0] = 0;
	err_add("Not sent: ");
	err_add(pm_err_text(err));
	if (reached && sm->bad[0] != 0) {
		err_add(" (");
		err_add(sm->bad);
		err_add(")");
	}
	if (reached && sm->text[0] != 0) {
		err_add(". The server said: ");
		if (sm->code[0] != 0) {
			err_add(sm->code);
			err_add(" ");
		}
		err_add(sm->text);
	}
}

/* Check, connect, log in, send. Returns once it's sent or has failed. */
static void
do_send(FormPtr f)
{
	MemHandle h[F_COUNT];
	const char *t[F_COUNT];
	const pm_account *a;
	pm_conn_cfg cfg;
	pm_smtp_msg m;
	pm_imap_io io;
	send_state *st;
	pm_conn_psk *ps;
	pm_tls *tls;
	pm_rand *rnd;
	char s[100], bad[PM_SMTP_ADDR], x[16], y[16];
	UInt32 t0, t1;
	Boolean reached;
	Err nerr;
	int k, n, cc, err;

	bad[0] = 0;
	n = cc = 0;
	a = mail_acct();
	for (k = 0; k < F_COUNT; k ++) {
		t[k] = lock_text(fld(f, k), &h[k]);
	}
	err = pm_smtp_addr_check(t[F_TO], &n, bad);
	if (err == PM_OK) {
		err = pm_smtp_addr_check(t[F_CC], &cc, bad);
	}
	if (err == PM_OK && !account_ready(a)) {
		err = PM_ERR_NOPASS;
	}
	if (err == PM_OK && n + cc == 0) {
		err = PM_ERR_NORCPT;
	}
	if (err != PM_OK) {
		errtext[0] = 0;
		err_add("Not sent: ");
		err_add(pm_err_text(err));
		if (bad[0] != 0 && err != PM_ERR_NORCPT) {
			err_add(": ");
			err_add(bad);
		}
		goto done;
	}

	st = (send_state *)pm_palm_new(sizeof *st);
	if (st == NULL) {
		err = PM_ERR_NOMEM;
		errtext[0] = 0;
		err_add("Not sent: ");
		err_add(pm_err_text(err));
		goto done;
	}
	MemSet(st, sizeof *st, 0);
	busy = true;
	reached = false;
	old_status = pm_palm_status;
	pm_palm_status = applog;
	prog_begin("Sending");
	t0 = pm_plat_msec();
	err = mail_send_prepare(&tls, &rnd);
	if (err == PM_OK) {
		nerr = pm_palm_net_open();
		if (nerr != errNone) {
			err = PM_ERR_CONNECT;
		}
	}
	ps = NULL;
	if (err == PM_OK) {
		account_conn_cfg(a, &cfg);
		if (cfg.pair.id[0] != 0) {
			ps = mail_psk_new(&err);
		}
	}
	if (err == PM_OK) {
		pm_conn_init(&st->conn, &cfg, tls, rnd);
		pm_conn_set_psk(&st->conn, ps);
		err = pm_conn_open(&st->conn, a->smtp_host, a->smtp_port, TIMEOUT_MS);
		if (err == PM_OK && st->conn.psk_full) {
			mail_note_dhe();
		}
	}
	MemSet(&cfg, sizeof cfg, 0);   /* the key */
	if (err == PM_OK) {
		fmt_ms(x, st->conn.connect_ms);
		fmt_ms(y, st->conn.ready_ms);
		StrPrintF(s, "Compose: connect %s s, ready %s s later", x, y);
		applog(s);
		pm_imap_io_conn(&io, &st->conn);
		pm_smtp_init(&st->sm, &io);
		st->sm.progress = send_progress;
		reached = true;
		prog_stage("Logging in");
		err = pm_smtp_greeting(&st->sm);
		if (err == PM_OK) {
			err = pm_smtp_login(&st->sm, a->address, a->password);
		}
		if (err == PM_OK) {
			MemSet(&m, sizeof m, 0);
			m.from = a->address;
			m.to = t[F_TO];
			m.cc = t[F_CC][0] != 0 ? t[F_CC] : NULL;
			m.subject = t[F_SUBJ];
			m.body = t[F_BODY];
			m.body_len = StrLen(t[F_BODY]);
			m.tz = zone_minutes();
			m.in_reply_to = irt[0] != 0 ? irt : NULL;
			m.references = refs[0] != 0 ? refs : NULL;
			prog_stage("Sending the message");
			err = pm_smtp_send(&st->sm, &m);
		}
		if (err == PM_OK) {
			pm_smtp_quit(&st->sm);
		}
	}
	t1 = pm_plat_msec();
	if (err == PM_OK) {
		StrPrintF(s, "Compose: sent in %lu ms, %lu body bytes",
			(unsigned long)(t1 - t0), StrLen(t[F_BODY]));
		applog(s);
		StrCopy(s, "Compose: id ");
		StrNCopy(s + StrLen(s), st->sm.msgid, (Int16)(sizeof s - 1 - StrLen(s)));
		s[sizeof s - 1] = 0;
		applog(s);
	} else {
		error_text(err, &st->sm, reached);
		if (err != PM_ERR_CANCEL) {
			prog_fail(errtext);
		}
		StrPrintF(s, "Compose: %s (%ld)", pm_err_text(err), (long)err);
		applog(s);
		if (reached && st->sm.text[0] != 0) {
			StrPrintF(s, "Server: %s%s", st->sm.code[0] != 0 ? "[" : "", st->sm.code);
			if (st->sm.code[0] != 0) {
				StrCopy(s + StrLen(s), "] ");
			}
			StrNCopy(s + StrLen(s), st->sm.text, (Int16)(sizeof s - 1 - StrLen(s)));
			s[sizeof s - 1] = 0;
			applog(s);
		}
	}
	pm_conn_close(&st->conn);
	mail_psk_free(&ps);
	MemSet(st, sizeof *st, 0);   /* the password was in the AUTH line */
	MemPtrFree(st);
	prog_end();
	pm_palm_status = old_status;
	busy = false;

done:
	for (k = 0; k < F_COUNT; k ++) {
		unlock_text(h[k]);
	}
	if (err == PM_OK) {
		draft_delete(draft_idx);
		draft_idx = -1;
		leave("Sent", false);
		return;
	}
	/* Nothing typed is lost: the draft is kept, and the text stays on screen. */
	if ((any_dirty(f) || draft_idx < 0) && save_fields(f) != errNone) {
		err_add(". Storage is full, so no draft was kept: send it before you leave.");
	} else {
		applog("Compose: draft saved");
		err_add(". A draft is kept.");
	}
	mode = M_ERR;
	set_note("Not sent", true);
	draw_panel(f, errtext);
}

/* Keys */

static void
cancel(FormPtr f)
{
	if (!any_text(f)) {
		draft_delete(draft_idx);
		draft_idx = -1;
		leave("", false);
	} else if (!any_dirty(f) && draft_idx >= 0) {
		leave("Draft kept", false);
	} else if (!any_dirty(f)) {
		leave("", false);   /* a reply or forward with nothing typed */
	} else {
		mode = M_ASK;
		set_note("Keep as a draft? Y keeps it, N throws it away, Esc goes on writing", true);
	}
}

static void
ask_key(FormPtr f, WChar c, UInt16 code)
{
	if (c == 'y' || c == 'Y') {
		if (save_fields(f) != errNone) {
			mode = M_EDIT;
			set_note("Storage full, the draft can't be saved. Send it or make room", true);
			return;
		}
		leave("Draft saved", false);
	} else if (c == 'n' || c == 'N') {
		draft_delete(draft_idx);
		draft_idx = -1;
		leave("Not sent, not kept", false);
	} else if (is_escape(c, code)) {
		mode = M_EDIT;
		set_note("", false);
	}
}

static Boolean
is_enter(WChar c, UInt16 code)
{
	return c == chrLineFeed || c == chrCarriageReturn
		|| (c == AS_VIRTUAL_KEY && (code & 0xFF) == ICODE_RETURN);
}

/* Sends the key to field k; chr is what the field should see. */
static void
to_field(FormPtr f, WChar chr, EventPtr e)
{
	FieldPtr fp;

	fp = (FieldPtr)FrmGetObjectPtr(f, FrmGetFocus(f));
	e->data.keyDown.chr = chr;
	e->data.keyDown.modifiers &= (UInt16)~(commandKeyMask | controlKeyMask | optionKeyMask);
	FldHandleEvent(fp, e);
}

static Boolean
form_key(FormPtr f, EventPtr e)
{
	WChar c;
	UInt16 code, mods;
	char s[80];
	Boolean fn;
	int k;

	c = e->data.keyDown.chr;
	code = e->data.keyDown.keyCode;
	mods = e->data.keyDown.modifiers;
	if (c < 0x20 || c >= 0x100 || (mods & ~shiftKeyMask)) {
		StrPrintF(s, "Compose key 0x%lx code 0x%lx mods 0x%lx", (unsigned long)c,
			(unsigned long)code, (unsigned long)mods);
		applog(s);
	}
	if (busy) {
		return true;
	}
	if (mode == M_ERR) {
		if (mods & commandKeyMask) {
			return false;
		}
		mode = M_EDIT;
		note_err = false;
		note[0] = 0;
		draw_form(f);
		return true;
	}
	if (mode == M_ASK) {
		ask_key(f, c, code);
		return true;
	}
	k = focus_field(f);
	if (k < 0) {
		k = F_TO;
		focus_to(f, k);
	}
	/* Ctrl-Enter sends, Ctrl-S saves the draft and goes on. */
	if ((mods & (commandKeyMask | controlKeyMask)) && is_enter(c, code)) {
		do_send(f);
		return true;
	}
	if ((mods & (commandKeyMask | controlKeyMask)) && (c == 's' || c == 'S' || c == 0x13)) {
		if (save_fields(f) != errNone) {
			set_note("Storage full, the draft can't be saved. Send it or make room", true);
		} else {
			applog("Compose: draft saved");
			set_note("Draft saved", false);
		}
		return true;
	}
	if (is_escape(c, code)) {
		cancel(f);
		return true;
	}
	/* Tab arrives as the next field character, Shift-Tab as the previous one. */
	if (c == vchrPrevField || ((c == chrHorizontalTabulation || c == vchrNextField
		|| (c == AS_VIRTUAL_KEY && (code & 0xFF) == ICODE_TAB)) && (mods & shiftKeyMask)))
	{
		focus_to(f, (k + F_COUNT - 1) % F_COUNT);
		return true;
	}
	if (c == chrHorizontalTabulation || c == vchrNextField
		|| (c == AS_VIRTUAL_KEY && (code & 0xFF) == ICODE_TAB))
	{
		focus_to(f, (k + 1) % F_COUNT);
		return true;
	}
	if (is_enter(c, code)) {
		if (k == F_BODY) {
			to_field(f, chrLineFeed, e);
		} else {
			focus_to(f, k + 1);
		}
		return true;
	}
	if (c == AS_VIRTUAL_KEY) {
		fn = (code & ICODE_FUNCTION) != 0;
		switch (code & 0xFF) {
		case ICODE_UP_ARROW:
			if (k != F_BODY) {
				focus_to(f, k - 1);
			} else {
				to_field(f, fn ? vchrPageUp : chrUpArrow, e);
			}
			return true;
		case ICODE_DOWN_ARROW:
			if (k != F_BODY) {
				focus_to(f, k + 1);
			} else {
				to_field(f, fn ? vchrPageDown : chrDownArrow, e);
			}
			return true;
		case ICODE_LEFT_ARROW:
			to_field(f, chrLeftArrow, e);
			return true;
		case ICODE_RIGHT_ARROW:
			to_field(f, chrRightArrow, e);
			return true;
		case ICODE_BACKSPACE:
			to_field(f, chrBackspace, e);
			return true;
		default:
			return true;
		}
	}
	if (c == vchrPageUp || c == vchrPageDown) {
		if (k == F_BODY) {
			to_field(f, c, e);
		}
		return true;
	}
	if (c == chrUpArrow || c == chrDownArrow) {
		if (k != F_BODY) {
			focus_to(f, c == chrUpArrow ? k - 1 : k + 1);
			return true;
		}
	}
	/* Command keys (Home, Find and so on) belong to Palm OS. */
	if (mods & commandKeyMask) {
		return false;
	}
	if (mods & controlKeyMask) {
		return true;
	}
	if (note[0] != 0 && !note_err) {
		set_note("", false);   /* "Draft saved" goes once there's more */
	}
	/* Typing, Backspace, the arrows as characters: the field's own. */
	FldHandleEvent((FieldPtr)FrmGetObjectPtr(f, FrmGetFocus(f)), e);
	return true;
}

/* The form */

static void
open_form(FormPtr f)
{
	RectangleType r;
	FieldPtr fp;
	int k;

	r.topLeft.x = 0;
	r.topLeft.y = 0;
	WinGetDisplayExtent(&r.extent.x, &r.extent.y);
	WinSetWindowBounds(FrmGetWindowHandle(f), &r);
	for (k = 0; k < F_COUNT; k ++) {
		fp = fld(f, k);
		FldSetTextHandle(fp, held[k]);
		held[k] = NULL;
	}
	FldSetMaxChars(fld(f, F_BODY), (UInt16)BODY_MAX);
	mode = M_EDIT;
	draw_form(f);
	if (body_first) {
		fp = fld(f, F_BODY);
		FrmSetFocus(f, FrmGetObjectIndex(f, FldBody));
		FldSetInsertionPoint(fp, 0);
		FldSetScrollPosition(fp, 0);
	} else {
		focus_to(f, F_TO);
	}
}

/* The text goes back to held; a form closed from outside (app exit) keeps a draft. */
static void
close_form(FormPtr f)
{
	FieldPtr fp;
	int k;

	if (!leaving && !busy && any_text(f) && any_dirty(f)) {
		save_fields(f);
	}
	for (k = 0; k < F_COUNT; k ++) {
		fp = fld(f, k);
		held[k] = FldGetTextHandle(fp);
		FldSetTextHandle(fp, NULL);
	}
	if (leaving) {
		free_held();
		is_open = false;
		leaving = false;
		mail_note(leave_note, leave_err);
	}
}

Boolean
compose_form_event(EventPtr e)
{
	FormPtr f;

	f = FrmGetActiveForm();
	switch (e->eType) {
	case frmOpenEvent:
		open_form(f);
		return true;
	case frmUpdateEvent:
		draw_form(f);
		if (mode == M_ERR) {
			draw_panel(f, errtext);
		}
		return true;
	case frmCloseEvent:
		close_form(f);
		return false;
	case keyDownEvent:
		return form_key(f, e);
	default:
		return false;
	}
}

/* Starting */

static void
start(void)
{
	if (draft_idx >= 0) {
		body_first = false;
	}
	note[0] = 0;
	note_err = false;
	mode = M_EDIT;
	leaving = false;
	busy = false;
	is_open = true;
	FrmGotoForm(ComposeForm);
}

void
compose_new(void)
{
	if (is_open) {
		return;
	}
	free_held();
	draft_idx = -1;
	irt[0] = refs[0] = 0;
	what = "New message";
	body_first = false;
	start();
}

Boolean
compose_open(const char *title, const char *to, const char *cc, const char *subj,
	MemHandle body, const char *in_reply_to, const char *references)
{
	if (is_open) {
		if (body != NULL) {
			MemHandleFree(body);
		}
		return true;
	}
	free_held();
	draft_idx = -1;
	held[F_TO] = text_handle(to, StrLen(to));
	held[F_CC] = text_handle(cc, StrLen(cc));
	held[F_SUBJ] = text_handle(subj, StrLen(subj));
	held[F_BODY] = body;
	if ((to[0] != 0 && held[F_TO] == NULL) || (cc[0] != 0 && held[F_CC] == NULL)
		|| (subj[0] != 0 && held[F_SUBJ] == NULL))
	{
		free_held();
		return false;
	}
	StrNCopy(irt, in_reply_to, sizeof irt - 1);
	irt[sizeof irt - 1] = 0;
	StrNCopy(refs, references, sizeof refs - 1);
	refs[sizeof refs - 1] = 0;
	what = title;
	body_first = to[0] != 0;
	start();
	return true;
}

void
compose_draft(void)
{
	if (is_open) {
		return;
	}
	free_held();
	irt[0] = refs[0] = 0;
	if (!draft_load()) {
		mail_note(draft_nomem ? "Not enough memory to open the draft" : "No drafts",
			draft_nomem);
		return;
	}
	start();
}

Boolean
compose_active(void)
{
	return is_open;
}

void
compose_stop(void)
{
	free_held();
	is_open = false;
}
