/* First run and settings, see setup.h. */
#include <PalmOS.h>
#include "pMailRsc.h"
#include "layout.h"
#include "plat_palm.h"
#include "setup.h"
#include "account.h"
#include "applog.h"
#include "mailview.h"
#include "progress.h"
#include "lock.h"
#include "px.h"
#include "pm_err.h"

#define ROW_TOP   16
#define ROW_H     13
#define FIELD_X   (LAY_WIDE ? 110 : 80)        /* the account form's fields start here */
#define NOTE_X    (LAY_WIDE ? 110 : 4)         /* the note under them */
#define NOTE_W    (LAY_WIDE ? 320 : LAY_W - 8)
#define HEAD_X    (LAY_WIDE ? 300 : 72)        /* notes on the title row start here */
#define SRV_NOTE_X (LAY_WIDE ? 74 : 4)         /* the port note on the servers form */
#define SRV_NOTE_Y 59                         /* under its fields on the Dana */

#define GMAIL_IMAP "imap.gmail.com"

#define AS_VIRTUAL_KEY    0x2000
#define ICODE_DOWN_ARROW  0x0D
#define ICODE_UP_ARROW    0x4B
#define ICODE_LEFT_ARROW  0x49
#define ICODE_RIGHT_ARROW 0x4A
#define ICODE_RETURN      0x40
#define ICODE_ESC         0x48
#define ICODE_TAB         0x06
#define ICODE_BACKSPACE   0x03

enum { S_NONE, S_CHAR, S_UP, S_DOWN, S_LEFT, S_RIGHT, S_ENTER, S_ESC, S_TAB,
	S_BTAB, S_BKSP };

/* Items on the account and servers forms, in keyboard order. */
enum { I_SVC, I_ADDR, I_PASS, I_AIMAP, I_AIPORT, I_ASMTP, I_ASPORT, I_VIA, I_PID,
	I_PKEY, I_FS, I_BODY, I_CACHE, I_CLEAR, I_SAVE, I_CANCEL, I_MORE, I_DELETE,
	I_IMAP, I_IPORT, I_SMTP, I_SPORT, I_HELP, I_HPORT, I_DONE, I_COUNT };
enum { T_FIELD, T_POP, T_PUSH, T_BUTTON };

typedef struct {
	UInt16 obj;          /* the first push button of a group */
	const char *label;   /* drawn right-aligned before it, NULL for buttons */
	UInt8 type;
} item_def;

static const item_def items[I_COUNT] = {
	{ TrgSvc, "Mail service", T_POP },
	{ FldAddr, "Address", T_FIELD },
	{ FldPass, "Password", T_FIELD },
	{ FldAImapHost, "IMAP host", T_FIELD },
	{ FldAImapPort, "Port", T_FIELD },
	{ FldASmtpHost, "SMTP host", T_FIELD },
	{ FldASmtpPort, "Port", T_FIELD },
	{ TrgVia, "TLS", T_POP },
	{ FldPid, "Pairing identity", T_FIELD },
	{ FldPkey, "Key", T_FIELD },
	{ TrgFs, "Forward secrecy", T_POP },
	{ PbBody0, "Body size", T_PUSH },
	{ PbCache0, "Cache size", T_PUSH },
	{ BtnClear, NULL, T_BUTTON },
	{ BtnSave, NULL, T_BUTTON },
	{ BtnCancel, NULL, T_BUTTON },
	{ BtnServers, NULL, T_BUTTON },
	{ BtnDelete, NULL, T_BUTTON },
	{ FldImapHost, "IMAP host", T_FIELD },
	{ FldImapPort, "Port", T_FIELD },
	{ FldSmtpHost, "SMTP host", T_FIELD },
	{ FldSmtpPort, "Port", T_FIELD },
	{ FldHelpHost, "Pollen host", T_FIELD },
	{ FldHelpPort, "Port", T_FIELD },
	{ BtnSrvDone, NULL, T_BUTTON },
};

static const char *const svc_names[] = { "Gmail", "Other" };
static const char *const via_names[] = { "Pollen", "On the device" };
static const UInt16 body_kb[] = { 2, 4, 8, 16 };
static const char *const cache_names[] = { "100 KB", "300 KB", "1 MB" };
static const UInt16 cache_kb[] = { 100, 300, 1024 };
static const char *const fs_names[] = { "Off", "Every connection", "Daily", "Weekly" };

#define PKEY_MAX  40       /* the key as typed, with spaces or dashes */
#define KEPT      "********"   /* a password or key left as it is */

typedef struct {
	pm_account a;       /* what's being edited; the password is blank to keep the old one */
	pm_account orig;    /* the record as it was, when editing */
	char iport[8], sport[8], hport[8];
	char pkey[PKEY_MAX + 1];   /* a new pairing key as typed, "" to keep the old one */
	UInt8 svc_ch, via_ch, body_ch, cache_ch, fs_ch;   /* svc_ch 0 Gmail, 1 other */
	UInt8 note_row;     /* the note's row on the account form */
	UInt8 vis[I_COUNT];
	UInt8 nvis, focus;
	UInt8 want;         /* the item to focus when the account form opens */
	Boolean first_run;  /* no accounts yet: finishing starts mail */
	Boolean editing;    /* an existing account, index idx */
	Boolean changed;
	Boolean kept_pass, kept_pkey;   /* the field shows KEPT */
	Boolean relist;     /* locked while editing: back to the list once unlocked */
	UInt16 idx, n, sel, shown;
	UInt32 cache_used;
	char head[48];      /* a note on the title row */
	char msg[100], server[PM_IMAP_TEXT];
} setup_state;

static setup_state *st;

/* Mail starts again once the main form is back (setup_resume). */
static Boolean resume;
static UInt16 resume_first;

/* Free heap before setup's forms and the least seen with one open. */
static UInt32 heap_before, heap_least;
static UInt32 heap_form[4];     /* free heap with each form open: list, intro, account, servers */

static void
heap_mark(Boolean form)
{
	UInt32 freeb, maxb;
	UInt16 i;

	MemHeapFreeBytes(0, &freeb, &maxb);
	if (freeb < heap_least) {
		heap_least = freeb;
	}
	if (!form) {
		return;
	}
	i = (UInt16)((FrmGetActiveFormID() - ListForm) / 10);
	if (i == 5) {
		i = 3;
	}
	if (i < 4) {
		heap_form[i] = freeb;
	}
}

/* Form helpers */

static void *
obj(FormPtr f, UInt16 id)
{
	return FrmGetObjectPtr(f, FrmGetObjectIndex(f, id));
}

static void
obj_bounds(FormPtr f, UInt16 id, RectangleType *r)
{
	FrmGetObjectBounds(f, FrmGetObjectIndex(f, id), r);
}

/* Is object id on form f? The OS 5 forms keep some on the Details form. */
static Boolean
has(FormPtr f, UInt16 id)
{
	return FrmGetObjectIndex(f, id) != frmInvalidObjectId;
}

static void
show(FormPtr f, UInt16 id, Boolean on)
{
	if (on) {
		FrmShowObject(f, FrmGetObjectIndex(f, id));
	} else {
		FrmHideObject(f, FrmGetObjectIndex(f, id));
	}
}

/* Gives field id a copy of s; the form frees it on close. */
static void
fld_set(FormPtr f, UInt16 id, const char *s)
{
	FieldPtr fp;
	MemHandle h, old;
	UInt16 n;

	fp = (FieldPtr)obj(f, id);
	n = (UInt16)StrLen(s);
	/* Room for a whole key up front, so typing never moves the chunk and
	   leaves an unwiped copy of the pairing key behind. */
	h = MemHandleNew(n + 1 < PKEY_MAX + 1 ? PKEY_MAX + 1 : n + 1);
	if (h == NULL) {
		return;
	}
	MemMove(MemHandleLock(h), s, n + 1);
	MemHandleUnlock(h);
	old = FldGetTextHandle(fp);
	FldSetTextHandle(fp, h);
	if (old != NULL) {
		MemHandleFree(old);
	}
}

static void
fld_get(FormPtr f, UInt16 id, char *s, UInt16 max)
{
	char *p;

	p = FldGetTextPtr((FieldPtr)obj(f, id));
	s[0] = 0;
	if (p != NULL) {
		StrNCopy(s, p, (Int16)max);
		s[max] = 0;
	}
}

/* Zeroes a field's text before the form frees it. */
static void
fld_wipe(FormPtr f, UInt16 id)
{
	MemHandle h;

	h = FldGetTextHandle((FieldPtr)obj(f, id));
	if (h != NULL) {
		MemSet(MemHandleLock(h), MemHandleSize(h), 0);
		MemHandleUnlock(h);
	}
}

static void
fill_screen(FormPtr f)
{
	lay_fill(f);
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

/* s word-wrapped from y between x and x + w; returns the y below it. */
static Coord
draw_wrap(const char *s, Coord x, Coord y, Coord w)
{
	Int16 n;

	FntSetFont(stdFont);
	while (*s != 0) {
		n = FntWordWrap(s, (UInt16)w);
		if (n <= 0) {
			break;
		}
		WinDrawChars(s, n, x, y);
		s += n;
		while (*s == ' ' || *s == '\n') {
			s ++;
		}
		y = (Coord)(y + 11);
	}
	return y;
}

/*
 * s word-wrapped from y between x and x + w in at most max lines, the
 * last cut to fit.
 */
static void
draw_lines(const char *s, Coord x, Coord y, Coord w, int max)
{
	Int16 n;

	FntSetFont(stdFont);
	for (; *s != 0 && max > 0; max --) {
		if (max == 1) {
			WinDrawTruncChars(s, (Int16)StrLen(s), x, y, w);
			break;
		}
		n = FntWordWrap(s, (UInt16)w);
		if (n <= 0) {
			break;
		}
		WinDrawChars(s, n, x, y);
		s += n;
		while (*s == ' ' || *s == '\n') {
			s ++;
		}
		y = (Coord)(y + 11);
	}
}

/* The note on the right of the title row: what the last action did or what's missing. */
static void
draw_head_note(void)
{
	Int16 len, w;

	erase(HEAD_X, 0, LAY_W - HEAD_X, 13);   /* down to the title line */
	if (st == NULL || st->head[0] == 0) {
		return;
	}
	FntSetFont(boldFont);
	len = (Int16)StrLen(st->head);
	w = FntCharsWidth(st->head, len);
	if (w > LAY_W - 4 - HEAD_X) {
		WinDrawTruncChars(st->head, len, HEAD_X, 0, LAY_W - 4 - HEAD_X);
	} else {
		WinDrawChars(st->head, len, (Coord)(LAY_W - 4 - w), 0);
	}
}

static void
set_head(const char *s)
{
	StrNCopy(st->head, s, (Int16)(sizeof st->head - 1));
	st->head[sizeof st->head - 1] = 0;
	draw_head_note();
}

/*
 * An item's label: Gmail calls its password an app password. On a 160 wide
 * screen the servers and ports share a row, so their labels are shorter.
 */
static const char *
item_label(int it)
{
	if (it == I_PASS && st->svc_ch == 0) {
		return "App password";
	}
	if (!LAY_WIDE) {
		switch (it) {
		case I_AIMAP: case I_IMAP: return "IMAP";
		case I_ASMTP: case I_SMTP: return "SMTP";
		case I_HELP: return "Pollen";
		case I_AIPORT: case I_ASPORT: case I_IPORT: case I_SPORT: case I_HPORT: return "";
		case I_PID: return "Pairing ID";
		case I_FS: return "Fwd secrecy";
		default: break;
		}
	}
	return items[it].label;
}

/* The left edge of an item's label, or its own left edge without one. */
static Coord
label_x(FormPtr f, int it, RectangleType *r)
{
	char s[24];

	obj_bounds(f, items[it].obj, r);
	if (items[it].label == NULL) {
		return r->topLeft.x;
	}
	StrPrintF(s, "%s:", item_label(it));
	FntSetFont(boldFont);
	return (Coord)(r->topLeft.x - 4 - FntCharsWidth(s, (Int16)StrLen(s)));
}

static void
draw_label(FormPtr f, int it)
{
	RectangleType r;
	char s[24];
	Coord x;

	if (items[it].label == NULL) {
		return;
	}
	x = label_x(f, it, &r);
	StrPrintF(s, "%s:", item_label(it));
	FntSetFont(boldFont);
	WinDrawChars(s, (Int16)StrLen(s), x, r.topLeft.y);
}

/* The keyboard focus: a mark before the label, or a bold frame round a button. */
static void
draw_mark(FormPtr f, int i, Boolean on)
{
	RectangleType r;
	Coord x, y;
	int it, k;

	if (i < 0 || i >= st->nvis) {
		return;
	}
	it = st->vis[i];
	if (items[it].type == T_BUTTON) {
		obj_bounds(f, items[it].obj, &r);
		if (on) {
			WinDrawRectangleFrame(boldRoundFrame, &r);
		} else {
			WinEraseRectangleFrame(boldRoundFrame, &r);
			CtlDrawControl((ControlType *)obj(f, items[it].obj));
		}
		return;
	}
	x = (Coord)(label_x(f, it, &r) - 7);
	y = r.topLeft.y;
	erase(x, y, 5, 11);
	if (on) {
		for (k = 0; k < 4; k ++) {
			WinDrawLine((Coord)(x + k), (Coord)(y + 2 + k), (Coord)(x + k), (Coord)(y + 8 - k));
		}
	}
}

static int
index_of(int it)
{
	int i;

	for (i = 0; i < st->nvis; i ++) {
		if (st->vis[i] == it) {
			return i;
		}
	}
	return 0;
}

/* The visible item for an object ID, or -1. */
static int
item_of(UInt16 id)
{
	int i, it;

	if (id >= PbBody0 && id <= PbBody3) {
		id = PbBody0;
	} else if (id >= PbCache0 && id <= PbCache2) {
		id = PbCache0;
	}
	for (i = 0; i < st->nvis; i ++) {
		it = st->vis[i];
		if (items[it].obj == id) {
			return i;
		}
	}
	return -1;
}

static void
set_focus(FormPtr f, int i)
{
	FieldPtr fp;
	int it;

	if (i < 0 || i >= st->nvis) {
		return;
	}
	draw_mark(f, st->focus, false);
	st->focus = (UInt8)i;
	it = st->vis[i];
	if (items[it].type == T_FIELD) {
		FrmSetFocus(f, FrmGetObjectIndex(f, items[it].obj));
		fp = (FieldPtr)obj(f, items[it].obj);
		FldSetInsertionPoint(fp, FldGetTextLength(fp));
	} else {
		FrmSetFocus(f, noFocus);
	}
	draw_mark(f, i, true);
}

/* Keys */

static int
map_key(EventPtr e, char *ch)
{
	WChar c;
	UInt16 code;

	/* The 5-way navigator on OS 5: centre is Enter. */
	switch (lay_nav(e)) {
	case NAV_UP: return S_UP;
	case NAV_DOWN: return S_DOWN;
	case NAV_LEFT: return S_LEFT;
	case NAV_RIGHT: return S_RIGHT;
	case NAV_SELECT: return S_ENTER;
	case NAV_OTHER: return S_NONE;
	default: break;
	}
	c = e->data.keyDown.chr;
	code = e->data.keyDown.keyCode;
	if (c == AS_VIRTUAL_KEY) {
		switch (code & 0xFF) {
		case ICODE_UP_ARROW: return S_UP;
		case ICODE_DOWN_ARROW: return S_DOWN;
		case ICODE_LEFT_ARROW: return S_LEFT;
		case ICODE_RIGHT_ARROW: return S_RIGHT;
		case ICODE_RETURN: return S_ENTER;
		case ICODE_ESC: return S_ESC;
		case ICODE_BACKSPACE: return S_BKSP;
		case ICODE_TAB:
			return (e->data.keyDown.modifiers & shiftKeyMask) ? S_BTAB : S_TAB;
		default: return S_NONE;
		}
	}
	switch (c) {
	case chrUpArrow:
	case vchrPrevField:
		return S_UP;
	case chrDownArrow:
	case vchrNextField:
		return S_DOWN;
	case chrLeftArrow:
		return S_LEFT;
	case chrRightArrow:
		return S_RIGHT;
	case chrLineFeed:
	case chrCarriageReturn:
		return S_ENTER;
	case chrEscape:
		return S_ESC;
	case chrBackspace:
		return S_BKSP;
	case chrHorizontalTabulation:
		return (e->data.keyDown.modifiers & shiftKeyMask) ? S_BTAB : S_TAB;
	default:
		break;
	}
	if (c >= 0x20 && c < 0x7F) {
		*ch = (char)c;
		return S_CHAR;
	}
	return S_NONE;
}

/* Choices */

static int
choice_count(int it)
{
	if (it == I_SVC) {
		return 2;
	}
	/* TLS on the device only in the OS 5 build; Pollen only on 68k. */
	if (it == I_VIA) {
		return px_arm() ? 2 : 1;
	}
	return it == I_BODY || it == I_FS ? 4 : 3;
}

static UInt8 *
choice_val(int it)
{
	return it == I_SVC ? &st->svc_ch : it == I_VIA ? &st->via_ch : it == I_BODY ? &st->body_ch
		: it == I_FS ? &st->fs_ch : &st->cache_ch;
}

static void
fmt_kb(char *s, UInt32 bytes)
{
	StrPrintF(s, "%lu KB", (unsigned long)((bytes + 1023) / 1024));
}

/* Is port a STARTTLS one (143, 587), which pMail can't use? */
static Boolean
starttls_port(FormPtr f, UInt16 id)
{
	char s[8];

	fld_get(f, id, s, 5);
	return StrCompare(s, "143") == 0 || StrCompare(s, "587") == 0;
}

#define PORT_NOTE  "pMail needs TLS ports, usually 993 and 465."

/* The one-clause note under the pairing: a warning or what a choice costs. */
static const char *
note_text(FormPtr f)
{
	char id[4];

	fld_get(f, FldPid, id, 1);
	if (starttls_port(f, FldAImapPort) || starttls_port(f, FldASmtpPort)) {
		return PORT_NOTE;
	}
	return st->via_ch != 0 ? "For devices faster than the Dana."
		: id[0] == 0
		? (st->svc_ch == 0
			? "The IR link isn't encrypted and your app password passes through Pollen."
			: "The IR link isn't encrypted and your password passes through Pollen.")
		: st->fs_ch == PM_FS_OFF
		? "A stolen pairing key could decrypt IR traffic recorded before."
		: "Each full handshake takes about 8 s.";
}

static Coord
row_y(int r)
{
	return (Coord)(ROW_TOP + r * ROW_H);
}

/* Lines of note that fit from y down to the buttons along the bottom (one on the Dana). */
static int
note_room(FormPtr f, Coord y)
{
	RectangleType r;
	int n;

	if (LAY_WIDE) {
		return 1;
	}
	obj_bounds(f, FrmGetFormId(f) == AccountForm ? BtnSave : BtnSrvDone, &r);
	n = (r.topLeft.y - 2 - y) / 11;
	return n < 1 ? 1 : n;
}

static void
draw_note(FormPtr f)
{
	const char *s;
	Coord y;
	int n;

	/* Under Forward secrecy, or under TLS when the pairing rows are hidden. */
	if (!has(f, FldAddr)) {
		return;
	}
	y = (Coord)(row_y(st->note_row) + 2);
	n = note_room(f, y);
	erase(NOTE_X, y, NOTE_W, (Coord)(11 * n));
	s = note_text(f);
	draw_lines(s, NOTE_X, y, NOTE_W, n);
}

/* The cache use, on the row above Clear cache. */
static void
draw_readout(void)
{
	FormPtr f;
	RectangleType r;
	char s[40], u[16];

	f = FrmGetActiveForm();
	if (f == NULL || !has(f, BtnClear)) {
		return;
	}
	obj_bounds(f, BtnClear, &r);
	r.topLeft.y = (Coord)(r.topLeft.y - ROW_H);
	erase(r.topLeft.x, r.topLeft.y, LAY_W - r.topLeft.x, 11);
	if (!st->editing) {
		return;
	}
	fmt_kb(u, st->cache_used);
	StrPrintF(s, "%s of %s used", u, cache_names[st->cache_ch]);
	FntSetFont(stdFont);
	WinDrawTruncChars(s, (Int16)StrLen(s), r.topLeft.x, r.topLeft.y, LAY_W - r.topLeft.x - 2);
}

/* Cache */

static void
cache_stat(const pm_account *a, UInt32 *used)
{
	char name[32];

	*used = 0;
	account_cache_name(a->address, name);
	if (DmFindDatabase(0, name) != 0) {
		px_cache_op(name, PM_ENG_CACHE_USAGE, 0, 0, used, NULL);
	}
}

/* Applies a new cache size to what's kept. False if there was no memory for it. */
static Boolean
cache_resize(const pm_account *a)
{
	char name[32];

	account_cache_name(a->address, name);
	return DmFindDatabase(0, name) == 0
		|| px_cache_op(name, PM_ENG_CACHE_BUDGET, account_cache_budget(a),
			account_body_cap(a), NULL, NULL) != PM_ERR_NOMEM;
}

/* False if there was no memory for it. */
static Boolean
cache_clear(const pm_account *a)
{
	char name[32];

	account_cache_name(a->address, name);
	return DmFindDatabase(0, name) == 0
		|| px_cache_op(name, PM_ENG_CACHE_CLEAR, account_cache_budget(a),
			account_body_cap(a), NULL, NULL) != PM_ERR_NOMEM;
}


/* Ports shown as numbers, the usual one when it's 0. */
static void
port_text(char *s, UInt16 port, UInt16 dflt)
{
	StrPrintF(s, "%lu", (unsigned long)(port != 0 ? port : dflt));
}

static UInt16
port_val(const char *s)
{
	UInt32 v;

	v = 0;
	while (*s != 0) {
		v = v * 10 + (UInt32)(*s - '0');
		s ++;
	}
	return v > 65535UL ? 0 : (UInt16)v;
}

/* The working account with the settings and the password filled in. */
static void
gather(pm_account *a)
{
	*a = st->a;
	if (a->password[0] == 0 && st->editing) {
		StrCopy(a->password, st->orig.password);
	}
	a->via = st->via_ch == 1 ? PM_VIA_DIRECT : PM_VIA_HELPER;
	a->body_kb = body_kb[st->body_ch];
	a->cache_kb = cache_kb[st->cache_ch];
	a->imap_port = port_val(st->iport);
	if (a->imap_port == 0) {
		a->imap_port = ACCOUNT_IMAP_PORT;
	}
	a->smtp_port = port_val(st->sport);
	if (a->smtp_port == 0) {
		a->smtp_port = ACCOUNT_SMTP_PORT;
	}
	/* The usual Pollen host and port are kept as "" and 0. */
	if (StrCompare(a->helper_host, PM_HELPER_HOST) == 0) {
		a->helper_host[0] = 0;
	}
	a->helper_port = port_val(st->hport);
	if (a->helper_port == PM_HELPER_PORT) {
		a->helper_port = 0;
	}
	a->fs = st->fs_ch;
	if (a->pair_id[0] == 0) {
		MemSet(a->pair_key, sizeof a->pair_key, 0);
	} else if (st->pkey[0] != 0) {
		pm_b32_key(st->pkey, StrLen(st->pkey), a->pair_key);
	}
	if (StrCompare(a->pair_id, st->orig.pair_id) != 0
		|| MemCmp(a->pair_key, st->orig.pair_key, sizeof a->pair_key) != 0)
	{
		/* A new pairing starts with a full handshake. */
		a->last_dhe = 0;
	}
}

/* The pairing differs from the record's (tickets for the old one go). */
static Boolean
pair_changed(const pm_account *a)
{
	return StrCompare(a->pair_id, st->orig.pair_id) != 0
		|| MemCmp(a->pair_key, st->orig.pair_key, sizeof a->pair_key) != 0;
}

static Boolean
same_conn(const pm_account *a, const pm_account *b)
{
	return StrCompare(a->address, b->address) == 0
		&& StrCompare(a->password, b->password) == 0
		&& a->via == b->via && a->imap_port == b->imap_port
		&& a->helper_port == b->helper_port
		&& StrCompare(a->imap_host, b->imap_host) == 0
		&& StrCompare(a->helper_host, b->helper_host) == 0
		&& (a->via == PM_VIA_DIRECT || (StrCompare(a->pair_id, b->pair_id) == 0
		&& MemCmp(a->pair_key, b->pair_key, sizeof a->pair_key) == 0));
}

/* The account form */

/* Is host Gmail's IMAP server (or the default, "")? */
static Boolean
is_gmail(const char *host)
{
	return host[0] == 0 || StrCaselessCompare(host, GMAIL_IMAP) == 0
		|| StrCaselessCompare(host, "imap.googlemail.com") == 0;
}

/*
 * Its items: the servers only for Other, the pairing only for Pollen, the
 * cache and Delete only when editing.
 */
static void
acct_items(FormPtr f)
{
	int n;

	n = 0;
	st->vis[n ++] = I_SVC;
	st->vis[n ++] = I_ADDR;
	st->vis[n ++] = I_PASS;
	if (st->svc_ch == 1) {
		st->vis[n ++] = I_AIMAP;
		st->vis[n ++] = I_AIPORT;
		st->vis[n ++] = I_ASMTP;
		st->vis[n ++] = I_ASPORT;
	}
	st->vis[n ++] = I_VIA;
	if (st->via_ch == 0) {
		st->vis[n ++] = I_PID;
		st->vis[n ++] = I_PKEY;
		if (has(f, TrgFs)) {
			st->vis[n ++] = I_FS;
		}
	}
	if (st->editing && has(f, PbBody0)) {
		st->vis[n ++] = I_BODY;
		st->vis[n ++] = I_CACHE;
		st->vis[n ++] = I_CLEAR;
	}
	st->vis[n ++] = I_SAVE;
	st->vis[n ++] = I_CANCEL;
	st->vis[n ++] = I_MORE;
	if (st->editing) {
		st->vis[n ++] = I_DELETE;
	}
	st->nvis = (UInt8)n;
}

/* Moves object id to x on row r. */
static void
place(FormPtr f, UInt16 id, Coord x, int r)
{
	FrmSetObjectPosition(f, FrmGetObjectIndex(f, id), x, row_y(r));
}

/* Moves object id to row r where it is across. */
static void
place_row(FormPtr f, UInt16 id, int r)
{
	RectangleType b;

	obj_bounds(f, id, &b);
	place(f, id, b.topLeft.x, r);
}

/*
 * Forward secrecy, body size, cache size and Clear cache shown or hidden
 * wherever they are, and with move put in rows from r (the OS 5 Details
 * form). Gives the row after them.
 */
static int
place_more(FormPtr f, int r, Boolean move)
{
	UInt16 id;
	Boolean pollen, edit;

	pollen = st->via_ch == 0;
	edit = st->editing && has(f, PbBody0);
	if (has(f, TrgFs)) {
		if (pollen && move) {
			place_row(f, TrgFs, r);
			place_row(f, LstFs, r);
			r ++;
		}
		show(f, TrgFs, pollen);
	}
	if (has(f, PbBody0)) {
		if (edit && move) {
			for (id = PbBody0; id <= PbBody3; id ++) {
				place_row(f, id, r);
			}
			for (id = PbCache0; id <= PbCache2; id ++) {
				place_row(f, id, r + 1);
			}
			place_row(f, BtnClear, r + 3);   /* the readout on the row above it */
			r += 4;
		}
		for (id = PbBody0; id <= PbCache2; id ++) {
			show(f, id, edit);
		}
		show(f, BtnClear, edit);
	}
	return r;
}

static void
acct_layout(FormPtr f)
{
	Boolean pollen, other;
	UInt16 id;
	int r, k;

	acct_items(f);
	pollen = st->via_ch == 0;
	other = st->svc_ch == 1;
	/* TLS and the pairing go below the servers when they're shown. */
	r = other ? 5 : 3;
	place(f, TrgVia, FIELD_X, r);
	place(f, LstVia, FIELD_X, r);
	place(f, FldPid, FIELD_X, r + 1);
	if (LAY_WIDE) {
		place(f, FldPkey, 244, r + 1);
		k = r + 2;
	} else {
		place(f, FldPkey, FIELD_X, r + 2);
		k = r + 3;
	}
	if (has(f, TrgFs)) {
		place(f, TrgFs, FIELD_X, k);
		place(f, LstFs, FIELD_X, k);
	}
	st->note_row = (UInt8)(pollen ? (has(f, TrgFs) ? k + 1 : k) : r + 1);
	for (id = FldAImapHost; id <= FldASmtpPort; id ++) {
		show(f, id, other);
	}
	show(f, FldPid, pollen);
	show(f, FldPkey, pollen);
	place_more(f, 0, false);
	show(f, BtnDelete, st->editing);
}

static void
pop_set(FormPtr f, UInt16 trg, UInt16 lst, const char *const *names, int n, int sel)
{
	ListPtr lp;

	lp = (ListPtr)obj(f, lst);
	LstSetListChoices(lp, (Char **)names, (Int16)n);
	LstSetHeight(lp, (Int16)n);
	LstSetSelection(lp, (Int16)sel);
	CtlSetLabel((ControlType *)obj(f, trg), names[sel]);
}

/* What a kept password or key shows, or the password as stars. */
static void
pass_show(FormPtr f)
{
	char s[PM_IMAP_USER_MAX + 1];
	UInt16 n;

	n = (UInt16)StrLen(st->a.password);
	/* After Start again on the lock form an account has no password to keep. */
	st->kept_pass = n == 0 && st->editing && st->orig.password[0] != 0;
	if (st->kept_pass) {
		StrCopy(s, KEPT);
	} else {
		MemSet(s, n, '*');
		s[n] = 0;
	}
	fld_set(f, FldPass, s);
}

/* Forward secrecy, body size and cache size on the form that has them. */
static void
more_fill(FormPtr f)
{
	if (has(f, TrgFs)) {
		pop_set(f, TrgFs, LstFs, fs_names, 4, st->fs_ch);
	}
	if (has(f, PbBody0)) {
		FrmSetControlGroupSelection(f, GrpBody, (UInt16)(PbBody0 + st->body_ch));
		FrmSetControlGroupSelection(f, GrpCache, (UInt16)(PbCache0 + st->cache_ch));
	}
}

static void
acct_fill(FormPtr f)
{
	FrmSetTitle(f, st->editing ? "Edit account" : "New account");
	pop_set(f, TrgSvc, LstSvc, svc_names, 2, st->svc_ch);
	fld_set(f, FldAImapHost, st->a.imap_host);
	fld_set(f, FldAImapPort, st->iport);
	fld_set(f, FldASmtpHost, st->a.smtp_host);
	fld_set(f, FldASmtpPort, st->sport);
	fld_set(f, FldAddr, st->a.address);
	pass_show(f);
	fld_set(f, FldPid, st->a.pair_id);
	st->kept_pkey = st->pkey[0] == 0 && st->editing && account_ready(&st->orig)
		&& st->orig.pair_id[0] != 0 && StrCompare(st->a.pair_id, st->orig.pair_id) == 0;
	fld_set(f, FldPkey, st->kept_pkey ? KEPT : st->pkey);
	pop_set(f, TrgVia, LstVia, via_names, choice_count(I_VIA), st->via_ch);
	more_fill(f);
	CtlSetLabel((ControlType *)obj(f, BtnSave), st->editing ? "Save" : "Log in");
}

/* The fields back into st. The password is kept there as it's typed. */
static void
acct_store(FormPtr f)
{
	fld_get(f, FldAddr, st->a.address, PM_IMAP_USER_MAX);
	fld_get(f, FldAImapHost, st->a.imap_host, PM_TLS_HOST_MAX - 1);
	fld_get(f, FldAImapPort, st->iport, 5);
	fld_get(f, FldASmtpHost, st->a.smtp_host, PM_TLS_HOST_MAX - 1);
	fld_get(f, FldASmtpPort, st->sport, 5);
	fld_get(f, FldPid, st->a.pair_id, PM_PAIR_ID_MAX);
	if (st->kept_pkey) {
		st->pkey[0] = 0;
	} else {
		fld_get(f, FldPkey, st->pkey, PKEY_MAX);
	}
}

static void
acct_draw(FormPtr f)
{
	int i;

	WinEraseWindow();
	FrmDrawForm(f);
	for (i = 0; i < st->nvis; i ++) {
		draw_label(f, st->vis[i]);
	}
	draw_note(f);
	draw_readout();
	draw_head_note();
	draw_mark(f, st->focus, true);
}

/* The servers form */

static void
srv_fill(FormPtr f)
{
	static const UInt8 ids[] = { I_IMAP, I_IPORT, I_SMTP, I_SPORT, I_HELP, I_HPORT };
	int n;

	MemMove(st->vis, ids, sizeof ids);
	n = sizeof ids;
	/* On OS 5 the Details form also has forward secrecy and the cache sizes. */
	if (has(f, TrgFs) && st->via_ch == 0) {
		st->vis[n ++] = I_FS;
	}
	if (has(f, PbBody0) && st->editing) {
		st->vis[n ++] = I_BODY;
		st->vis[n ++] = I_CACHE;
		st->vis[n ++] = I_CLEAR;
	}
	st->vis[n ++] = I_DONE;
	st->nvis = (UInt8)n;
	st->note_row = (UInt8)place_more(f, 3, true);
	more_fill(f);
	fld_set(f, FldImapHost, st->a.imap_host);
	fld_set(f, FldImapPort, st->iport);
	fld_set(f, FldSmtpHost, st->a.smtp_host);
	fld_set(f, FldSmtpPort, st->sport);
	fld_set(f, FldHelpHost, st->a.helper_host[0] != 0 ? st->a.helper_host : PM_HELPER_HOST);
	fld_set(f, FldHelpPort, st->hport);
}

static void
srv_store(FormPtr f)
{
	fld_get(f, FldImapHost, st->a.imap_host, PM_TLS_HOST_MAX - 1);
	fld_get(f, FldImapPort, st->iport, 5);
	fld_get(f, FldSmtpHost, st->a.smtp_host, PM_TLS_HOST_MAX - 1);
	fld_get(f, FldSmtpPort, st->sport, 5);
	fld_get(f, FldHelpHost, st->a.helper_host, PM_TLS_HOST_MAX - 1);
	fld_get(f, FldHelpPort, st->hport, 5);
}

/* The servers form's note, only for a STARTTLS port. */
static void
srv_note(FormPtr f)
{
	Coord y;
	int n;

	y = LAY_WIDE ? SRV_NOTE_Y : (Coord)(row_y(st->note_row) + 2);
	n = note_room(f, y);
	erase(SRV_NOTE_X, y, NOTE_W, (Coord)(11 * n));
	if (starttls_port(f, FldImapPort) || starttls_port(f, FldSmtpPort)) {
		if (LAY_WIDE) {
			FntSetFont(stdFont);
			WinDrawChars(PORT_NOTE, (Int16)StrLen(PORT_NOTE), SRV_NOTE_X, SRV_NOTE_Y);
		} else {
			draw_lines(PORT_NOTE, SRV_NOTE_X, y, NOTE_W, n);
		}
	}
}

static void
srv_draw(FormPtr f)
{
	int i;

	WinEraseWindow();
	FrmDrawForm(f);
	for (i = 0; i < st->nvis; i ++) {
		draw_label(f, st->vis[i]);
	}
	srv_note(f);
	draw_readout();
	draw_head_note();
	draw_mark(f, st->focus, true);
}

/* Dialogs */

static UInt16 dlg_ok, dlg_cancel;

static void
hit(UInt16 id)
{
	CtlHitControl((ControlType *)obj(FrmGetActiveForm(), id));
}

static int map_key(EventPtr e, char *ch);

/* Enter presses the dialog's first button, Escape its last. */
static Boolean
dialog_event(EventPtr e)
{
	char ch;
	int k;

	if (e->eType != keyDownEvent) {
		return false;
	}
	k = map_key(e, &ch);
	if (k == S_ENTER) {
		hit(dlg_ok);
	} else if (k == S_ESC) {
		hit(dlg_cancel);
	} else if (k == S_NONE && (e->data.keyDown.modifiers & commandKeyMask)) {
		return false;
	}
	return true;
}

/* A modal form with text in its field; returns the button pressed. */
static UInt16
dialog(UInt16 form, UInt16 fld, char *text, UInt16 ok, UInt16 cancel)
{
	FormPtr back, d;
	FieldPtr fp;
	UInt16 b;

	back = FrmGetActiveForm();
	d = FrmInitForm(form);
	fp = (FieldPtr)obj(d, fld);
	FldSetTextPtr(fp, text);
	FldRecalculateField(fp, false);
	dlg_ok = ok;
	dlg_cancel = cancel;
	FrmSetEventHandler(d, dialog_event);
	heap_mark(false);   /* the parent is still active, so only the low mark */
	lay_dialog(d);
	b = FrmDoDialog(d);
	FldSetTextPtr(fp, NULL);
	FrmEraseForm(d);
	FrmDeleteForm(d);
	FrmSetActiveForm(back);
	return b;
}

static void
show_fail(void)
{
	char s[sizeof st->msg + PM_IMAP_TEXT + 24];

	if (st->server[0] != 0) {
		StrPrintF(s, "%s\nThe server says: %s", st->msg, st->server);
	} else {
		StrCopy(s, st->msg);
	}
	dialog(FailForm, FldFailText, s, BtnFailOk, BtnFailOk);
}

static Boolean
confirm_delete(void)
{
	char s[PM_IMAP_USER_MAX + 60];

	StrPrintF(s, "Delete %s and the mail kept for it on this device?", st->orig.address);
	return dialog(DeleteForm, FldDelText, s, BtnDelYes, BtnDelNo) == BtnDelYes;
}

/* Deletes account idx (loaded in orig) and goes to the list. */
static void
delete_account(UInt16 idx)
{
	account_cache_delete(st->orig.address);
	account_delete(idx);
	account_wipe(&st->orig);
	st->changed = true;
	st->n = account_count();
	st->sel = idx;
	if (st->sel >= st->n && st->sel > 0) {
		st->sel --;
	}
	FrmGotoForm(ListForm);
}

/* The login test */

/*
 * Tries the login in the progress dialog over the account form; Escape
 * or Cancel stops it. A failure shows in the dialog with OK.
 */
static int
run_test(pm_account *t)
{
	char s[sizeof st->msg + PM_IMAP_TEXT + 24];
	int err;

	prog_begin(st->editing ? "Checking the login" : "Logging in");
	heap_mark(true);
	err = mail_test_login(t, st->server, sizeof st->server);
	if (err != PM_OK && err != PM_ERR_CANCEL) {
		if (st->server[0] != 0) {
			StrPrintF(s, "%s\nThe server says: %s", pm_err_text(err), st->server);
		} else {
			StrCopy(s, pm_err_text(err));
		}
		prog_fail(s);
	}
	prog_end();
	return err;
}

/* Finishing */

/* Leave setup for the list, or the walk-through if no accounts are left. */
static void
leave(UInt16 first)
{
	setup_stop();
	if (account_count() == 0) {
		setup_first_run();
	} else {
		resume = true;
		resume_first = first;
		FrmGotoForm(MainForm);
	}
}

/* A note on the title row and the focus on what it's about. */
static void
entry_note(FormPtr f, const char *s, int it)
{
	set_head(s);
	set_focus(f, index_of(it));
}

/* Saves the account form; tries the login first if the connection changed. */
static void
save_entry(FormPtr f)
{
	pm_account a, t;
	int err;
	Err serr;

	acct_store(f);
	if (st->a.address[0] == 0 || StrChr(st->a.address, '@') == NULL) {
		entry_note(f, "Enter the address", I_ADDR);
		return;
	}
	if (st->a.password[0] == 0 && !(st->editing && st->orig.password[0] != 0)) {
		entry_note(f, st->svc_ch == 0 ? "Enter the app password" : "Enter the password", I_PASS);
		return;
	}
	if (st->svc_ch == 1 && (st->a.imap_host[0] == 0 || is_gmail(st->a.imap_host))) {
		entry_note(f, "Enter the IMAP host", I_AIMAP);
		return;
	}
	if (st->svc_ch == 1 && st->a.smtp_host[0] == 0) {
		entry_note(f, "Enter the SMTP host", I_ASMTP);
		return;
	}
	if (st->via_ch == 0) {
		unsigned char k[PM_PSK_KEY_LEN];

		if (st->a.pair_id[0] == 0 && st->pkey[0] != 0) {
			entry_note(f, "Enter the pairing identity Pollen shows", I_PID);
			return;
		}
		if (st->a.pair_id[0] != 0 && st->pkey[0] == 0
			&& !(st->editing && st->orig.pair_id[0] != 0 && account_ready(&st->orig)))
		{
			entry_note(f, "Enter the pairing key Pollen shows", I_PKEY);
			return;
		}
		if (st->pkey[0] != 0 && pm_b32_key(st->pkey, StrLen(st->pkey), k) != PM_OK) {
			entry_note(f, "Pairing key isn't right, check it on Pollen", I_PKEY);
			return;
		}
		MemSet(k, sizeof k, 0);
	}
	gather(&a);
	/* Tickets of the old pairing go before the login test stores new ones. */
	if (st->editing && pair_changed(&a)
		&& StrCaselessCompare(a.address, st->orig.address) == 0)
	{
		char name[32];

		account_tickets_name(a.address, name);
		px_pair_wipe(name);
	}
	if (!st->editing || !same_conn(&a, &st->orig)) {
		t = a;
		err = run_test(&t);
		a.last_dhe = t.last_dhe;
		account_wipe(&t);
		if (err != PM_OK) {
			/* Shown in the progress dialog; nothing to show for a stop. */
			account_wipe(&a);
			return;
		}
	}
	serr = account_save(st->idx, &a);
	if (serr == errNone && st->editing) {
		if (StrCaselessCompare(a.address, st->orig.address) != 0) {
			account_cache_delete(st->orig.address);
		} else if (a.cache_kb != st->orig.cache_kb) {
			if (!cache_resize(&a)) {
				applog("Settings: no memory to trim the cache, it's trimmed when next used");
			}
		}
	}
	account_wipe(&a);
	if (serr != errNone) {
		if (serr == memErrNotEnoughSpace || serr == dmErrMemError) {
			StrCopy(st->msg, "Storage full, the account wasn't saved. Delete something and try again");
		} else {
			StrPrintF(st->msg, "The account can't be saved (0x%lx)", (unsigned long)serr);
		}
		st->server[0] = 0;
		show_fail();
		return;
	}
	st->changed = true;
	if (st->first_run) {
		leave(0);
		return;
	}
	st->n = account_count();
	st->sel = st->idx;
	FrmGotoForm(ListForm);
}

/* Opens the account form for a new account (idx == n) or account idx. */
static void
open_entry(Boolean editing, UInt16 idx)
{
	int i;

	st->editing = editing;
	st->idx = idx;
	if (editing) {
		if (account_load(idx, &st->orig) != errNone) {
			return;
		}
		st->a = st->orig;
		st->a.password[0] = 0;
	} else {
		account_defaults(&st->a);
		MemSet(&st->orig, sizeof st->orig, 0);
	}
	if (!editing) {
		/* The service picked on the intro page. */
		st->a.imap_host[0] = 0;
		st->a.smtp_host[0] = 0;
		if (st->svc_ch == 0) {
			StrCopy(st->a.imap_host, GMAIL_IMAP);
			StrCopy(st->a.smtp_host, ACCOUNT_SMTP_HOST);
		}
	} else {
		st->svc_ch = is_gmail(st->a.imap_host) ? 0 : 1;
	}
	st->via_ch = st->a.via == PM_VIA_DIRECT ? 1 : 0;
	st->fs_ch = st->a.fs <= PM_FS_WEEKLY ? st->a.fs : PM_FS_WEEKLY;
	st->pkey[0] = 0;
	st->body_ch = 1;
	st->cache_ch = 1;
	for (i = 0; i < 4; i ++) {
		if (body_kb[i] == st->a.body_kb) {
			st->body_ch = (UInt8)i;
		}
	}
	for (i = 0; i < 3; i ++) {
		if (cache_kb[i] == st->a.cache_kb) {
			st->cache_ch = (UInt8)i;
		}
	}
	port_text(st->iport, st->a.imap_port, ACCOUNT_IMAP_PORT);
	port_text(st->sport, st->a.smtp_port, ACCOUNT_SMTP_PORT);
	port_text(st->hport, st->a.helper_port, PM_HELPER_PORT);
	st->cache_used = 0;
	if (editing) {
		cache_stat(&st->orig, &st->cache_used);
	}
	st->want = I_ADDR;
	st->head[0] = 0;
	FrmGotoForm(AccountForm);
}

static void
acct_cancel(void)
{
	st->head[0] = 0;
	if (st->editing) {
		st->n = account_count();
		FrmGotoForm(ListForm);
	} else {
		FrmGotoForm(IntroForm);
	}
}

/* A pop-up or push button group took a new value. */
static void
apply_choice(FormPtr f, int it)
{
	switch (it) {
	case I_SVC:
		/* Gmail fills in its servers; Other starts them empty. */
		acct_store(f);
		if (st->svc_ch == 0) {
			StrCopy(st->a.imap_host, GMAIL_IMAP);
			StrCopy(st->a.smtp_host, ACCOUNT_SMTP_HOST);
			StrCopy(st->iport, "993");
			StrCopy(st->sport, "465");
		} else if (is_gmail(st->a.imap_host)) {
			st->a.imap_host[0] = 0;
			st->a.smtp_host[0] = 0;
		}
		pop_set(f, TrgSvc, LstSvc, svc_names, 2, st->svc_ch);
		fld_set(f, FldAImapHost, st->a.imap_host);
		fld_set(f, FldAImapPort, st->iport);
		fld_set(f, FldASmtpHost, st->a.smtp_host);
		fld_set(f, FldASmtpPort, st->sport);
		acct_layout(f);
		st->focus = (UInt8)index_of(I_SVC);
		acct_draw(f);
		break;
	case I_VIA:
		/* The pairing rows come and go with Pollen. */
		pop_set(f, TrgVia, LstVia, via_names, choice_count(I_VIA), st->via_ch);
		acct_layout(f);
		st->focus = (UInt8)index_of(I_VIA);
		acct_draw(f);
		break;
	case I_FS:
		pop_set(f, TrgFs, LstFs, fs_names, 4, st->fs_ch);
		draw_note(f);
		break;
	case I_BODY:
		FrmSetControlGroupSelection(f, GrpBody, (UInt16)(PbBody0 + st->body_ch));
		break;
	default:
		FrmSetControlGroupSelection(f, GrpCache, (UInt16)(PbCache0 + st->cache_ch));
		draw_readout();
		break;
	}
}

static void
press(FormPtr f, int it)
{
	switch (it) {
	case I_CLEAR:
		if (!cache_clear(&st->orig)) {
			set_head("Not enough memory, cache not cleared");
			break;
		}
		st->cache_used = 0;
		st->changed = true;
		draw_readout();
		set_head("Cache cleared");
		break;
	case I_MORE:
		st->head[0] = 0;
		FrmGotoForm(ServersForm);
		break;
	case I_SAVE:
		save_entry(f);
		break;
	case I_CANCEL:
		acct_cancel();
		break;
	case I_DELETE:
		if (confirm_delete()) {
			delete_account(st->idx);
		}
		break;
	default:
		/* Done with the servers. */
		st->want = I_MORE;
		st->head[0] = 0;
		FrmGotoForm(AccountForm);
		break;
	}
}

/* Sends the key to the field as character c. */
static void
to_field(FieldPtr fp, EventPtr e, WChar c)
{
	EventType ev;

	ev = *e;
	ev.data.keyDown.chr = c;
	ev.data.keyDown.keyCode = 0;
	ev.data.keyDown.modifiers = 0;
	FldHandleEvent(fp, &ev);
}

/* The password: typed into st, stars in the field, always at the end. */
static void
pass_key(FieldPtr fp, int k, char ch)
{
	UInt16 len, n;

	if (k != S_CHAR && k != S_BKSP) {
		return;
	}
	if (st->kept_pass) {
		FldDelete(fp, 0, FldGetTextLength(fp));
		st->kept_pass = false;
		st->a.password[0] = 0;
		if (k == S_BKSP) {
			return;
		}
	}
	len = (UInt16)StrLen(st->a.password);
	n = FldGetTextLength(fp);
	FldSetSelection(fp, n, n);
	FldSetInsertionPoint(fp, n);
	if (k == S_CHAR && ch != ' ' && len < PM_IMAP_USER_MAX) {
		st->a.password[len] = ch;
		st->a.password[len + 1] = 0;
		FldInsert(fp, "*", 1);
	} else if (k == S_BKSP && len > 0) {
		st->a.password[len - 1] = 0;
		if (n > 0) {
			FldDelete(fp, (UInt16)(n - 1), n);
		}
	}
}

static void
field_key(FormPtr f, int it, int k, char ch, EventPtr e)
{
	FieldPtr fp;
	WChar c;

	fp = (FieldPtr)obj(f, items[it].obj);
	if (it == I_PASS) {
		pass_key(fp, k, ch);
		return;
	}
	if (it == I_PKEY && st->kept_pkey) {
		if (k != S_CHAR && k != S_BKSP) {
			return;
		}
		FldDelete(fp, 0, FldGetTextLength(fp));
		st->kept_pkey = false;
		if (k == S_BKSP) {
			return;
		}
	}
	switch (k) {
	case S_LEFT:
		c = chrLeftArrow;
		break;
	case S_RIGHT:
		c = chrRightArrow;
		break;
	case S_BKSP:
		c = chrBackspace;
		break;
	case S_CHAR:
		if (it == I_PID && ch >= 'A' && ch <= 'Z') {
			ch = (char)(ch + 32);
		}
		if ((ch == ' ' && it != I_PKEY)
			|| ((it == I_IPORT || it == I_SPORT || it == I_HPORT || it == I_AIPORT
				|| it == I_ASPORT) && (ch < '0' || ch > '9'))
			|| (it == I_PID && !((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')
				|| ch == '-')))
		{
			return;
		}
		c = (WChar)(UInt8)ch;
		break;
	default:
		return;
	}
	to_field(fp, e, c);
	if (it == I_PID || it == I_AIPORT || it == I_ASPORT) {
		draw_note(f);
	} else if (it == I_IPORT || it == I_SPORT) {
		srv_note(f);
	}
}

static Boolean
edit_key(FormPtr f, EventPtr e, Boolean servers)
{
	char ch;
	int k, it;
	UInt8 *v;
	int n;

	ch = 0;
	k = map_key(e, &ch);
	if (k == S_NONE) {
		return !(e->data.keyDown.modifiers & commandKeyMask);
	}
	if (st->head[0] != 0) {
		/* A note from the last action goes away on the next key. */
		st->head[0] = 0;
		draw_head_note();
	}
	it = st->vis[st->focus];
	switch (k) {
	case S_ESC:
		if (servers) {
			press(f, I_DONE);
		} else {
			acct_cancel();
		}
		return true;
	case S_DOWN:
	case S_TAB:
		set_focus(f, st->focus + 1);
		return true;
	case S_UP:
	case S_BTAB:
		set_focus(f, st->focus - 1);
		return true;
	case S_ENTER:
		if (items[it].type == T_BUTTON) {
			press(f, it);
		} else {
			set_focus(f, st->focus + 1);
		}
		return true;
	default:
		break;
	}
	switch (items[it].type) {
	case T_POP:
	case T_PUSH:
		v = choice_val(it);
		n = choice_count(it);
		if (k == S_RIGHT || (k == S_CHAR && ch == ' ')) {
			*v = (UInt8)((*v + 1) % n);
		} else if (k == S_LEFT) {
			*v = (UInt8)((*v + n - 1) % n);
		} else {
			return true;
		}
		apply_choice(f, it);
		return true;
	case T_FIELD:
		field_key(f, it, k, ch, e);
		return true;
	default:
		return true;
	}
}

/* Pen and key events on the account and servers forms. */
static Boolean
edit_event(FormPtr f, EventPtr e, Boolean servers)
{
	UInt16 id;
	int i, it;

	switch (e->eType) {
	case frmOpenEvent:
		fill_screen(f);
		st->focus = 0;
		if (servers) {
			srv_fill(f);
			srv_draw(f);
		} else {
			acct_fill(f);
			acct_layout(f);
			st->focus = (UInt8)index_of(st->want);
			acct_draw(f);
		}
		set_focus(f, st->focus);
		heap_mark(true);
		return true;
	case frmUpdateEvent:
		if (servers) {
			srv_draw(f);
		} else {
			acct_draw(f);
		}
		return true;
	case frmCloseEvent:
		if (servers) {
			srv_store(f);
		} else {
			acct_store(f);
			fld_wipe(f, FldPkey);
		}
		return false;
	case keyDownEvent:
		return edit_key(f, e, servers);
	case fldEnterEvent:
		i = item_of(e->data.fldEnter.fieldID);
		if (i >= 0 && i != st->focus) {
			draw_mark(f, st->focus, false);
			st->focus = (UInt8)i;
			draw_mark(f, i, true);
		}
		return false;
	case ctlSelectEvent:
		id = e->data.ctlSelect.controlID;
		i = item_of(id);
		if (i < 0) {
			return false;
		}
		it = st->vis[i];
		if (i != st->focus) {
			set_focus(f, i);
		}
		if (items[it].type == T_POP) {
			return false;   /* the form shows the list */
		}
		if (items[it].type == T_PUSH) {
			*choice_val(it) = (UInt8)(id - items[it].obj);
			apply_choice(f, it);
		} else {
			press(f, it);
		}
		return true;
	case popSelectEvent:
		i = item_of(e->data.popSelect.controlID);
		if (i >= 0 && e->data.popSelect.selection >= 0) {
			it = st->vis[i];
			*choice_val(it) = (UInt8)e->data.popSelect.selection;
			apply_choice(f, it);
		}
		return true;
	default:
		return false;
	}
}

/* The account list */

static void
list_item(Int16 i, RectangleType *b, Char **text)
{
	pm_account a;
	char s[PM_IMAP_USER_MAX + 24];

	(void)text;
	if (account_load((UInt16)i, &a) != errNone) {
		StrCopy(s, "(can't be read)");
	} else {
		StrPrintF(s, "%s, %s%s", a.address,
			a.via == PM_VIA_DIRECT ? "TLS on the device" : "Pollen",
			account_paired(&a) ? ", paired" : "");
	}
	account_wipe(&a);
	FntSetFont(stdFont);
	WinDrawTruncChars(s, (Int16)StrLen(s), (Coord)(b->topLeft.x + 2), b->topLeft.y,
		(Coord)(b->extent.x - 4));
}

static const char *const idle_names[] = { "Off", "5 min", "15 min", "30 min" };
static const UInt8 idle_mins[] = { 0, 5, 15, 30 };
static const char *const rows_names[] = { "One line", "Two lines" };   /* OS 5: List rows */

static void
list_draw(FormPtr f)
{
	RectangleType r;
	int i;

	CtlSetLabel((ControlType *)obj(f, BtnListPass), lock_on() ? "Change" : "Set");
	show(f, BtnListRemove, lock_on());
	show(f, ChkListCache, lock_on());
	show(f, TrgListIdle, lock_on());
	CtlSetValue((ControlType *)obj(f, ChkListCache), lock_cache_on());
	for (i = 3; i > 0 && idle_mins[i] != lock_idle(); i --) {
	}
	pop_set(f, TrgListIdle, LstListIdle, idle_names, 4, i);
	if (LAY_OS5) {
		pop_set(f, TrgListRows, LstListRows, rows_names, 2, LAY_TWO ? 1 : 0);
	}
	WinEraseWindow();
	FrmDrawForm(f);
	if (LAY_OS5) {
		obj_bounds(f, TrgListRows, &r);
		FntSetFont(boldFont);
		WinDrawChars("List rows:", 10, (Coord)(r.topLeft.x - 3 - FntCharsWidth("List rows:", 10)),
			r.topLeft.y);
	}
	obj_bounds(f, BtnListPass, &r);
	FntSetFont(boldFont);
	WinDrawChars("Passphrase:", 11, (Coord)(r.topLeft.x - 5 - FntCharsWidth("Passphrase:", 11)),
		r.topLeft.y);
	if (lock_on()) {
		obj_bounds(f, TrgListIdle, &r);
		WinDrawChars("Lock after:", 11,
			(Coord)(r.topLeft.x - 3 - FntCharsWidth("Lock after:", 11)), r.topLeft.y);
	}
	if (st->n == 0) {
		FntSetFont(stdFont);
		WinDrawChars("No accounts", 11, 6, ROW_TOP + 2);
	}
}

static void
list_select(FormPtr f, UInt16 sel)
{
	ListPtr lp;

	if (sel >= st->n) {
		return;
	}
	st->sel = sel;
	lp = (ListPtr)obj(f, LstAccounts);
	LstSetSelection(lp, (Int16)sel);
	LstMakeItemVisible(lp, (Int16)sel);
	LstDrawList(lp);
}

static void
list_edit(void)
{
	if (st->n > 0) {
		open_entry(true, st->sel);
	}
}

static void
list_new(void)
{
	st->first_run = false;
	st->editing = false;
	st->svc_ch = 0;
	st->idx = st->n;
	FrmGotoForm(IntroForm);
}

static void
list_delete(void)
{
	if (st->n > 0 && account_load(st->sel, &st->orig) == errNone) {
		if (confirm_delete()) {
			delete_account(st->sel);
		} else {
			account_wipe(&st->orig);
		}
	}
}

/* Lock after: the pop-up list from the keyboard. */
static void
list_idle(FormPtr f)
{
	ListPtr lp;
	Int16 sel;

	lp = (ListPtr)obj(f, LstListIdle);
	sel = LstPopupList(lp);
	if (sel >= 0 && sel < 4) {
		lock_idle_set(idle_mins[sel]);
	}
	list_draw(f);
}

/* Encrypt the cache on or off: the caches are converted in the progress dialog. */
static void
list_cache(FormPtr f, Boolean on)
{
	Boolean ok;

	if (!lock_on()) {
		return;
	}
	ok = lock_cache_set(on);
	if (st != NULL && FrmGetActiveForm() == f) {
		list_draw(f);
		/* Not all converted: storage full, say; it carries on when Settings opens again. */
		set_head(ok ? "" : "Cache not all converted, storage may be full");
	}
}

/* Passphrase: Set or Change, or Remove, in lock.c's form over the list. */
static void
list_pass(FormPtr f, Boolean remove)
{
	if (remove && !lock_on()) {
		return;
	}
	lock_settings(remove);
	if (st != NULL && FrmGetActiveForm() == f) {
		list_draw(f);
	}
}

static Boolean
list_event(FormPtr f, EventPtr e)
{
	ListPtr lp;
	char ch;
	int k;

	switch (e->eType) {
	case frmOpenEvent:
		fill_screen(f);
		lp = (ListPtr)obj(f, LstAccounts);
		LstSetDrawFunction(lp, list_item);
		LstSetListChoices(lp, NULL, (Int16)st->n);
		if (st->sel >= st->n) {
			st->sel = 0;
		}
		if (st->n > 0) {
			LstSetSelection(lp, (Int16)st->sel);
			LstMakeItemVisible(lp, (Int16)st->sel);
		} else {
			LstSetSelection(lp, noListSelection);
		}
		list_draw(f);
		heap_mark(true);
		return true;
	case frmUpdateEvent:
		list_draw(f);
		return true;
	case lstSelectEvent:
		st->sel = (UInt16)e->data.lstSelect.selection;
		list_edit();
		return true;
	case ctlSelectEvent:
		switch (e->data.ctlSelect.controlID) {
		case BtnListDone: leave(st->shown); break;
		case BtnListNew: list_new(); break;
		case BtnListEdit: list_edit(); break;
		case BtnListPass: list_pass(f, false); break;
		case BtnListRemove: list_pass(f, true); break;
		case ChkListCache: list_cache(f, !lock_cache_on()); break;
		case TrgListIdle: return false;   /* the form shows the list */
		case TrgListRows: return false;
		default: return false;
		}
		return true;
	case popSelectEvent:
		if (LAY_OS5 && e->data.popSelect.controlID == TrgListRows) {
			lay_two_set(e->data.popSelect.selection == 1);
		} else if (e->data.popSelect.selection >= 0 && e->data.popSelect.selection < 4) {
			lock_idle_set(idle_mins[e->data.popSelect.selection]);
		}
		list_draw(f);
		return true;
	case keyDownEvent:
		ch = 0;
		k = map_key(e, &ch);
		if (k == S_NONE) {
			return !(e->data.keyDown.modifiers & commandKeyMask);
		}
		if (k == S_ESC) {
			leave(st->shown);
		} else if (k == S_UP && st->sel > 0) {
			list_select(f, (UInt16)(st->sel - 1));
		} else if (k == S_DOWN) {
			list_select(f, (UInt16)(st->sel + 1));
		} else if (k == S_ENTER || (k == S_CHAR && (ch == 'e' || ch == 'E'))) {
			list_edit();
		} else if (k == S_CHAR && (ch == 'a' || ch == 'A' || ch == 'n' || ch == 'N')) {
			list_new();
		} else if (k == S_CHAR && (ch == 'd' || ch == 'D')) {
			list_delete();
		} else if (k == S_CHAR && (ch == 'p' || ch == 'P')) {
			list_pass(f, false);
		} else if (k == S_CHAR && (ch == 'r' || ch == 'R')) {
			list_pass(f, true);
		} else if (k == S_CHAR && (ch == 'c' || ch == 'C')) {
			list_cache(f, !lock_cache_on());
		} else if (k == S_CHAR && (ch == 'l' || ch == 'L') && lock_on()) {
			list_idle(f);
		}
		return true;
	default:
		return false;
	}
}

/* The first page of the walk-through */

static void
intro_draw(FormPtr f)
{
	Coord y;

	WinEraseWindow();
	FrmDrawForm(f);
	FntSetFont(boldFont);
	WinDrawChars("Mail service:", 13, 8, ROW_TOP);
	y = (Coord)(ROW_TOP + ROW_H + 6);
	if (st->svc_ch == 0) {
		y = draw_wrap("Gmail needs 2-Step Verification turned on, and an app password "
			"instead of your usual one.", 8, y, LAY_W - 16);
		draw_wrap("Make the app password at myaccount.google.com/apppasswords, then "
			"enter it on the next screen.", 8, (Coord)(y + 6), LAY_W - 16);
	} else {
		y = draw_wrap("You need your IMAP and SMTP host names and your password.", 8, y, LAY_W - 16);
		draw_wrap("pMail only uses TLS from the start, usually ports 993 and 465. "
			"Ports 143 and 587 (STARTTLS) won't work.", 8, (Coord)(y + 6), LAY_W - 16);
	}
}

static void
intro_svc(FormPtr f)
{
	pop_set(f, TrgSvcIntro, LstSvcIntro, svc_names, 2, st->svc_ch);
	intro_draw(f);
}

static void
intro_back(void)
{
	if (!st->first_run) {
		st->n = account_count();
		FrmGotoForm(ListForm);
	}
}

static Boolean
intro_event(FormPtr f, EventPtr e)
{
	char ch;
	int k;

	switch (e->eType) {
	case frmOpenEvent:
		fill_screen(f);
		FrmSetTitle(f, st->first_run ? "Welcome to pMail" : "New account");
		show(f, BtnIntroCancel, !st->first_run);
		intro_svc(f);
		heap_mark(true);
		return true;
	case frmUpdateEvent:
		intro_draw(f);
		return true;
	case popSelectEvent:
		if (e->data.popSelect.selection >= 0) {
			st->svc_ch = (UInt8)e->data.popSelect.selection;
			intro_svc(f);
		}
		return true;
	case ctlSelectEvent:
		if (e->data.ctlSelect.controlID == TrgSvcIntro) {
			return false;   /* the form shows the list */
		}
		if (e->data.ctlSelect.controlID == BtnIntroNext) {
			open_entry(false, st->idx);
		} else {
			intro_back();
		}
		return true;
	case keyDownEvent:
		ch = 0;
		k = map_key(e, &ch);
		if (k == S_NONE) {
			return !(e->data.keyDown.modifiers & commandKeyMask);
		}
		if (k == S_ENTER) {
			open_entry(false, st->idx);
		} else if (k == S_ESC) {
			intro_back();
		} else if (k == S_LEFT || k == S_RIGHT || (k == S_CHAR && ch == ' ')) {
			st->svc_ch = (UInt8)(st->svc_ch ^ 1);
			intro_svc(f);
		}
		return true;
	default:
		return false;
	}
}

/* Starting and stopping */

Boolean
setup_is_form(UInt16 id)
{
	return id == ListForm || id == IntroForm || id == AccountForm || id == ServersForm;
}

Boolean
setup_form_event(EventPtr e)
{
	FormPtr f;

	f = FrmGetActiveForm();
	if (st == NULL) {
		/* Setup has finished; the form is closing. */
		if (e->eType == frmCloseEvent && FrmGetFormId(f) == AccountForm) {
			fld_wipe(f, FldPkey);
		}
		return false;
	}
	switch (FrmGetFormId(f)) {
	case ListForm: return list_event(f, e);
	case IntroForm: return intro_event(f, e);
	case AccountForm: return edit_event(f, e, false);
	case ServersForm: return edit_event(f, e, true);
	default: return false;
	}
}

static Boolean
begin(void)
{
	UInt32 maxb;

	if (st != NULL) {
		return true;
	}
	MemHeapFreeBytes(0, &heap_before, &maxb);
	heap_least = heap_before;
	st = (setup_state *)pm_palm_new(sizeof *st);
	if (st == NULL) {
		return false;
	}
	MemSet(st, sizeof *st, 0);
	return true;
}

void
setup_first_run(void)
{
	if (!begin()) {
		WinEraseWindow();
		FntSetFont(boldFont);
		WinDrawChars("Not enough memory to start", 26, 2, 0);
		return;
	}
	st->first_run = true;
	st->n = 0;
	st->idx = 0;
	FrmGotoForm(IntroForm);
}

void
setup_settings(void)
{
	UInt16 shown;

	shown = mail_account();
	mail_stop();
	if (!begin()) {
		if (FrmGetActiveFormID() == LabelsForm) {
			form_swap(MainForm);
		}
		mail_start(shown);
		mail_note("Not enough memory for settings", true);
		mail_draw();
		return;
	}
	st->shown = shown;
	st->n = account_count();
	st->sel = shown < st->n ? shown : 0;
	/* A conversion of the caches cut short carries on while mail is stopped. */
	lock_cache_finish();
	FrmGotoForm(ListForm);
}

void
setup_resume(void)
{
	char s[80];

	if (!resume) {
		return;
	}
	resume = false;
	mail_start(resume_first);
	lock_log();
	StrPrintF(s, "Setup heap: %lu free before its forms, %lu least with one open",
		(unsigned long)heap_before, (unsigned long)heap_least);
	applog(s);
	StrPrintF(s, "Setup heap by form: list %lu, intro %lu, account %lu, servers %lu",
		(unsigned long)heap_form[0], (unsigned long)heap_form[1],
		(unsigned long)heap_form[2], (unsigned long)heap_form[3]);
	applog(s);
}

void
setup_forget(void)
{
	FormPtr f;

	if (st == NULL) {
		return;
	}
	MemSet(st->a.password, sizeof st->a.password, 0);
	MemSet(st->a.pair_key, sizeof st->a.pair_key, 0);
	MemSet(st->orig.password, sizeof st->orig.password, 0);
	MemSet(st->orig.pair_key, sizeof st->orig.pair_key, 0);
	MemSet(st->pkey, sizeof st->pkey, 0);
	f = FrmGetActiveForm();
	if (f != NULL && (FrmGetFormId(f) == AccountForm || FrmGetFormId(f) == ServersForm)) {
		if (FrmGetFormId(f) == AccountForm) {
			fld_wipe(f, FldPkey);
		}
		st->relist = true;
	}
}

Boolean
setup_unlocked(void)
{
	if (st == NULL || !st->relist) {
		return false;
	}
	/* What was being edited is dropped, its password went with the lock. */
	st->relist = false;
	st->head[0] = 0;
	st->n = account_count();
	FrmGotoForm(st->first_run ? IntroForm : ListForm);
	return true;
}

Boolean
setup_active(void)
{
	return st != NULL;
}

void
setup_stop(void)
{
	if (st != NULL) {
		MemSet(st, sizeof *st, 0);
		MemPtrFree(st);
		st = NULL;
	}
}
