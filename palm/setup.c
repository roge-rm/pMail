/* First run and settings, see setup.h. */
#include <PalmOS.h>
#include "plat_palm.h"
#include "setup.h"
#include "account.h"
#include "applog.h"
#include "mailview.h"
#include "pm_cache.h"
#include "pm_err.h"

#define SCR_W     560
#define HEAD_H    12
#define ROW_TOP   16
#define ROW_H     11
#define LABEL_X   12
#define VALUE_X   150
#define VALUE_W   400
#define HEAD_SPLIT 300

#define AS_VIRTUAL_KEY    0x2000
#define ICODE_DOWN_ARROW  0x0D
#define ICODE_UP_ARROW    0x4B
#define ICODE_LEFT_ARROW  0x49
#define ICODE_RIGHT_ARROW 0x4A
#define ICODE_RETURN      0x40
#define ICODE_ESC         0x48
#define ICODE_TAB         0x06
#define ICODE_BACKSPACE   0x03

enum { P_INTRO, P_ENTRY, P_MORE, P_TEST, P_FAIL, P_LIST, P_CONFIRM };
enum { S_NONE, S_CHAR, S_UP, S_DOWN, S_LEFT, S_RIGHT, S_ENTER, S_ESC, S_TAB,
	S_BTAB, S_BKSP };

/* Fields. Text, choices, buttons, and lines that only show something. */
enum { F_ADDR, F_PASS, F_VIA, F_PID, F_PKEY, F_FS, F_NOTE, F_BODY, F_CACHE,
	F_CLEAR, F_MORE, F_SAVE, G_IMAP, G_IPORT, G_HELP, G_HPORT, G_DONE };
enum { T_TEXT, T_CHOICE, T_BUTTON, T_INFO };

static const char *const via_names[] = { "Pollen", "On the device" };
static const char *const body_names[] = { "2 KB", "4 KB", "8 KB", "16 KB" };
static const UInt16 body_kb[] = { 2, 4, 8, 16 };
static const char *const cache_names[] = { "100 KB", "300 KB", "1 MB" };
static const UInt16 cache_kb[] = { 100, 300, 1024 };
static const char *const fs_names[] = { "Off", "Every connection", "Daily", "Weekly" };

#define PKEY_MAX  40   /* the key as typed, with spaces or dashes */

typedef struct {
	pm_account a;       /* what's being edited; the password is blank to keep the old one */
	pm_account orig;    /* the record as it was, when editing */
	char iport[8], hport[8];
	char pkey[PKEY_MAX + 1];   /* a new pairing key as typed, "" to keep the old one */
	UInt8 via_ch, body_ch, cache_ch, fs_ch;
	UInt8 vis[16];
	UInt8 nvis, focus;
	UInt8 page;
	Boolean first_run;  /* no accounts yet: finishing starts mail */
	Boolean editing;    /* an existing account, index idx */
	Boolean changed;
	UInt16 idx, n, sel, shown, top;   /* top: first account row drawn */
	UInt32 cache_used;
	char head[48];      /* right side of the header row */
	char msg[100], server[PM_IMAP_TEXT];
} setup_state;

static setup_state *st;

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
draw_head(const char *left, const char *right)
{
	Int16 len, tw;

	erase(0, 0, SCR_W, HEAD_H + 1);
	FntSetFont(boldFont);
	WinDrawTruncChars(left, (Int16)StrLen(left), 2, 0, HEAD_SPLIT - 6);
	FntSetFont(stdFont);
	len = (Int16)StrLen(right);
	tw = FntCharsWidth(right, len);
	if (tw > SCR_W - HEAD_SPLIT - 2) {
		WinDrawTruncChars(right, len, HEAD_SPLIT, 0, SCR_W - HEAD_SPLIT - 2);
	} else {
		WinDrawChars(right, len, (Coord)(SCR_W - 2 - tw), 0);
	}
	WinDrawLine(0, HEAD_H, SCR_W - 1, HEAD_H);
}

/* s word-wrapped from y; returns the y below it. */
static Coord
draw_wrap(const char *s, Coord y)
{
	Int16 n;

	FntSetFont(stdFont);
	while (*s != 0) {
		n = FntWordWrap(s, SCR_W - 2 * LABEL_X);
		if (n <= 0) {
			break;
		}
		WinDrawChars(s, n, LABEL_X, y);
		s += n;
		while (*s == ' ' || *s == '\n') {
			s ++;
		}
		y = (Coord)(y + ROW_H);
	}
	return y;
}

static void
set_head(const char *right)
{
	StrNCopy(st->head, right, (Int16)(sizeof st->head - 1));
	st->head[sizeof st->head - 1] = 0;
}

/* Field definitions */

static int
kind(int id)
{
	switch (id) {
	case F_ADDR: case F_PASS: case F_PID: case F_PKEY:
	case G_IMAP: case G_IPORT: case G_HELP: case G_HPORT:
		return T_TEXT;
	case F_VIA: case F_FS: case F_BODY: case F_CACHE:
		return T_CHOICE;
	case F_NOTE:
		return T_INFO;
	default:
		return T_BUTTON;
	}
}

static const char *
label(int id)
{
	switch (id) {
	case F_ADDR: return "Address";
	case F_PASS: return "App password";
	case F_VIA: return "TLS";
	case F_PID: return "Pairing identity";
	case F_PKEY: return "Pairing key";
	case F_FS: return "Forward secrecy";
	case F_BODY: return "Body size";
	case F_CACHE: return "Cache size";
	case G_IMAP: return "IMAP host";
	case G_IPORT: return "IMAP port";
	case G_HELP: return "Pollen host";
	case G_HPORT: return "Pollen port";
	default: return "";
	}
}

/* The text buffer of a text field and its longest string. */
static char *
buffer(int id, int *max)
{
	switch (id) {
	case F_ADDR:
		*max = PM_IMAP_USER_MAX;
		return st->a.address;
	case F_PASS:
		*max = PM_IMAP_USER_MAX;
		return st->a.password;
	case F_PID:
		*max = PM_PAIR_ID_MAX;
		return st->a.pair_id;
	case F_PKEY:
		*max = PKEY_MAX;
		return st->pkey;
	case G_IMAP:
		*max = PM_TLS_HOST_MAX - 1;
		return st->a.imap_host;
	case G_HELP:
		*max = PM_TLS_HOST_MAX - 1;
		return st->a.helper_host;
	case G_IPORT:
		*max = 5;
		return st->iport;
	default:
		*max = 5;
		return st->hport;
	}
}

/* What an empty text field stands for. */
static const char *
placeholder(int id)
{
	switch (id) {
	case F_PASS: return st->editing ? "(unchanged)" : "";
	case F_PKEY: return st->editing && st->orig.pair_id[0] != 0 ? "(unchanged)" : "";
	case G_IMAP: return ACCOUNT_IMAP_HOST;
	case G_IPORT: return "993";
	case G_HELP: return PM_HELPER_HOST;
	case G_HPORT: return "4443";
	default: return "";
	}
}

static const char *
choice_text(int id)
{
	switch (id) {
	case F_VIA: return via_names[st->via_ch];
	case F_FS: return fs_names[st->fs_ch];
	case F_BODY: return body_names[st->body_ch];
	default: return cache_names[st->cache_ch];
	}
}

static int
choice_count(int id)
{
#ifdef PM_NO_DIRECT_TLS
	/* Pollen only on 68k: TLS on the device isn't built. */
	return id == F_VIA ? 1 : id == F_BODY || id == F_FS ? 4 : 3;
#else
	return id == F_VIA ? 2 : id == F_BODY || id == F_FS ? 4 : 3;
#endif
}

static UInt8 *
choice_val(int id)
{
	return id == F_VIA ? &st->via_ch : id == F_BODY ? &st->body_ch
		: id == F_FS ? &st->fs_ch : &st->cache_ch;
}

static void
fmt_kb(char *s, UInt32 bytes)
{
	StrPrintF(s, "%lu KB", (unsigned long)((bytes + 1023) / 1024));
}

static void
info_text(int id, char *s)
{
	char u[16];

	if (id == F_NOTE) {
		StrCopy(s, st->via_ch != 0 ? "For devices faster than the Dana."
			: st->a.pair_id[0] == 0
			? "The IR link isn't encrypted and your app password passes through Pollen."
			: st->fs_ch == PM_FS_OFF
			? "A stolen pairing key could decrypt IR traffic recorded before."
			: "Each full handshake takes about 8 s.");
	} else {
		fmt_kb(u, st->cache_used);
		StrPrintF(s, "%s of %s in the cache", u, cache_names[st->cache_ch]);
	}
}

static const char *
button_text(int id)
{
	switch (id) {
	case F_CLEAR: return "Clear cache";
	case F_MORE: return "Servers...";
	case F_SAVE: return st->editing ? "Save" : "Log in";
	default: return "Done";
	}
}

static Coord
row_y(int i)
{
	return (Coord)(ROW_TOP + i * ROW_H);
}

static void
draw_field(int i)
{
	char s[96];
	char *b;
	const char *p;
	Coord y;
	Int16 len, skip;
	int id, max;
	Boolean f;

	id = st->vis[i];
	y = row_y(i);
	f = i == st->focus;
	erase(0, y, SCR_W, ROW_H);
	FntSetFont(stdFont);
	switch (kind(id)) {
	case T_INFO:
		info_text(id, s);
		WinDrawTruncChars(s, (Int16)StrLen(s), LABEL_X, y, SCR_W - LABEL_X);
		return;
	case T_BUTTON:
		FntSetFont(f ? boldFont : stdFont);
		StrPrintF(s, "[ %s ]", button_text(id));
		WinDrawChars(s, (Int16)StrLen(s), LABEL_X, y);
		if (id == F_CLEAR) {
			/* The cache use beside its button. */
			info_text(id, s);
			FntSetFont(stdFont);
			WinDrawTruncChars(s, (Int16)StrLen(s), VALUE_X, y, VALUE_W);
		}
		break;
	case T_CHOICE:
		FntSetFont(f ? boldFont : stdFont);
		WinDrawChars(label(id), (Int16)StrLen(label(id)), LABEL_X, y);
		FntSetFont(stdFont);
		p = choice_text(id);
		StrPrintF(s, f ? "< %s >" : "%s", p);
		WinDrawChars(s, (Int16)StrLen(s), VALUE_X, y);
		break;
	default:
		FntSetFont(f ? boldFont : stdFont);
		WinDrawChars(label(id), (Int16)StrLen(label(id)), LABEL_X, y);
		FntSetFont(stdFont);
		b = buffer(id, &max);
		len = (Int16)StrLen(b);
		if (len == 0) {
			p = placeholder(id);
			WinDrawChars(p, (Int16)StrLen(p), VALUE_X, y);
			if (f) {
				WinDrawChars("_", 1, VALUE_X, y);
			}
			break;
		}
		if (id == F_PASS) {
			if (len > (Int16)sizeof s - 2) {
				len = (Int16)sizeof s - 2;
			}
			MemSet(s, len, '*');
			s[len] = 0;
			p = s;
		} else {
			p = b;
		}
		/* Show the end of a long entry, with room for the caret. */
		skip = 0;
		while (skip < len && FntCharsWidth(p + skip, (Int16)(len - skip)) > VALUE_W - 8) {
			skip ++;
		}
		WinDrawChars(p + skip, (Int16)(len - skip), VALUE_X, y);
		if (f) {
			WinDrawChars("_", 1, (Coord)(VALUE_X + FntCharsWidth(p + skip,
				(Int16)(len - skip))), y);
		}
		break;
	}
	if (f) {
		FntSetFont(boldFont);
		WinDrawChars(">", 1, 3, y);
	}
}

static void
draw_fields(void)
{
	int i;

	for (i = 0; i < st->nvis; i ++) {
		draw_field(i);
	}
}

/* Pages */

static void
cache_stat(const pm_account *a, UInt32 *used)
{
	char name[32];
	pm_cache *c;
	unsigned long u, b;

	*used = 0;
	account_cache_name(a->address, name);
	if (DmFindDatabase(0, name) == 0) {
		return;
	}
	c = (pm_cache *)pm_palm_new(sizeof *c);
	if (c == NULL) {
		return;
	}
	if (pm_cache_open(c, name, 0, 0) == PM_OK) {
		pm_cache_usage(c, &u, &b);
		*used = u;
		pm_cache_close(c);
	}
	MemPtrFree(c);
}

/* Applies a new cache size to what's kept. False if there was no memory for it. */
static Boolean
cache_resize(const pm_account *a)
{
	char name[32];
	pm_cache *c;

	account_cache_name(a->address, name);
	if (DmFindDatabase(0, name) == 0) {
		return true;
	}
	c = (pm_cache *)pm_palm_new(sizeof *c);
	if (c == NULL) {
		return false;
	}
	if (pm_cache_open(c, name, account_cache_budget(a), account_body_cap(a)) == PM_OK) {
		pm_cache_set_budget(c, account_cache_budget(a));
		pm_cache_close(c);
	}
	MemPtrFree(c);
	return true;
}

/* False if there was no memory for it. */
static Boolean
cache_clear(const pm_account *a)
{
	char name[32];
	pm_cache *c;

	account_cache_name(a->address, name);
	if (DmFindDatabase(0, name) == 0) {
		return true;
	}
	c = (pm_cache *)pm_palm_new(sizeof *c);
	if (c == NULL) {
		return false;
	}
	if (pm_cache_open(c, name, account_cache_budget(a), account_body_cap(a)) == PM_OK) {
		pm_cache_clear(c);
		pm_cache_close(c);
	}
	MemPtrFree(c);
	return true;
}

static void
set_vis(const UInt8 *ids, int n)
{
	MemMove(st->vis, ids, n);
	st->nvis = (UInt8)n;
	st->focus = 0;
}

static void
draw_intro(void)
{
	Coord y;

	draw_head(st->first_run ? "Welcome to pMail" : "Add an account",
		st->first_run ? "Enter: go on" : "Enter: go on, Esc: back");
	y = draw_wrap("Gmail needs 2-Step Verification turned on, and an app password "
		"instead of your usual one.", ROW_TOP);
	y = draw_wrap("Make the app password at myaccount.google.com/apppasswords, then "
		"enter it on the next screen.", (Coord)(y + 4));
}

static void
draw_entry(void)
{
	char l[PM_IMAP_USER_MAX + 20];

	if (st->editing) {
		StrPrintF(l, "Account %s", st->orig.address);
	} else {
		StrCopy(l, "Add an account");
	}
	draw_head(l, st->head[0] != 0 ? st->head : "Tab: next field, Esc: back");
	draw_fields();
}

static void
draw_more(void)
{
	draw_head("Servers", st->head[0] != 0 ? st->head : "Empty uses the usual one, Esc: back");
	draw_fields();
}

static void
draw_list(void)
{
	pm_account a;
	char s[PM_IMAP_USER_MAX + 24];
	UInt16 i;
	RectangleType r;

	draw_head("Settings", "Enter: edit, A: add, D: delete, Esc: back");
	FntSetFont(stdFont);
	if (st->n == 0) {
		WinDrawChars("No accounts", 11, LABEL_X, ROW_TOP);
		return;
	}
	if (st->sel < st->top) {
		st->top = st->sel;
	} else if (st->sel >= st->top + 12) {
		st->top = st->sel - 11;
	}
	for (i = st->top; i < st->n && i < st->top + 12; i ++) {
		if (account_load(i, &a) != errNone) {
			StrCopy(s, "(can't be read)");
		} else {
			StrPrintF(s, "%s, %s%s", a.address,
				a.via == PM_VIA_DIRECT ? "TLS on the device" : "Pollen",
				account_paired(&a) ? ", paired" : "");
		}
		account_wipe(&a);
		WinDrawTruncChars(s, (Int16)StrLen(s), LABEL_X, row_y(i - st->top), SCR_W - 2 * LABEL_X);
		if (i == st->sel) {
			r.topLeft.x = 0;
			r.topLeft.y = row_y(i - st->top);
			r.extent.x = SCR_W;
			r.extent.y = ROW_H;
			WinInvertRectangle(&r, 0);
		}
	}
}

static void
draw_fail(void)
{
	Coord y;

	draw_head("Can't log in", "Enter: fix the entry");
	y = draw_wrap(st->msg, ROW_TOP);
	if (st->server[0] != 0) {
		char s[PM_IMAP_TEXT + 20];

		StrPrintF(s, "The server says: %s", st->server);
		draw_wrap(s, (Coord)(y + 4));
	}
}

static void
draw_confirm(void)
{
	char s[PM_IMAP_USER_MAX + 60];

	draw_head("Delete account", "Enter: delete, Esc: keep it");
	StrPrintF(s, "Delete %s and the mail kept for it on this device?", st->orig.address);
	draw_wrap(s, ROW_TOP);
}

static void
draw_page(void)
{
	WinEraseWindow();
	switch (st->page) {
	case P_INTRO: draw_intro(); break;
	case P_ENTRY: draw_entry(); break;
	case P_MORE: draw_more(); break;
	case P_LIST: draw_list(); break;
	case P_FAIL: draw_fail(); break;
	case P_CONFIRM: draw_confirm(); break;
	default: break;
	}
}

static void
goto_page(int page)
{
	st->page = (UInt8)page;
	st->head[0] = 0;
	draw_page();
}

/* The entry page's rows: the pairing only for Pollen, the cache only when editing. */
static void
entry_fields(void)
{
	UInt8 ids[16];
	int n;

	n = 0;
	ids[n ++] = F_ADDR;
	ids[n ++] = F_PASS;
	ids[n ++] = F_VIA;
	if (st->via_ch == 0) {
		ids[n ++] = F_PID;
		ids[n ++] = F_PKEY;
		ids[n ++] = F_FS;
	}
	ids[n ++] = F_NOTE;
	if (st->editing) {
		ids[n ++] = F_BODY;
		ids[n ++] = F_CACHE;
		ids[n ++] = F_CLEAR;
	}
	ids[n ++] = F_MORE;
	ids[n ++] = F_SAVE;
	set_vis(ids, n);
}

static void
more_fields(void)
{
	static const UInt8 ids[] = { G_IMAP, G_IPORT, G_HELP, G_HPORT, G_DONE };

	set_vis(ids, sizeof ids);
}

static int
index_of(int id)
{
	int i;

	for (i = 0; i < st->nvis; i ++) {
		if (st->vis[i] == id) {
			return i;
		}
	}
	return 0;
}

static void
port_text(char *s, UInt16 port, UInt16 dflt)
{
	if (port == 0 || port == dflt) {
		s[0] = 0;
	} else {
		StrPrintF(s, "%lu", (unsigned long)port);
	}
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

/* Opens the entry page for a new account (idx == n) or account idx. */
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
	port_text(st->hport, st->a.helper_port, PM_HELPER_PORT);
	if (editing) {
		cache_stat(&st->orig, &st->cache_used);
	}
	entry_fields();
	goto_page(P_ENTRY);
}

/* Finishing */

static void
wipe_state(void)
{
	if (st != NULL) {
		MemSet(st, sizeof *st, 0);
	}
}

/* Leave setup and go to the list, or the walk-through if no accounts are left. */
static void
leave(UInt16 first)
{
	Boolean none;

	setup_stop();
	none = account_count() == 0;
	WinEraseWindow();
	if (none) {
		setup_first_run();
	} else {
		mail_start(first);
	}
}

static void
test_note(const char *msg)
{
	erase(0, row_y(2), SCR_W, ROW_H);
	FntSetFont(stdFont);
	WinDrawTruncChars(msg, (Int16)StrLen(msg), LABEL_X, row_y(2), SCR_W - 2 * LABEL_X);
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
	a->helper_port = port_val(st->hport);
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

/* Saves the entry page; tries the login first if the connection changed. */
static void
save_entry(void)
{
	pm_account a, t;
	int err;
	Err serr;

	if (st->a.address[0] == 0 || StrChr(st->a.address, '@') == NULL) {
		set_head("Enter the address");
		st->focus = (UInt8)index_of(F_ADDR);
		draw_entry();
		return;
	}
	if (st->a.password[0] == 0 && !st->editing) {
		set_head("Enter the app password");
		st->focus = (UInt8)index_of(F_PASS);
		draw_entry();
		return;
	}
	if (st->via_ch == 0) {
		unsigned char k[PM_PSK_KEY_LEN];

		if (st->a.pair_id[0] == 0 && st->pkey[0] != 0) {
			set_head("Enter the pairing identity Pollen shows");
			st->focus = (UInt8)index_of(F_PID);
			draw_entry();
			return;
		}
		if (st->a.pair_id[0] != 0 && st->pkey[0] == 0
			&& !(st->editing && st->orig.pair_id[0] != 0))
		{
			set_head("Enter the pairing key Pollen shows");
			st->focus = (UInt8)index_of(F_PKEY);
			draw_entry();
			return;
		}
		if (st->pkey[0] != 0 && pm_b32_key(st->pkey, StrLen(st->pkey), k) != PM_OK) {
			set_head("Pairing key isn't right, check it on Pollen");
			st->focus = (UInt8)index_of(F_PKEY);
			draw_entry();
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
		pm_pair_wipe(name);
	}
	if (!st->editing || !same_conn(&a, &st->orig)) {
		t = a;
		st->page = P_TEST;
		WinEraseWindow();
		draw_head(st->editing ? "Checking the login" : "Logging in", "Esc stops");
		FntSetFont(stdFont);
		StrPrintF(st->msg, "Trying %s", a.address);
		WinDrawTruncChars(st->msg, (Int16)StrLen(st->msg), LABEL_X, row_y(0),
			SCR_W - 2 * LABEL_X);
		err = mail_test_login(&t, test_note, st->server, sizeof st->server);
		a.last_dhe = t.last_dhe;
		account_wipe(&t);
		if (err != PM_OK) {
			StrPrintF(st->msg, "%s", pm_err_text(err));
			if (err == PM_ERR_CANCEL) {
				st->server[0] = 0;
			}
			account_wipe(&a);
			goto_page(P_FAIL);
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
		goto_page(P_FAIL);
		return;
	}
	st->changed = true;
	if (st->first_run) {
		leave(0);
		return;
	}
	st->n = account_count();
	st->sel = st->idx;
	goto_page(P_LIST);
}

/* Keys */

static int
map_key(EventPtr e, char *ch)
{
	WChar c;
	UInt16 code;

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

static void
move_focus(int to)
{
	int old;

	if (to < 0 || to >= st->nvis) {
		return;
	}
	/* Skip lines that only show something. */
	while (to >= 0 && to < st->nvis && kind(st->vis[to]) == T_INFO) {
		to += to > st->focus ? 1 : -1;
	}
	if (to < 0 || to >= st->nvis) {
		return;
	}
	old = st->focus;
	st->focus = (UInt8)to;
	draw_field(old);
	draw_field(to);
}

static void
press_button(int id)
{
	switch (id) {
	case F_CLEAR:
		if (!cache_clear(&st->orig)) {
			set_head("Not enough memory, cache not cleared");
			draw_entry();
			break;
		}
		st->cache_used = 0;
		st->changed = true;
		set_head("Cache cleared");
		draw_entry();
		break;
	case F_MORE:
		more_fields();
		goto_page(P_MORE);
		break;
	case F_SAVE:
		save_entry();
		break;
	default:
		/* Done with the servers page. */
		entry_fields();
		st->focus = (UInt8)index_of(F_MORE);
		goto_page(P_ENTRY);
		break;
	}
}

static void
form_key(int k, char ch)
{
	int id, max, len;
	char *b;
	UInt8 *v;

	id = st->vis[st->focus];
	if (st->head[0] != 0 && k != S_NONE) {
		/* A note from the last action goes away on the next key. */
		st->head[0] = 0;
		if (st->page == P_ENTRY) {
			draw_entry();
		} else {
			draw_more();
		}
	}
	switch (k) {
	case S_ESC:
		if (st->page == P_MORE) {
			press_button(G_DONE);
		} else if (st->editing) {
			st->n = account_count();
			goto_page(P_LIST);
		} else {
			goto_page(P_INTRO);
		}
		return;
	case S_DOWN:
	case S_TAB:
		move_focus(st->focus + 1);
		return;
	case S_UP:
	case S_BTAB:
		move_focus(st->focus - 1);
		return;
	case S_ENTER:
		if (kind(id) == T_BUTTON) {
			press_button(id);
		} else {
			move_focus(st->focus + 1);
		}
		return;
	default:
		break;
	}
	if (kind(id) == T_CHOICE) {
		v = choice_val(id);
		if (k == S_RIGHT || (k == S_CHAR && ch == ' ')) {
			*v = (UInt8)((*v + 1) % choice_count(id));
		} else if (k == S_LEFT) {
			*v = (UInt8)((*v + choice_count(id) - 1) % choice_count(id));
		} else {
			return;
		}
		if (id == F_VIA) {
			/* The pairing rows come and go with Pollen. */
			entry_fields();
			st->focus = (UInt8)index_of(F_VIA);
			draw_page();
			return;
		}
		draw_field(st->focus);
		if (id == F_FS) {
			draw_field(index_of(F_NOTE));
		} else if (id == F_CACHE) {
			draw_field(index_of(F_CLEAR));
		}
		return;
	}
	if (kind(id) != T_TEXT) {
		return;
	}
	b = buffer(id, &max);
	len = (int)StrLen(b);
	if (id == F_PID && ch >= 'A' && ch <= 'Z') {
		ch = (char)(ch + 32);
	}
	if (k == S_BKSP) {
		if (len > 0) {
			b[len - 1] = 0;
			draw_field(st->focus);
		}
	} else if (k == S_CHAR && len < max && (ch != ' ' || id == F_PKEY)
		&& ((id != G_IPORT && id != G_HPORT) || (ch >= '0' && ch <= '9'))
		&& (id != F_PID || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')
			|| ch == '-'))
	{
		b[len] = ch;
		b[len + 1] = 0;
		draw_field(st->focus);
	} else {
		return;
	}
	if (id == F_PID) {
		draw_field(index_of(F_NOTE));
	}
}

static void
list_key(int k, char ch)
{
	if (k == S_ESC) {
		leave(st->shown);
		return;
	}
	if (k == S_UP && st->sel > 0) {
		st->sel --;
		draw_page();
	} else if (k == S_DOWN && st->sel + 1 < st->n) {
		st->sel ++;
		draw_page();
	} else if ((k == S_ENTER || ch == 'e' || ch == 'E') && st->n > 0
		&& (k == S_ENTER || k == S_CHAR))
	{
		open_entry(true, st->sel);
	} else if (k == S_CHAR && (ch == 'a' || ch == 'A')) {
		st->first_run = false;
		st->editing = false;
		st->idx = st->n;
		goto_page(P_INTRO);
	} else if (k == S_CHAR && (ch == 'd' || ch == 'D') && st->n > 0) {
		if (account_load(st->sel, &st->orig) == errNone) {
			goto_page(P_CONFIRM);
		}
	}
}

Boolean
setup_key(EventPtr e)
{
	char ch;
	int k;

	if (st == NULL) {
		return false;
	}
	ch = 0;
	k = map_key(e, &ch);
	if (k == S_NONE) {
		return !(e->data.keyDown.modifiers & commandKeyMask);
	}
	switch (st->page) {
	case P_INTRO:
		if (k == S_ENTER) {
			st->editing = false;
			open_entry(false, st->idx);
		} else if (k == S_ESC && !st->first_run) {
			st->n = account_count();
			goto_page(P_LIST);
		}
		break;
	case P_ENTRY:
	case P_MORE:
		form_key(k, ch);
		break;
	case P_FAIL:
		if (k == S_ENTER || k == S_ESC) {
			goto_page(P_ENTRY);
		}
		break;
	case P_LIST:
		list_key(k, ch);
		break;
	case P_CONFIRM:
		if (k == S_ENTER) {
			account_cache_delete(st->orig.address);
			account_delete(st->sel);
			st->changed = true;
			st->n = account_count();
			if (st->sel >= st->n && st->sel > 0) {
				st->sel --;
			}
			goto_page(P_LIST);
		} else if (k == S_ESC) {
			goto_page(P_LIST);
		}
		break;
	default:
		break;
	}
	return true;
}

/* Starting and stopping */

static Boolean
begin(void)
{
	if (st != NULL) {
		return true;
	}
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
	goto_page(P_INTRO);
}

void
setup_settings(void)
{
	UInt16 shown;

	shown = mail_account();
	mail_stop();
	if (!begin()) {
		mail_start(shown);
		mail_note("Not enough memory for settings", true);
		mail_draw();
		return;
	}
	st->shown = shown;
	st->n = account_count();
	st->sel = shown < st->n ? shown : 0;
	st->top = 0;
	goto_page(P_LIST);
}

Boolean
setup_active(void)
{
	return st != NULL;
}

void
setup_draw(void)
{
	if (st != NULL && st->page != P_TEST) {
		draw_page();
	}
}

void
setup_stop(void)
{
	if (st != NULL) {
		wipe_state();
		MemPtrFree(st);
		st = NULL;
	}
}
