/*
 * The message list and message view (see mailview.h), over the cache
 * (core/pm_cache): the list and opened messages come from it without
 * connecting, and the list syncs once at launch and on Shift-N.
 *
 * The keys (Gmail's) and the pen and menu are in mailkeys.c; this file
 * has the screens and what the keys do. The list, the label screen (its
 * folder opened with its cached list at once, then a sync) and the view
 * of a message, with reply, reply all and forward in compose.c. E
 * archives and # deletes on the list and in the view, which then shows
 * the next message. A server with no archive folder has no archive, and
 * one with no Trash deletes for good. Escape while a fetch is running
 * stops it (and drops the connection; the next action reconnects). The
 * folder open is kept per account across launches.
 *
 * Archive, delete, labels, read and unread go through the account's queue
 * (core/pm_queue): the cache changes at once, and they're sent at once if
 * connected, else when a connection is next opened, before the sync.
 *
 * All of it is drawn on MainForm, under its title tab (the folder, "Labels"
 * or "pMail"), with the buttons for the screen it's on along the bottom and
 * scroll arrows on the right: Get Mail, New and Labels on the list; Done,
 * Reply and the previous and next message on the view; Open and Cancel on
 * the labels. A tap on a row opens it. The menu (the Menu key or a tap on
 * the title) has the same commands, with the ones that don't apply hidden.
 *
 * Errors show on the title row, in the cache's and pm_err's words; the
 * details go to the "pMail Log" database. With no list yet they show on a
 * log screen. The password is never shown or logged.
 *
 * The network, cache and queue work is the mail engine's (core/pm_eng),
 * reached through px.h: in 68k on the Dana, in the ARM blob on OS 5.
 * What the screens show of it is in pm_eng_v.
 */
#include <PalmOS.h>
#include "lock.h"
#include "mailview.h"
#include "mailview_int.h"
#include "pMailRsc.h"
#include "account.h"
#include "applog.h"
#include "compose.h"
#include "plat_palm.h"
#include "progress.h"
#include "prefs.h"
#include "px.h"
#include "setup.h"
#include "pm_folders.h"
#include "pm_imap.h"
#include "pm_plat.h"
#include "pm_queue.h"
#include "pm_reply.h"

#define EXIT_MS      2000UL    /* each LOGOUT read or write when leaving */
#define SLEEP_MS     800UL     /* the close_notify, the far end's answer and the close before a sleep */

#define TEXT_MAX     PM_ENG_TEXT_MAX   /* decoded text kept for one message */
#define LINES_MAX    2000

/*
 * Screen: the title row (the form's tab and our notes), rows of text, the
 * buttons. In row units (layout.h) but TITLE_W, which is in standard pixels.
 */
#define SCR_W     (LAY_W * LAY_S)
#define HEAD_H    (13 * LAY_S)     /* the form's title line is under it */
#define TITLE_W   LAY_TITLE_W      /* longest title tab text */
#define TEXT_X    (3 * LAY_S)
#define TEXT_W    (SCR_W - 2 * TEXT_X)
#define HEAD_SPLIT LAY_HEAD_SPLIT  /* left part of the header row ends here */

/* List columns */
#define COL_MARK  (3 * LAY_S)
#define COL_FROM  LAY_COL_FROM
#define W_FROM    LAY_W_FROM
#define COL_SUBJ  LAY_COL_SUBJ
#define W_SUBJ    LAY_W_SUBJ
#define W_DATE    LAY_W_DATE

/* What the engine shows (core/pm_eng.h), as of the last px call. */
#define V  pm_eng_v

typedef struct {
	pm_account acct;
	pm_imap_hdr rowh;               /* a list row */
	pm_eng_acct eacct;              /* the account as the engine takes it */
} mail_state;

static mail_state *ms;
static char *text;              /* decoded body, Latin-1, LF line ends; the engine fills it */
static UInt16 *lines;           /* start of each wrapped line in text */

static Boolean active;
static Boolean quiet;           /* a failed connect is only logged (a queued change waits) */
static Boolean timed;           /* a timed check: a failure is a note on the title row */
static UInt32 synced_at;        /* ticks at the last sync, or when mail started */
static Boolean cache_ok;        /* the cache is open */
static Boolean loading;         /* a body fetch is running: the view's last row says so */
Boolean ready;                  /* buffers allocated and the account loaded */
int screen;
int nhdr, sel, ltop;            /* list */
static int cur;                 /* message open, index into the list */
int lsel;                       /* label screen: the selected folder */
static UInt32 textlen;
static UInt16 nlines, vtop;     /* view */
#define ERR_LINE 160   /* a log line with a folder name, an error text and its number */
char status[100];               /* right side of the list's header row */
Boolean status_err;             /* status is an error, shown across the header row */
static UInt16 acct_idx;         /* account shown */
UInt16 acct_n;                  /* accounts there are */
static UInt16 ndrafts;          /* drafts of the account shown */
static char form_title[40];     /* the title tab's text; FrmSetTitle keeps the pointer */
static int drawn_for = -1;      /* the screen the form's title and buttons are drawn for */
static UInt32 drawn_btns;       /* and the buttons shown (btn_mask) */
static UInt8 arrows_now;        /* scroll arrows shown: 1 up, 2 down, 0x80 set */
Boolean head_due;               /* the title row has a status cleared but still shown */
Coord view_h;                   /* a view row in row units, in the message font */

/* The label screen as a picker of a label to add to message pick_uid. */
static Boolean picking;
static unsigned long pick_uid;
static int pick_from;           /* the screen it came from, SCR_LIST or SCR_VIEW */
static int npick;
static UInt8 pick_idx[PM_FOLDERS_MAX];   /* the folders it offers, in V.folders */

static void draw_list(void);
static void to_main(void);
static void draw_view(void);
static void rows_update(int otop, int top, int osel, int at, rowmask more);
static rowmask rows_scroll(int from, int to, int by);
static void fmt_size(char *s, UInt32 n);
static UInt32 shown_bytes(void);

/* Drawing */

static void
erase(Coord x, Coord y, Coord w, Coord h)
{
	RectangleType r;

	r.topLeft.x = x;
	r.topLeft.y = y;
	r.extent.x = w;
	r.extent.y = h;
	lay_erase(&r);
}

/* s drawn to end at x + w, cut to w. */
static void
draw_right(const char *s, Coord x, Coord y, Coord w)
{
	Int16 len, tw;

	len = (Int16)StrLen(s);
	tw = lay_width(s, len);
	if (tw > w) {
		lay_trunc(s, len, x, y, w);
	} else {
		lay_chars(s, len, (Coord)(x + w - tw), y);
	}
}

/* Where the notes on the title row start, past the tab. */
static Coord
head_x(void)
{
	FntSetFont(boldFont);
	return (Coord)(lay_width(form_title, (Int16)StrLen(form_title)) + 16 * LAY_S);
}

/* The title row past the tab: left and right in plain, or an error in bold across it. */
static void
draw_head(const char *left, const char *right)
{
	Coord x, split;

	head_due = false;
	x = head_x();
	split = HEAD_SPLIT > x ? HEAD_SPLIT : x;
	erase(x, 0, SCR_W - x, HEAD_H);
	if (status_err && screen != SCR_LOG) {
		FntSetFont(boldFont);
		lay_trunc(status, (Int16)StrLen(status), x, 0, SCR_W - 2 - x);
	} else {
		FntSetFont(stdFont);
		if (x < HEAD_SPLIT - 6) {
			lay_trunc(left, (Int16)StrLen(left), x, 0, HEAD_SPLIT - 6 - x);
		}
		draw_right(right, split, 0, SCR_W - split - 2);
	}
}

/* A progress or status note over the right of the title row. */
static void
draw_status(const char *s)
{
	Coord split;

	split = HEAD_SPLIT > head_x() ? HEAD_SPLIT : head_x();
	erase(split, 0, SCR_W - split, HEAD_H);
	FntSetFont(stdFont);
	draw_right(s, split, 0, SCR_W - split - 2);
}

/* pm_palm_status lines ("Looking up ..."): logged, and on the log screen when it's up. */
static void
net_status(const char *msg)
{
	if (say_on_screen) {
		say(msg);
	} else {
		applog(msg);
	}
}

/* The progress dialog for work that waits on the network. */
static void
busy(const char *title)
{
	prog_begin(title);
}

/* Connection */

/*
 * Reports what failed. On the log screen it shows the error, the
 * server's text and any [ALERT]; with a list or message showing it goes
 * on the header row in plain words and the details to the log. The
 * engine has already dropped the connection if it can't go on.
 */
static void
fail(const char *what, int err)
{
	char s[40 + PM_IMAP_TEXT + PM_IMAP_CODE];
	Boolean log, online;

	log = screen == SCR_LOG;
	online = V.err_online != 0;
	StrPrintF(s, "%s: %s (%ld)", what, pm_err_text(err), (long)err);
	say(s);
	if (quiet) {
		/* Only a background send: what it was for is kept, and goes later. */
		applog("Not connected, it waits");
		return;
	}
	if (timed) {
		/* A timed check tries again next time. */
		StrPrintF(status, "Not checked: %s", pm_err_text(err));
		status_err = false;
		applog(status);
		head_refresh();
		return;
	}
	if (!log) {
		StrPrintF(status, "%s: %s", what, pm_err_text(err));
		if (online && V.text[0] != 0 && err != PM_ERR_CANCEL) {
			StrNCopy(status + StrLen(status), ": ",
				(Int16)(sizeof status - 1 - StrLen(status)));
			StrNCopy(status + StrLen(status), V.text,
				(Int16)(sizeof status - 1 - StrLen(status)));
		}
		status[sizeof status - 1] = 0;
		status_err = true;
		StrPrintF(s, "Header: %s", status);
		applog(s);
	}
	if (online && (V.code[0] != 0 || V.text[0] != 0)) {
		StrPrintF(s, "Server: %s%s%s%s", V.code[0] != 0 ? "[" : "", V.code,
			V.code[0] != 0 ? "] " : "", V.text);
		say(s);
	}
	if (online && V.alert[0] != 0) {
		StrPrintF(s, "Alert: %s", V.alert);
		say(s);
	}
	say_heap("after error");
	say_stack();
	applog("Failed");
	if (err != PM_ERR_CANCEL) {
		if (log) {
			StrPrintF(s, "%s: %s", what, pm_err_text(err));
		}
		prog_fail(log ? s : status);
	}
	if (log) {
		draw_status(nhdr > 0 ? "Enter connects again, Esc back to the list"
			: "Enter connects again");
	} else {
		head_refresh();
	}
}

/* Shows the error of an engine call that went to the network, if it has one to show. */
static int
shown(int err)
{
	if (screen != SCR_LOG) {
		say_on_screen = false;
	}
	if (err != PM_OK && (V.in_open || err != PM_ERR_CANCEL || V.what[0] != 0)) {
		fail(V.what, err);
	}
	return err;
}

/* The list's place after the cache may have dropped headers. */
static void
list_fix(void)
{
	nhdr = V.nhdr;
	if (sel >= nhdr) {
		sel = nhdr > 0 ? nhdr - 1 : 0;
	}
	if (cur >= nhdr) {
		cur = nhdr > 0 ? nhdr - 1 : 0;
	}
	if (ltop > sel) {
		ltop = sel;
	}
}

/*
 * Sends what's queued for uid now if there's a session (checked first if
 * it was idle, and opened again if it has gone); else it waits for the
 * next one. True if nothing for it is left waiting.
 */
static Boolean
queue_now(unsigned long uid)
{
	int err;

	if (!V.online) {
		return false;
	}
	busy("Sending changes");
	err = px_queue_now(uid);
	prog_end();
	list_fix();
	if (err != PM_OK) {
		return false;
	}
	return V.qfolder == 0;
}

/* Flags of the open folder in the label list, 0 if it isn't there. */
static int
folder_flags(void)
{
	int i;

	i = pm_folders_find(&V.folders, V.folder);
	return i >= 0 ? V.folders.b[i].flags : 0;
}

/* Is the open folder the archive (PM_BOX_ALL) or Trash (PM_BOX_TRASH)? Gmail's names if not listed yet. */
static Boolean
folder_is(int which)
{
	if (which == PM_BOX_ALL && V.specials) {
		return StrCompare(V.folder, V.allmail) == 0;
	}
	if (folder_flags() & (which == PM_BOX_ALL ? PM_BOX_ALL | PM_BOX_ARCHIVE : which)) {
		return true;
	}
	return StrCompare(V.folder, which == PM_BOX_ALL ? "[Gmail]/All Mail"
		: "[Gmail]/Trash") == 0;
}

/* List */

/* The address, with "(1 of 2)" when there are more accounts. */
static void
title_left(char *l)
{
	if (acct_n > 1) {
		StrPrintF(l, "%s (%lu of %lu)", ms->acct.address,
			(unsigned long)acct_idx + 1, (unsigned long)acct_n);
	} else {
		StrCopy(l, ms->acct.address);
	}
}

/* The title tab's text for screen scr: the folder, "Labels" or "pMail", cut to TITLE_W. */
static void
title_for(int scr, char *t)
{
	char f[PM_IMAP_BOX];
	Int16 w, n;
	Boolean fits;

	if (!ready || scr == SCR_LOG) {
		StrCopy(t, "pMail");
		return;
	}
	if (scr == SCR_LABELS) {
		StrCopy(t, "Labels");
		return;
	}
	pm_folders_show(V.folder, folder_flags(), V.folders.delim, f, sizeof f);
	FntSetFont(boldFont);
	w = TITLE_W;
	n = (Int16)StrLen(f);
	FntCharsInWidth(f, &w, &n, &fits);
	if (n > (Int16)sizeof form_title - 4) {
		n = (Int16)sizeof form_title - 4;
	}
	MemMove(t, f, n);
	t[n] = 0;
	if (n < (Int16)StrLen(f)) {
		StrCat(t, "...");
	}
}

/*
 * The buttons each screen shows; the scroll arrows go with all but the
 * log. With Action buttons on, the list's New and Labels and the view's
 * arrows are the copies placed to leave room for the icons.
 */
static const UInt16 btn_ids[] = {
	BtnGetMail, BtnNew, BtnLabels, BtnDone, BtnReply, BtnPrev, BtnNext,
	BtnScrUp, BtnScrDown, BtnNewA, BtnLabelsA, BtnPrevA, BtnNextA,
	BtnReplyPop, BtnMsgArchive, BtnMsgDelete
};
#define BTN_N  (sizeof btn_ids / sizeof btn_ids[0])

static Boolean
btn_on(int scr, UInt16 id, Boolean act)
{
	if (id == BtnScrUp || id == BtnScrDown) {
		return scr == SCR_LIST || scr == SCR_VIEW;
	}
	if (id == BtnMsgArchive) {
		return act && (scr == SCR_LIST || scr == SCR_VIEW) && can_archive();
	}
	if (id == BtnMsgDelete) {
		return act && (scr == SCR_LIST || scr == SCR_VIEW);
	}
	switch (scr) {
	case SCR_LIST:
		return id == BtnGetMail || id == (act ? BtnNewA : BtnNew)
			|| id == (act ? BtnLabelsA : BtnLabels);
	case SCR_VIEW:
		return id == BtnDone || id == (act ? BtnReplyPop : BtnReply)
			|| id == (act ? BtnPrevA : BtnPrev) || id == (act ? BtnNextA : BtnNext);
	default:
		return false;
	}
}

/* The buttons screen scr shows, a bit each in btn_ids order. */
static UInt32
btn_mask(int scr)
{
	UInt32 m;
	UInt16 i;
	Boolean act;

	act = prefs_action_buttons();
	m = 0;
	for (i = 0; i < BTN_N; i ++) {
		if (btn_on(scr, btn_ids[i], act)) {
			m |= 1UL << i;
		}
	}
	return m;
}

/*
 * Would chrome(scr) change the title or buttons, erasing the screen?
 * Partial drawing draws the whole screen instead when it would.
 */
static Boolean
chrome_due(int scr)
{
	FormPtr f;
	char t[sizeof form_title];

	f = FrmGetActiveForm();
	if (f == NULL || FrmGetFormId(f) != MainForm) {
		return false;
	}
	title_for(scr, t);
	return scr != drawn_for || btn_mask(scr) != drawn_btns || StrCompare(t, form_title) != 0;
}

/*
 * The form's title and buttons for screen scr, erasing the screen when
 * they change. Only while MainForm is the active form.
 */
static void
chrome(int scr)
{
	FormPtr f;
	char t[sizeof form_title];
	UInt16 i;
	UInt32 m;

	if (!chrome_due(scr)) {
		return;
	}
	f = FrmGetActiveForm();
	title_for(scr, t);
	m = btn_mask(scr);
	for (i = 0; i < BTN_N; i ++) {
		CtlSetUsable((ControlType *)FrmGetObjectPtr(f, FrmGetObjectIndex(f, btn_ids[i])),
			(m & (1UL << i)) != 0);
	}
	StrCopy(form_title, t);
	FrmSetTitle(f, form_title);
	WinEraseWindow();
	FrmDrawForm(f);
	drawn_for = scr;
	drawn_btns = m;
	arrows_now = 0;
}

/* The scroll arrows, black when there's more that way and grey and off when not. */
static void
arrows(Boolean up, Boolean down)
{
	FormPtr f;
	ControlType *c;
	UInt8 now;

	now = (UInt8)(0x80 | (up ? 1 : 0) | (down ? 2 : 0));
	f = FrmGetActiveForm();
	if (now == arrows_now || f == NULL || FrmGetFormId(f) != MainForm) {
		return;
	}
	arrows_now = now;
	c = (ControlType *)FrmGetObjectPtr(f, FrmGetObjectIndex(f, BtnScrUp));
	CtlSetLabel(c, up ? "\001" : "\003");
	CtlSetEnabled(c, up);
	c = (ControlType *)FrmGetObjectPtr(f, FrmGetObjectIndex(f, BtnScrDown));
	CtlSetLabel(c, down ? "\002" : "\004");
	CtlSetEnabled(c, down);
}

static void
list_head(void)
{
	char l[PM_IMAP_USER_MAX + 40], r[48];

	chrome(SCR_LIST);
	title_left(l);
	r[0] = 0;
	if (status[0] != 0) {
		StrNCopy(r, status, sizeof r - 1);
		r[sizeof r - 1] = 0;
	} else if (nhdr > 0) {
		StrPrintF(r, "%ld of %ld", (long)sel + 1, (long)nhdr);
		if (V.exists > (unsigned long)nhdr) {
			StrPrintF(r + StrLen(r), ", %lu in all", V.exists);
		}
		if (ndrafts > 0) {
			StrPrintF(r + StrLen(r), ", %lu draft%s", (unsigned long)ndrafts,
				ndrafts > 1 ? "s" : "");
		}
	}
	draw_head(l, r);
}

static void
view_head(void)
{
	char l[PM_IMAP_USER_MAX + 40], r[64], a[16], b[16];

	chrome(SCR_VIEW);
	title_left(l);
	if (status[0] != 0) {
		StrNCopy(r, status, sizeof r - 1);
		r[sizeof r - 1] = 0;
	} else {
		StrPrintF(r, "%ld of %ld", (long)cur + 1, (long)nhdr);
		if (V.more) {
			fmt_size(a, shown_bytes());
			fmt_size(b, V.body_size);
			StrPrintF(r + StrLen(r), ", %s of %s", a, b);
		}
	}
	draw_head(l, r);
}

/* The title row, or the whole screen when the form's title has to change. */
void
head_refresh(void)
{
	if (screen == SCR_LIST) {
		if (chrome_due(SCR_LIST)) {
			draw_list();
		} else {
			list_head();
		}
	} else if (screen == SCR_VIEW) {
		if (chrome_due(SCR_VIEW)) {
			draw_view();
		} else {
			view_head();
		}
	} else if (screen == SCR_LABELS) {
		labels_head();
	}
}

/*
 * "9 Dec 2026" as the Palm's date format has it, short enough for the
 * list: day and month this year ("12/9"), with the year otherwise
 * ("12/9/25"). buf has PM_IMAP_DATE bytes. d as it is if it can't be read.
 */
static const char *
date_fit(const char *d, char *buf)
{
	static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
	DateTimeType now;
	DateFormatType df;
	const char *p;
	char *q;
	Int16 day, mon, year;

	day = (Int16)StrAToI(d);
	p = StrChr(d, ' ');
	if (p == NULL || day < 1 || day > 31) {
		return d;
	}
	p ++;
	for (mon = 0; mon < 12 && StrNCompare(p, months + 3 * mon, 3) != 0; mon ++) {
	}
	p = StrChr(p, ' ');
	if (mon == 12 || p == NULL) {
		return d;
	}
	year = (Int16)StrAToI(p + 1);
	if (year < 1904 || year > 2031) {
		return d;
	}
	df = (DateFormatType)PrefGetPreference(prefDateFormat);
	if (df > dfYMDWithDashes) {
		df = dfDMYWithSlashes;   /* a long format: the short one in day, month order */
	}
	DateToAscii((UInt8)(mon + 1), (UInt8)day, (UInt16)year, df, buf);
	TimSecondsToDateTime(TimGetSeconds(), &now);
	if (year != now.year) {
		return buf;
	}
	/* This year: the two-digit year goes, from the front or the end. */
	if (df >= dfYMDWithSlashes) {
		q = buf;
		while (*q != 0 && *q >= '0' && *q <= '9') {
			q ++;
		}
		return *q != 0 ? q + 1 : buf;
	}
	q = buf + StrLen(buf);
	while (q > buf && q[-1] >= '0' && q[-1] <= '9') {
		q --;
	}
	if (q > buf) {
		q[-1] = 0;
	}
	return buf;
}

static void
draw_row(int i)
{
	RectangleType r;
	pm_imap_hdr *h;
	const char *subj;
	char date[PM_IMAP_DATE];
	Coord y;

	y = (Coord)(ROW_TOP + (i - ltop) * LIST_H);
	erase(0, y, SCR_W, LIST_H);
	h = &ms->rowh;
	if (px_hdr(i, h) != PM_OK) {
		return;
	}
	FntSetFont((h->flags & PM_IMAP_SEEN) ? stdFont : boldFont);
	if (!(h->flags & PM_IMAP_SEEN)) {
		lay_char(0x95, COL_MARK, y);   /* bullet */
	}
	subj = h->subject[0] != 0 ? h->subject : "(no subject)";
	if (LAY_TWO) {
		/* From and the date, the subject under them, a faint line along the bottom. */
		lay_trunc(h->from, (Int16)StrLen(h->from), COL_FROM, y,
			(Coord)(SCR_W - COL_FROM - W_DATE - 6 * LAY_S));
		lay_trunc(subj, (Int16)StrLen(subj), COL_FROM, (Coord)(y + ROW_H),
			(Coord)(SCR_W - COL_FROM - 3 * LAY_S));
		lay_sep(0, (Coord)(SCR_W - 1), (Coord)(y + LIST_H - 1));
	} else {
		lay_trunc(h->from, (Int16)StrLen(h->from), COL_FROM, y, W_FROM);
		lay_trunc(subj, (Int16)StrLen(subj), COL_SUBJ, y, W_SUBJ);
	}
	draw_right(date_fit(h->date, date), SCR_W - W_DATE - 3 * LAY_S, y, W_DATE);
	if (i == sel) {
		r.topLeft.x = 0;
		r.topLeft.y = y;
		r.extent.x = SCR_W;
		r.extent.y = LIST_H;
		lay_invert(&r);
	}
}

static void
draw_list(void)
{
	int i;

	list_head();
	erase(0, ROW_TOP, SCR_W, LIST_ROWS * LIST_H);
	arrows(ltop > 0, ltop + LIST_ROWS < nhdr);
	if (nhdr == 0) {
		FntSetFont(stdFont);
		lay_chars("No messages", 11, TEXT_X, ROW_TOP);
		return;
	}
	for (i = ltop; i < nhdr && i < ltop + LIST_ROWS; i ++) {
		draw_row(i);
	}
}

/* Selects row to, scrolling the list to show it. */
static void
list_select(int to)
{
	if (to < 0) {
		to = 0;
	}
	if (to >= nhdr) {
		to = nhdr - 1;
	}
	sel = to;
	if (sel < ltop) {
		ltop = sel;
	} else if (sel >= ltop + LIST_ROWS) {
		ltop = sel - LIST_ROWS + 1;
	}
}

/* The list after the top was otop and the selection osel: only the rows that change. */
void
list_shown(int otop, int osel)
{
	if (drawn_for != SCR_LIST || chrome_due(SCR_LIST)) {
		draw_list();
		return;
	}
	list_head();
	arrows(ltop > 0, ltop + LIST_ROWS < nhdr);
	rows_update(otop, ltop, osel, sel, 0);
}

void
list_move(int to)
{
	int otop, osel;

	if (nhdr == 0) {
		return;
	}
	otop = ltop;
	osel = sel;
	list_select(to);
	list_shown(otop, osel);
}

/* Connects if needed, then fetches what's new into the cache and shows the list. */
void
reload(void)
{
	Boolean was_list;
	int err, n;

	busy("Getting mail");
	err = shown(px_sync());
	prog_end();
	synced_at = TimGetTicks();
	list_fix();
	if (err != PM_OK) {
		return;
	}
	n = V.newn;
	say_heap("with the list");
	say_stack();

	status[0] = 0;
	status_err = false;
	if (V.alert[0] != 0) {
		StrPrintF(status, "Alert: %s", V.alert);
	} else if (V.note[0] != 0) {
		StrNCopy(status, V.note, sizeof status - 1);
		status[sizeof status - 1] = 0;
	} else if (n > 0) {
		StrPrintF(status, "%ld new", (long)n);
	}
	/* Keep the same message selected when new ones came in above it. */
	was_list = screen == SCR_LIST;
	if (was_list && sel > 0 && n > 0 && n < PM_ENG_PAGE) {
		ltop += n;
		list_select(sel + n);
	} else {
		sel = 0;
		ltop = 0;
	}
	screen = SCR_LIST;
	to_main();
	say_on_screen = false;
	draw_list();
	applog("Showing list");
}

/* A timed check (Check for mail) */

/* Ticks between checks: minutes, or seconds under the debug record's override. */
static UInt32
check_ticks(void)
{
	return (UInt32)prefs.check_min * (pm_palm_debug_check_secs != 0
		? pm_palm_debug_check_secs : 60) * SysTicksPerSecond();
}

/*
 * Only on the list or the view with nothing over them: no menu, dialog,
 * compose, settings, lock form or progress dialog.
 */
static Boolean
check_now_ok(void)
{
	FormPtr f;

	if (!active || !ready || !cache_ok || loading || prog_busy() || compose_active()
		|| lock_due() || (screen != SCR_LIST && screen != SCR_VIEW))
	{
		return false;
	}
	f = FrmGetActiveForm();
	return f != NULL && FrmGetFormId(f) == MainForm
		&& WinGetActiveWindow() == FrmGetWindowHandle(f);
}

Int32
mail_check_wait(void)
{
	UInt32 t, wait;

	if (prefs.check_min == 0 || !check_now_ok()) {
		return evtWaitForever;
	}
	wait = check_ticks();
	t = TimGetTicks() - synced_at;
	return t >= wait ? 1 : (Int32)(wait - t);
}

/*
 * When it's due, the same sync as Get Mail, quietly: the progress dialog
 * only past half a second, a failure as a note on the title row. New
 * messages come in at the top with the rows moved down as one piece and
 * the selection kept on the same message.
 */
void
mail_check_tick(void)
{
	int err, n, otop;
	Boolean whole;
	char s[40];

	if (mail_check_wait() != 1) {
		return;
	}
	applog("Timed check");
	timed = true;
	busy("Getting mail");
	err = shown(px_sync());
	prog_end();
	timed = false;
	synced_at = TimGetTicks();
	otop = ltop;
	whole = nhdr == 0;
	list_fix();
	if (err != PM_OK) {
		return;
	}
	n = V.newn;
	StrPrintF(s, "Timed check: %ld new", (long)n);
	applog(s);
	status[0] = 0;
	status_err = false;
	if (V.alert[0] != 0) {
		StrPrintF(status, "Alert: %s", V.alert);
	} else if (V.note[0] != 0) {
		StrNCopy(status, V.note, sizeof status - 1);
		status[sizeof status - 1] = 0;
	} else if (n > 0) {
		StrPrintF(status, "%ld new", (long)n);
	}
	if (n > 0 && n < PM_ENG_PAGE) {
		sel += n;
		cur += n;
		if (ltop > 0) {
			ltop += n;
		}
		list_select(sel);
	} else if (n > 0) {
		sel = ltop = cur = 0;
		whole = true;
	}
	if (screen != SCR_LIST) {
		head_refresh();
	} else if (whole || drawn_for != SCR_LIST || chrome_due(SCR_LIST)) {
		draw_list();
	} else {
		list_head();
		arrows(ltop > 0, ltop + LIST_ROWS < nhdr);
		if (n > 0) {
			/* In the new numbering the old top row is otop + n. */
			rows_update(otop + n, ltop, sel, sel, 0);
		}
	}
}

/* Message view */

/* The row height for the Message font. */
static void
view_measure(void)
{
	FontID old;

	old = FntSetFont(prefs_font());
	view_h = lay_line_h();
	FntSetFont(old);
}

static void
wrap(void)
{
	UInt32 pos;
	UInt16 n;

	FntSetFont(prefs_font());
	nlines = 0;
	pos = 0;
	while (pos < textlen && nlines < LINES_MAX) {
		lines[nlines ++] = (UInt16)pos;
		n = lay_wrap(text + pos, TEXT_W);
		if (n == 0) {
			n = 1;
		}
		pos += n;
	}
}

static void
fmt_size(char *s, UInt32 n)
{
	if (n < 1024) {
		StrPrintF(s, "%lu bytes", (unsigned long)n);
	} else {
		StrPrintF(s, "%lu KB", (unsigned long)((n + 512) / 1024));
	}
}

static Boolean
has_footer(void)
{
	return !V.has_text || V.more;
}

/*
 * Rows for To and Cc, if the reply fields came: one, or on a narrow
 * screen one each when there are both.
 */
static UInt16
tocc_rows(void)
{
	if (!V.env_have || (V.to[0] == 0 && V.cc[0] == 0)) {
		return 0;
	}
	return !LAY_WIDE && V.to[0] != 0 && V.cc[0] != 0 ? 2 : 1;
}

/* Rows above the text: from and date, To and Cc, subject, attachments if any. */
static UInt16
hdr_rows(void)
{
	return (UInt16)(2 + tocc_rows() + (V.att[0] != 0));
}

/* "To: ..." or "Cc: ..." cut to w. */
static void
draw_list_field(const char *name, const char *v, Coord x, Coord y, Coord w)
{
	char s[PM_ENV_LIST + 8];

	StrPrintF(s, "%s: %s", name, v);
	lay_trunc(s, (Int16)StrLen(s), x, y, w);
}

/* Rows in the view: the header block, the text, then the footer. */
static UInt16
view_rows(void)
{
	return (UInt16)(hdr_rows() + nlines + has_footer());
}

/* Bytes as sent shown so far; a cut cached body counts its text instead. */
static UInt32
shown_bytes(void)
{
	return V.restart ? textlen : V.body_offset;
}

/* No room left for another fetch (the fetch needs PM_TEXTDEC_OUT + 1). */
static Boolean
text_full(void)
{
	return TEXT_MAX - textlen <= PM_TEXTDEC_OUT + 1;
}

static void
view_row(UInt16 i, Coord y)
{
	char s[PM_IMAP_SUBJ + 20], a[16], d[PM_IMAP_DATE];
	UInt32 start, end;

	erase(0, y, SCR_W, VIEW_H);
	if (i < hdr_rows()) {
		pm_imap_hdr *h = &V.cur;
		const char *v;

		FntSetFont(prefs_font());
		if (tocc_rows() == 2 && (i == 1 || i == 2)) {
			draw_list_field(i == 1 ? "To" : "Cc", i == 1 ? V.to : V.cc, TEXT_X, y, TEXT_W);
			return;
		}
		/* Rows past From as if To and Cc had one: 1 To and Cc, 2 subject, 3 attachments. */
		if (i > 0) {
			i = (UInt16)(i + 1 - tocc_rows());
		}
		if (i == 1) {
			if (V.to[0] != 0 && V.cc[0] != 0) {
				draw_list_field("To", V.to, TEXT_X, y, TEXT_W / 2 - 8);
				draw_list_field("Cc", V.cc, (Coord)(TEXT_X + TEXT_W / 2), y, TEXT_W / 2);
			} else if (V.to[0] != 0) {
				draw_list_field("To", V.to, TEXT_X, y, TEXT_W);
			} else {
				draw_list_field("Cc", V.cc, TEXT_X, y, TEXT_W);
			}
			return;
		}
		if (i == 0) {
			StrPrintF(s, "From: %s", h->from);
			FntSetFont(prefs_bold());
			lay_trunc(s, (Int16)StrLen(s), TEXT_X, y, TEXT_W - W_DATE - 10 * LAY_S);
			FntSetFont(prefs_font());
			draw_right(date_fit(h->date, d), SCR_W - W_DATE - 3 * LAY_S, y, W_DATE);
		} else if (i == 2) {
			v = h->subject[0] != 0 ? h->subject : "(no subject)";
			StrPrintF(s, "Subject: %s", v);
			FntSetFont(prefs_font());
			lay_trunc(s, (Int16)StrLen(s), TEXT_X, y, TEXT_W);
		} else {
			FntSetFont(prefs_bold());
			lay_trunc(V.att, (Int16)StrLen(V.att), TEXT_X, y, TEXT_W);
		}
		return;
	}
	i = (UInt16)(i - hdr_rows());
	FntSetFont(prefs_font());
	if (i < nlines) {
		start = lines[i];
		end = i + 1 < nlines ? lines[i + 1] : textlen;
		while (end > start && (text[end - 1] == '\n' || text[end - 1] == ' ')) {
			end --;
		}
		lay_trunc(text + start, (Int16)(end - start), TEXT_X, y, TEXT_W);
		return;
	}
	FntSetFont(prefs_bold());
	if (loading) {
		StrCopy(s, "Loading...");
	} else if (!V.has_text) {
		StrCopy(s, "No text in this message");
	} else if (text_full()) {
		fmt_size(a, shown_bytes());
		StrPrintF(s, "Cut off at %s, the limit for one message", a);
	} else {
		/* A link: a tap, Space at the end or the 5-way centre loads the rest. */
		/* A cut cached body starts its part again, so there's no count for it. */
		if (V.restart || V.body_size <= shown_bytes()) {
			StrCopy(s, "Load the rest");
		} else {
			fmt_size(a, V.body_size - shown_bytes());
			StrPrintF(s, "Load the rest (%s more)", a);
		}
		WinSetUnderlineMode(solidUnderline);
		lay_trunc(s, (Int16)StrLen(s), TEXT_X, y, TEXT_W);
		WinSetUnderlineMode(noUnderline);
		return;
	}
	lay_trunc(s, (Int16)StrLen(s), TEXT_X, y, TEXT_W);
}

static void
draw_view(void)
{
	UInt16 i, n;

	view_head();
	erase(0, ROW_TOP, SCR_W, VIEW_ROWS * VIEW_H);
	n = view_rows();
	arrows(vtop > 0, vtop + VIEW_ROWS < n);
	for (i = 0; i < VIEW_ROWS && vtop + i < n; i ++) {
		view_row((UInt16)(vtop + i), (Coord)(ROW_TOP + i * VIEW_H));
	}
}

void
view_scroll(int by)
{
	int top, max, otop;

	max = (int)view_rows() - VIEW_ROWS;
	if (max < 0) {
		max = 0;
	}
	top = (int)vtop + by;
	if (top > max) {
		top = max;
	}
	if (top < 0) {
		top = 0;
	}
	if (drawn_for != SCR_VIEW || chrome_due(SCR_VIEW)) {
		vtop = (UInt16)top;
		draw_view();
		return;
	}
	if (head_due) {
		view_head();
	}
	if (top != vtop) {
		otop = vtop;
		vtop = (UInt16)top;
		arrows(vtop > 0, vtop + VIEW_ROWS < view_rows());
		rows_update(otop, vtop, -1, -1, 0);
	}
}

static void
say_showing(void)
{
	char s[40 + PM_IMAP_SUBJ];

	say_heap("with the message");
	say_stack();
	StrPrintF(s, "Showing uid %lu, %lu rows: %s", V.cur.uid,
		(unsigned long)view_rows(), V.cur.subject);
	applog(s);
}

/* The form for the list, view and log screens, when the label form is up. */
static void
to_main(void)
{
	if (labels_form_active()) {
		form_swap(MainForm);
		drawn_for = -1;
		keys_menu_reset();
	}
	picking = false;
}

/* Shows the list again, at the row last on screen. */
void
back_to_list(void)
{
	screen = SCR_LIST;
	to_main();
	say_on_screen = false;
	draw_list();
	applog("Showing list");
}

/* The open message is read: in the list now, and on the server now or when next connected. */
static void
mark_seen(void)
{
	char s[ERR_LINE];
	int err;

	if (V.cur.flags & PM_IMAP_SEEN) {
		return;
	}
	err = px_change(PM_Q_SEEN, V.cur.uid);
	list_fix();
	if (err != PM_OK) {
		StrPrintF(s, "Mark read not kept: %s (%ld)", pm_err_text(err), (long)err);
		say(s);
		return;
	}
	queue_now(V.cur.uid);
}

/* The view of the message the engine has open, from the cache or just fetched. */
static void
show_msg(void)
{
	textlen = V.textlen;
	screen = SCR_VIEW;
	say_on_screen = false;
	wrap();
	if (!prefs.no_mark) {
		mark_seen();
	}
	draw_view();
	say_showing();
}

void
open_msg(int i)
{
	int err;

	if (i < 0 || i >= nhdr) {
		return;
	}
	cur = i;
	list_select(i);
	nlines = 0;
	vtop = 0;

	/* Cached: no connection needed. */
	err = px_open(i);
	if (err == PM_OK) {
		show_msg();
		return;
	}
	if (err != PM_ERR_NOENT) {
		return;
	}
	textlen = 0;
	screen = SCR_VIEW;
	say_on_screen = false;
	loading = true;
	draw_view();

	busy("Opening the message");
	err = shown(px_fetch());
	prog_end();
	loading = false;
	list_fix();
	if (err != PM_OK) {
		textlen = 0;
		back_to_list();
		return;
	}
	show_msg();
}

/* Loads the rest of the body, as much as text has room for. */
void
load_rest(void)
{
	int err;

	if (!V.has_text || !V.more) {
		return;
	}
	if (text_full()) {
		draw_status("No room for more");
		return;
	}
	busy("Loading the rest");
	loading = true;
	draw_view();
	prog_redraw();
	err = shown(px_rest());
	prog_end();
	loading = false;
	list_fix();
	textlen = V.textlen;
	if (err != PM_OK) {
		if (screen == SCR_VIEW) {
			draw_view();
		}
		return;
	}
	wrap();
	draw_view();
	say_showing();
}

/* Is the open message cut off, with the rest still to load? */
Boolean
view_more(void)
{
	return V.has_text && V.more;
}

/* The screen row of the "Load the rest" line, or -1 when it isn't on screen. */
int
view_rest_row(void)
{
	int r;

	if (screen != SCR_VIEW || loading || !view_more() || text_full()) {
		return -1;
	}
	r = (int)view_rows() - 1 - (int)vtop;
	return r >= 0 && r < (int)VIEW_ROWS ? r : -1;
}

/* The next (older, by 1) or previous message in the list. */
void
view_step(int by)
{
	int to;

	to = cur + by;
	if (to < 0 || to >= nhdr) {
		StrCopy(status, by > 0 ? "No older messages" : "No newer messages");
		status_err = false;
		head_refresh();
		return;
	}
	open_msg(to);
}

/* Space in the view: a page, or at the end of a cut message the rest. */
void
view_space(void)
{
	if (vtop + VIEW_ROWS >= view_rows() && V.has_text && V.more) {
		load_rest();
	} else {
		view_scroll(VIEW_ROWS - 1);
	}
}

/* Archive and delete */

/*
 * Can the server archive? What the session found, else the kept list:
 * \Archive or All Mail, or not listed yet (the queue gives it up if not).
 */
Boolean
can_archive(void)
{
	int i;

	if (V.specials) {
		return V.allmail[0] != 0;
	}
	if (V.folders.n <= 1) {
		return true;
	}
	for (i = 0; i < V.folders.n; i ++) {
		if (V.folders.b[i].flags & (PM_BOX_ARCHIVE | PM_BOX_ALL)) {
			return true;
		}
	}
	return false;
}

/*
 * Deletes (moves to Trash) or archives message uid: out of the cache and
 * the list at once, through the queue, sent now if connected. False if it
 * couldn't be queued, which the header row says.
 */
static Boolean
remove_msg(int op, unsigned long uid)
{
	char s[ERR_LINE];
	const char *what;
	int err, waiting;
	Boolean sent;

	what = op == PM_Q_TRASH ? "Deleted" : "Archived";
	if (op == PM_Q_ARCHIVE && !can_archive()) {
		StrCopy(status, "This server has no archive folder");
		applog(status);
		status_err = false;
		head_refresh();
		return false;
	}
	/* Gmail has nothing to do for these; deleting forever is left out. */
	if (folder_is(op == PM_Q_TRASH ? PM_BOX_TRASH : PM_BOX_ALL)) {
		StrCopy(status, op == PM_Q_TRASH ? "Already in Trash" : "Already archived");
		status_err = false;
		head_refresh();
		return false;
	}
	if (op == PM_Q_TRASH && prefs.confirm && !confirm_delete()) {
		applog("Delete not confirmed");
		return false;
	}
	err = px_change(op, uid);
	list_fix();
	if (err != PM_OK) {
		StrPrintF(s, "%s uid %lu not queued: %s (%ld)", what, uid, pm_err_text(err),
			(long)err);
		say(s);
		StrCopy(status, err == PM_ERR_NOMEM ? "Too many changes waiting, get mail first"
			: op == PM_Q_TRASH ? "Storage full, not deleted. Make the cache smaller in Accounts"
			: "Storage full, not archived. Make the cache smaller in Accounts");
		status_err = true;
		head_refresh();
		return false;
	}
	sent = queue_now(uid);
	waiting = V.qfolder;
	StrPrintF(s, "%s uid %lu, %s, %ld waiting, %ld in the list", what, uid,
		sent ? "sent" : "queued", (long)waiting, (long)nhdr);
	say(s);
	if (waiting > 0) {
		StrPrintF(status, "%s, %ld change%s to send", what, (long)waiting,
			waiting > 1 ? "s" : "");
	} else {
		StrCopy(status, what);
	}
	status_err = false;
	return true;
}

/* E or # on the list: the selected message. */
void
list_remove(int op)
{
	int otop, r;
	rowmask m;

	if (nhdr == 0 || px_hdr(sel, &ms->rowh) != PM_OK
		|| !remove_msg(op, ms->rowh.uid))
	{
		return;
	}
	otop = ltop;
	r = sel - ltop;
	if (nhdr == 0) {
		sel = ltop = 0;
	} else {
		list_select(sel);
		if (ltop > 0 && ltop + LIST_ROWS > nhdr) {
			ltop = nhdr > LIST_ROWS ? nhdr - LIST_ROWS : 0;
		}
	}
	/* The rows below the gap move up into it, or those above it down. */
	if (nhdr == 0 || drawn_for != SCR_LIST || chrome_due(SCR_LIST)
		|| (ltop != otop && ltop != otop - 1))
	{
		draw_list();
		return;
	}
	m = ltop == otop ? rows_scroll(r, LIST_ROWS, 1) : rows_scroll(0, r + 1, -1);
	list_head();
	arrows(ltop > 0, ltop + LIST_ROWS < nhdr);
	rows_update(ltop, ltop, -1, -1, m | ((rowmask)1 << (sel - ltop)));
}

/*
 * E or # in the view: the open message, then the next (older) one. Back
 * to the list when there's none, or when it isn't cached and there's no
 * connection.
 */
void
view_remove(int op)
{
	if (!remove_msg(op, V.cur.uid)) {
		return;
	}
	if (cur < nhdr && px_hdr(cur, &ms->rowh) == PM_OK
		&& (V.online || px_has_body(ms->rowh.uid)))
	{
		open_msg(cur);
		return;
	}
	sel = cur < nhdr ? cur : nhdr - 1;
	if (sel < 0) {
		sel = 0;
	}
	ltop = 0;
	list_select(sel);
	back_to_list();
}

/*
 * Shift-I and Shift-U: the selected message on the list, or the open one,
 * read or unread, through the queue like reading it.
 */
void
mark_read(Boolean read)
{
	pm_imap_hdr *h;
	char s[ERR_LINE];
	unsigned long uid;
	int err;

	if (screen == SCR_VIEW) {
		h = &V.cur;
	} else if (screen == SCR_LIST && nhdr > 0
		&& px_hdr(sel, &ms->rowh) == PM_OK)
	{
		h = &ms->rowh;
	} else {
		return;
	}
	uid = h->uid;
	if (((h->flags & PM_IMAP_SEEN) != 0) != read) {
		err = px_change(read ? PM_Q_SEEN : PM_Q_UNSEEN, uid);
		list_fix();
		if (err != PM_OK) {
			StrPrintF(s, "Mark %s not kept: %s (%ld)", read ? "read" : "unread",
				pm_err_text(err), (long)err);
			say(s);
			StrCopy(status, err == PM_ERR_NOMEM ? "Too many changes waiting, get mail first"
				: "Storage full, not marked. Make the cache smaller in Accounts");
			status_err = true;
			head_refresh();
			return;
		}
		if (screen == SCR_LIST && drawn_for == SCR_LIST) {
			rows_update(ltop, ltop, -1, -1, (rowmask)1 << (sel - ltop));
		}
		StrPrintF(s, "Marked uid %lu %s", uid, read ? "read" : "unread");
		applog(s);
		queue_now(uid);
	}
	StrCopy(status, read ? "Marked read" : "Marked unread");
	status_err = false;
	head_refresh();
}

/* Label screen */

void
labels_head(void)
{
	char l[PM_IMAP_USER_MAX + 40], r[48];

	StrCopy(form_title, picking ? "Label as" : "Labels");
	title_left(l);
	if (status[0] != 0) {
		StrNCopy(r, status, sizeof r - 1);
		r[sizeof r - 1] = 0;
	} else {
		StrPrintF(r, "%ld of %ld", (long)lsel + 1, (long)labels_n());
	}
	draw_head(l, r);
}

/* Row i of the label list for the Palm list on LabelsForm. */
void
labels_row(int i, char *name, UInt16 max, Boolean *is_open, int *waiting)
{
	const pm_imap_box *b;

	if (picking) {
		b = &V.folders.b[pick_idx[i]];
		*is_open = false;
		*waiting = 0;
	} else {
		b = &V.folders.b[i];
		*is_open = StrCompare(b->name, V.folder) == 0;
		*waiting = V.qwait[i];
	}
	pm_folders_show(b->name, b->flags, V.folders.delim, name, max);
}

/* Partial drawing */

/* Screen row r of the screen shown, erased past its end. */
static void
draw_at(int r)
{
	Coord y;

	y = (Coord)(ROW_TOP + r * SCR_ROW_H);
	if (screen == SCR_LIST && ltop + r < nhdr) {
		draw_row(ltop + r);
	} else if (screen == SCR_VIEW && vtop + r < view_rows()) {
		view_row((UInt16)(vtop + r), y);
	} else {
		erase(0, y, SCR_W, SCR_ROW_H);
	}
}

static void
invert_at(int r)
{
	RectangleType b;

	b.topLeft.x = 0;
	b.topLeft.y = (Coord)(ROW_TOP + r * SCR_ROW_H);
	b.extent.x = SCR_W;
	b.extent.y = SCR_ROW_H;
	lay_invert(&b);
}

/*
 * Moves screen rows from to to - 1 up by rows (down when by is negative)
 * with WinScrollRectangle. Gives the rows left empty, one bit a row.
 */
static rowmask
rows_scroll(int from, int to, int by)
{
	RectangleType r, v;
	int a, n;

	a = by < 0 ? -by : by;
	n = to - from;
	if (a == 0 || n <= 0) {
		return 0;
	}
	if (a >= n) {
		return (((rowmask)1 << n) - 1) << from;
	}
	r.topLeft.x = 0;
	r.topLeft.y = (Coord)(ROW_TOP + from * SCR_ROW_H);
	r.extent.x = SCR_W;
	r.extent.y = (Coord)(n * SCR_ROW_H);
	lay_scroll(&r, by > 0 ? winUp : winDown, (Coord)(a * SCR_ROW_H), &v);
	return (((rowmask)1 << a) - 1) << (by > 0 ? to - a : from);
}

/*
 * The rows after the top went from otop to top and the highlight from
 * osel to at (-1 for none): scrolls the rows still in view, draws those
 * that came into view and the rows in more, and inverts the old and new
 * highlight where they weren't drawn.
 */
static void
rows_update(int otop, int top, int osel, int at, rowmask more)
{
	rowmask m;
	int r;

	m = more | rows_scroll(0, SCR_ROWS, top - otop);
	if (osel != at) {
		r = osel - top;
		if (osel >= 0 && r >= 0 && r < SCR_ROWS && !(m & ((rowmask)1 << r))) {
			invert_at(r);
		}
		r = at - top;
		if (at >= 0 && r >= 0 && r < SCR_ROWS && !(m & ((rowmask)1 << r))) {
			invert_at(r);
		}
	}
	for (r = 0; r < SCR_ROWS; r ++) {
		if (m & ((rowmask)1 << r)) {
			draw_at(r);
		}
	}
}

/*
 * Test only (the debug record's PM_PALM_DEBUG_DRAW, key Z): times 10 whole
 * redraws of the rows against 10 one-row moves, then puts the rows back
 * where they were and draws the screen whole, so a test can compare it
 * with what was on the screen before.
 */
void
draw_test(void)
{
	UInt32 t0, t1, t2, tps;
	int k, by, at[2];
	UInt16 vt;
	char s[80];

	if (!ready || screen == SCR_LOG || screen == SCR_LABELS) {
		return;
	}
	at[0] = sel;
	at[1] = ltop;
	vt = vtop;
	t0 = TimGetTicks();
	for (k = 0; k < 10; k ++) {
		if (screen == SCR_LIST) {
			draw_list();
		} else if (screen == SCR_VIEW) {
			draw_view();
		}
	}
	t1 = TimGetTicks();
	by = (screen == SCR_LIST ? sel : vtop) > 0 ? -1 : 1;
	for (k = 0; k < 10; k ++, by = -by) {
		if (screen == SCR_LIST) {
			list_move(sel + by);
		} else if (screen == SCR_VIEW) {
			view_scroll(by);
		}
	}
	t2 = TimGetTicks();
	tps = SysTicksPerSecond();
	StrPrintF(s, "Draw test: 10 whole %lu ms, 10 moves %lu ms",
		(unsigned long)((t1 - t0) * 1000UL / tps), (unsigned long)((t2 - t1) * 1000UL / tps));
	applog(s);
	sel = at[0];
	ltop = at[1];
	vtop = vt;
	mail_draw();
}

/* The labels a message can be given: not Inbox, the system folders or the one open. */
static void
pick_build(void)
{
	const pm_imap_box *b;
	int i;

	npick = 0;
	for (i = 0; i < V.folders.n; i ++) {
		b = &V.folders.b[i];
		if (b->flags == 0 && !pm_folders_is_inbox(b->name)
			&& StrCompare(b->name, V.folder) != 0)
		{
			pick_idx[npick ++] = (UInt8)i;
		}
	}
}

/* G then L: the labels, with the open folder selected. */
void
labels_show(void)
{
	Boolean was;
	int i;

	screen = SCR_LABELS;
	say_on_screen = false;
	was = picking;
	picking = false;
	i = pm_folders_find(&V.folders, V.folder);
	lsel = i >= 0 ? i : 0;
	if (was) {
		/* The picker's form shows the labels now. */
		labels_reset();
		labels_move(lsel);
	} else {
		labels_enter();
	}
	applog("Showing labels");
}

/* Shift-N on the labels: LIST again (connecting if need be, which lists too). */
void
labels_refresh(void)
{
	busy("Getting the labels");
	shown(px_labels());
	prog_end();
	if (picking) {
		pick_build();
	}
	if (screen == SCR_LABELS) {
		labels_reset();
	}
}

/* The folder's cached list at once, then a sync. */
static void
open_folder(const char *name)
{
	int err;

	if (StrCompare(name, V.folder) == 0) {
		back_to_list();
		return;
	}
	err = px_folder(name);
	list_fix();
	if (err != PM_OK) {
		StrCopy(status, "Cache can't be opened");
		status_err = true;
		head_refresh();
		return;
	}
	sel = 0;
	ltop = 0;
	status[0] = 0;
	status_err = false;
	back_to_list();
	reload();
}

/* Enter on the labels: the one selected. */
/* Folders on the label screen. */
int
labels_n(void)
{
	return picking ? npick : V.folders.n;
}

Boolean
labels_picking(void)
{
	return picking;
}

/* Cancel or Escape on the labels: back to the list, or where the picker came from. */
void
labels_back(void)
{
	if (picking && pick_from == SCR_VIEW) {
		screen = SCR_VIEW;
		to_main();
		mail_draw();
		applog("Showing message");
		return;
	}
	back_to_list();
}

/* A label picked: added to the message through the queue, sent now if connected. */
static void
label_add(int k)
{
	char name[PM_IMAP_BOX], show[PM_IMAP_BOX], s[ERR_LINE];
	unsigned long uid;
	int err, waiting;
	Boolean sent;

	uid = pick_uid;
	StrCopy(name, V.folders.b[k].name);
	pm_folders_show(name, V.folders.b[k].flags, V.folders.delim, show, sizeof show);
	labels_back();
	err = px_label(uid, name);
	list_fix();
	if (err != PM_OK) {
		StrPrintF(s, "Label uid %lu not queued: %s (%ld)", uid, pm_err_text(err), (long)err);
		say(s);
		StrCopy(status, err == PM_ERR_NOMEM ? "Too many changes waiting, get mail first"
			: "Storage full, not labelled. Make the cache smaller in Accounts");
		status_err = true;
		head_refresh();
		return;
	}
	waiting = V.qfolder;
	queue_now(uid);
	/* Sent when it left the queue; the count is of all waiting. */
	sent = V.qfolder < waiting;
	waiting = V.qfolder;
	StrPrintF(s, "Labelled uid %lu %s, %s, %ld waiting", uid, name,
		sent ? "sent" : "queued", (long)waiting);
	say(s);
	if (!sent) {
		StrPrintF(status, "Labelled, %ld change%s to send", (long)waiting,
			waiting > 1 ? "s" : "");
	} else {
		StrCopy(status, "Labelled ");
		StrNCat(status, show, sizeof status);
	}
	status_err = false;
	head_refresh();
}

void
labels_open(void)
{
	if (picking) {
		if (lsel >= 0 && lsel < npick) {
			label_add(pick_idx[lsel]);
		}
		return;
	}
	open_folder(V.folders.b[lsel].name);
}

/*
 * L or Label...: the selected message on the list, or the open one, gets
 * a label picked on the label screen. The labels are the cached ones,
 * listed first if there are none yet and there's a session.
 */
void
label_msg(void)
{
	unsigned long uid;

	if (screen == SCR_VIEW) {
		uid = V.cur.uid;
	} else if (screen == SCR_LIST && nhdr > 0 && px_hdr(sel, &ms->rowh) == PM_OK) {
		uid = ms->rowh.uid;
	} else {
		return;
	}
	if (V.folders.n <= 1 && V.online) {
		busy("Getting the labels");
		shown(px_labels());
		prog_end();
		list_fix();
	}
	pick_build();
	if (npick == 0) {
		StrCopy(status, V.folders.n <= 1 ? "No labels yet, get mail first"
			: "No labels to add");
		status_err = false;
		applog(status);
		head_refresh();
		return;
	}
	pick_uid = uid;
	pick_from = screen;
	picking = true;
	screen = SCR_LABELS;
	say_on_screen = false;
	lsel = 0;
	labels_enter();
	applog("Showing labels to add");
}

/*
 * G then I, T or A: Inbox (which 0), or the folder with the SPECIAL-USE
 * flag which (PM_BOX_SENT, PM_BOX_ALL) in the label list.
 */
void
go_folder(int which)
{
	int i;

	if (which == 0) {
		open_folder("INBOX");
		return;
	}
	for (i = 0; i < V.folders.n; i ++) {
		if (V.folders.b[i].flags & which) {
			open_folder(V.folders.b[i].name);
			return;
		}
	}
	if (V.folders.n <= 1) {
		StrCopy(status, "No labels yet, get mail first");
	} else {
		StrCopy(status, which == PM_BOX_SENT ? "This server has no Sent folder"
			: "This server has no All Mail folder");
	}
	status_err = false;
	applog(status);
	head_refresh();
}

/* Reply, reply all and forward */


void
reply(int kind)
{
	pm_eng_reply_out *o;
	char s[100];
	MemHandle h;
	char *body;
	UInt32 len;

	if (V.online && !V.env_have) {
		/* The reply fields of a body cached before they were kept; else From and Subject. */
		busy("Getting ready to reply");
		px_env();
		prog_end();
	}
	o = (pm_eng_reply_out *)pm_palm_new(sizeof *o);
	h = pm_palm_hnew(PM_REPLY_BODY_MAX + 1);
	if (h == NULL || o == NULL) {
		if (h != NULL) {
			MemHandleFree(h);
		}
		if (o != NULL) {
			MemPtrFree(o);
		}
		applog("Reply: no memory for the body");
		StrCopy(status, "Not enough memory to write a reply");
		status_err = true;
		head_refresh();
		return;
	}
	body = (char *)MemHandleLock(h);
	len = px_reply(kind == RE_FWD ? PM_ENG_RE_FWD : kind == RE_ALL ? PM_ENG_RE_ALL
		: PM_ENG_RE_REPLY, o, body, PM_REPLY_BODY_MAX + 1);
	MemHandleUnlock(h);
	pm_palm_hresize(h, len + 1);
	StrPrintF(s, "%s uid %lu: %lu characters, reply fields %s", kind == RE_FWD ? "Forward"
		: kind == RE_ALL ? "Reply all" : "Reply", V.cur.uid, (unsigned long)len,
		V.env_have ? "kept" : "none");
	applog(s);
	if (!compose_open(kind == RE_FWD ? "Forward" : kind == RE_ALL ? "Reply all" : "Reply",
		o->to, o->cc, o->subj, h, kind == RE_FWD ? "" : o->msgid, o->refs))
	{
		applog("Reply: no memory for the fields");
		StrCopy(status, "Not enough memory to write a reply");
		status_err = true;
		head_refresh();
	}
	MemPtrFree(o);
}

/* Switch to the next account (by 1) or the one before (by -1): its cached list at once, then a sync. */
static Boolean open_account(UInt16 idx);

void
switch_account(int by)
{
	if (acct_n < 2 || !ready) {
		return;
	}
	busy("Logging out");
	px_close(1, 0);
	prog_end();
	if (cache_ok) {
		px_cache_close();
		cache_ok = false;
	}
	account_wipe(&ms->acct);
	MemSet(&ms->eacct, sizeof ms->eacct, 0);
	px_secrets(NULL);
	ready = false;
	nhdr = 0;
	sel = 0;
	ltop = 0;
	status[0] = 0;
	status_err = false;
	screen = SCR_LOG;
	to_main();
	say_on_screen = true;
	chrome(SCR_LOG);
	draw_head("", "Switching account");
	say_clear();
	if (!open_account((UInt16)((acct_idx + acct_n + by) % acct_n))) {
		return;
	}
	if (nhdr == 0) {
		reload();
		return;
	}
	back_to_list();
	reload();
}

void
mail_draw(void)
{
	view_measure();
	drawn_for = -1;
	keys_menu_reset();   /* a form opened again has a new menu bar */
	if (nhdr > 0) {
		list_select(sel);   /* the rows shown change with the input area on OS 5 */
	}
	switch (screen) {
	case SCR_LIST:
		ndrafts = compose_drafts(ms->acct.address);
		draw_list();
		break;
	case SCR_VIEW:
		draw_view();
		break;
	case SCR_LABELS:
		/* Back from compose or settings: the list. */
		picking = false;
		screen = SCR_LIST;
		ndrafts = compose_drafts(ms->acct.address);
		draw_list();
		break;
	default:
		chrome(SCR_LOG);
		break;
	}
}

/* Loads account idx, opens its cache and the folder. False if it can't, shown on the log screen. */
static Boolean
open_account(UInt16 idx)
{
	/* Longest status line: address, three hosts' worth of text and ports. */
	char s[96 + PM_IMAP_USER_MAX + 2 * PM_TLS_HOST_MAX + 40];
	Err err;
	int perr;

	acct_idx = idx;
	err = account_load(idx, &ms->acct);
	if (err != errNone) {
		StrPrintF(s, "Account %lu of %lu can't be read (0x%lx)",
			(unsigned long)idx + 1, (unsigned long)acct_n, (unsigned long)err);
		say(s);
		draw_head("", "Account can't be read");
		return false;
	}
	account_eng(&ms->acct, &ms->eacct);
	if (ms->acct.via == PM_VIA_DIRECT) {
		StrPrintF(s, "Account %lu of %lu: %s at %s:%lu, TLS on the device",
			(unsigned long)idx + 1, (unsigned long)acct_n, ms->acct.address,
			ms->acct.imap_host, (unsigned long)ms->acct.imap_port);
	} else {
		StrPrintF(s, "Account %lu of %lu: %s at %s:%lu through %s:%lu%s%s",
			(unsigned long)idx + 1, (unsigned long)acct_n, ms->acct.address,
			ms->acct.imap_host, (unsigned long)ms->acct.imap_port,
			ms->eacct.helper_host, ms->eacct.pair_id[0] != 0 ? (unsigned long)PM_HELPER_PSK_PORT
			: ms->eacct.helper_port, ms->eacct.pair_id[0] != 0 ? ", paired as " : "",
			ms->eacct.pair_id);
	}
	say(s);
	say_clock();
	say_heap("at start");
	ready = true;

	perr = px_account(&ms->eacct);
	if (perr == PM_ERR_LOCKED && !lock_on()) {
		/* Sealed with no lock left to open it: it starts again empty. */
		LocalID id = DmFindDatabase(0, ms->eacct.cache);

		if (id != 0) {
			DmDeleteDatabase(0, id);
		}
		perr = px_account(&ms->eacct);
	}
	if (perr != PM_OK) {
		if (perr == PM_ERR_LOCKED) {
			StrPrintF(s, "Cache: %s (%ld)", pm_err_text(perr), (long)perr);
			say(s);
		}
		draw_head("", "Cache can't be opened");
		return false;
	}
	cache_ok = true;
	nhdr = V.nhdr;
	sel = 0;
	ltop = 0;
	return true;
}

const pm_account *
mail_acct(void)
{
	return &ms->acct;
}

void
mail_note(const char *s, Boolean err)
{
	char line[8 + sizeof status];

	StrNCopy(status, s, sizeof status - 1);
	status[sizeof status - 1] = 0;
	status_err = err && s[0] != 0;
	if (status_err) {
		StrPrintF(line, "Note: %s", status);
		applog(line);
	}
}

void
mail_note_dhe(UInt32 t)
{
	if (ms == NULL) {
		return;
	}
	ms->acct.last_dhe = t;
	ms->eacct.last_dhe = t;
	account_note_dhe(acct_idx, ms->acct.address, t);
}

Boolean
mail_squeeze(UInt32 need)
{
	if (!cache_ok || px_squeeze(need) != PM_OK) {
		return false;
	}
	list_fix();
	return true;
}

Boolean
mail_active(void)
{
	return active;
}

void
mail_forget(void)
{
	if (ms != NULL) {
		MemSet(ms->acct.password, sizeof ms->acct.password, 0);
		MemSet(ms->acct.pair_key, sizeof ms->acct.pair_key, 0);
		MemSet(ms->eacct.password, sizeof ms->eacct.password, 0);
		MemSet(ms->eacct.pair_key, sizeof ms->eacct.pair_key, 0);
		px_secrets(NULL);
	}
}

/*
 * Before a sleep: IR goes down with the Dana, and a session closed after
 * the wake meets a link NetLib has opened again, which ends in a reset.
 * So close_notify and a FIN go now, without LOGOUT, and the far end's
 * close_notify and FIN are read, SLEEP_MS in all at most. Not in the
 * middle of network work (its own error ends it), or with the link
 * already down.
 */
void
mail_sleep(void)
{
	UInt32 t0;
	char s[40];

	if (ms == NULL || !V.online || prog_busy() || !pm_plat_link_up()) {
		return;
	}
	t0 = pm_plat_msec();
	pm_palm_close_ms = SLEEP_MS;
	pm_palm_drain_ms = SLEEP_MS;
	px_close(0, SLEEP_MS);
	pm_palm_drain_ms = 0;
	pm_palm_close_ms = 5000;
	StrPrintF(s, "Closed for sleep in %lu ms", (unsigned long)(pm_plat_msec() - t0));
	applog(s);
}

void
mail_locked(void)
{
	if (ms != NULL) {
		px_close(0, 0);
		mail_forget();
	}
}

void
mail_drop_cache(void)
{
	if (ms != NULL && cache_ok) {
		px_cache_close();
		cache_ok = false;
	}
	nhdr = 0;
	sel = 0;
	ltop = 0;
}

void
mail_unlocked(void)
{
	pm_account *a;

	if (ms == NULL) {
		return;
	}
	a = (pm_account *)pm_palm_new(sizeof *a);
	if (a == NULL) {
		return;
	}
	if (account_load(acct_idx, a) == errNone
		&& StrCaselessCompare(a->address, ms->acct.address) == 0)
	{
		MemMove(ms->acct.password, a->password, sizeof a->password);
		MemMove(ms->acct.pair_key, a->pair_key, sizeof a->pair_key);
		ms->acct.stored = a->stored;
		account_eng(&ms->acct, &ms->eacct);
		px_secrets(&ms->eacct);
	}
	account_wipe(a);
	MemPtrFree(a);
}

UInt16
mail_account(void)
{
	return acct_idx;
}

Boolean
mail_start(UInt16 first)
{
	char s[100];
	UInt16 count;

	count = account_count();
	if (count == 0) {
		return false;
	}
	if (first >= count) {
		first = 0;
	}
	active = true;
	ready = false;
	cache_ok = false;
	view_measure();
	acct_n = count;
	applog_open();
	screen = SCR_LOG;
	say_on_screen = true;
	drawn_for = -1;
	chrome(SCR_LOG);
	draw_head("", "Enter connects again");
	say_clear();
	pm_palm_status = net_status;

	ms = (mail_state *)pm_palm_new(sizeof *ms);
	text = (char *)pm_palm_new(TEXT_MAX);
	lines = (UInt16 *)pm_palm_new(LINES_MAX * sizeof *lines);
	if (ms == NULL || text == NULL || lines == NULL || px_start(text, pm_palm_idle_ms) != PM_OK) {
		say("Not enough memory to start");
		draw_head("", "Not enough memory to start");
		return true;
	}
	MemSet(ms, sizeof *ms, 0);
	if (pm_palm_idle_ms != 0 || pm_plat_fail_after >= 0) {
		StrPrintF(s, "Debug: NOOP after %lu s idle, allocations fail after %ld",
			(unsigned long)(V.idle_ms / 1000UL), pm_plat_fail_after);
		say(s);
	}
	StrPrintF(s, "pMail%s. Sizes: state %lu, text %lu, lines %lu",
		px_arm() ? " (ARM)" : "", (unsigned long)sizeof *ms, (unsigned long)TEXT_MAX,
		(unsigned long)(LINES_MAX * sizeof *lines));
	say(s);

	if (!open_account(first)) {
		return true;
	}
	synced_at = TimGetTicks();
	if (nhdr > 0 || prefs.no_launch) {
		/* Show the cached list at once, then sync unless Get mail at launch is off. */
		back_to_list();
		applog("Showing cached list");
	}
	if (!prefs.no_launch) {
		reload();
	}
	return true;
}

void
mail_stop(void)
{
	if (!active) {
		return;
	}
	if (ms != NULL) {
		/*
		 * Leaving: LOGOUT waits at most EXIT_MS, and isn't sent on a
		 * session idle past the NOOP time, which may be gone.
		 */
		if (V.online) {
			UInt32 t0;
			char s[48];
			Boolean logout;

			t0 = pm_plat_msec();
			logout = pm_plat_msec() - V.last < V.idle_ms;
			pm_palm_close_ms = 1000;
			prog_begin("Logging out");
			px_close(logout, EXIT_MS);
			prog_end();
			pm_palm_close_ms = 5000;
			StrPrintF(s, "Closed %s in %lu ms", logout ? "with LOGOUT" : "without LOGOUT",
				(unsigned long)(pm_plat_msec() - t0));
			applog(s);
		}
		cache_ok = false;
		MemSet(ms, sizeof *ms, 0);   /* the password */
		MemPtrFree(ms);
		ms = NULL;
	}
	px_stop(0, 0);
	if (text != NULL) {
		MemPtrFree(text);
	}
	if (lines != NULL) {
		MemPtrFree(lines);
	}
	text = NULL;
	lines = NULL;
	if (pm_plat_fail_after >= 0) {
		applog("Stopped");   /* with what the memory test switch has left */
	}
	applog_close();
	active = false;
}

/* Login test */

int
mail_test_login(pm_account *a, char *server, UInt16 max)
{
	pm_eng_acct *e;
	void (*old)(const char *);
	int err;

	server[0] = 0;
	e = (pm_eng_acct *)pm_palm_new(sizeof *e);
	if (e == NULL) {
		return PM_ERR_NOMEM;
	}
	account_eng(a, e);
	old = pm_palm_status;
	pm_palm_status = applog;
	err = px_test(e, server, max);
	if (V.test_dhe) {
		a->last_dhe = pm_plat_time();
	}
	pm_palm_status = old;
	MemSet(e, sizeof *e, 0);
	MemPtrFree(e);
	return err;
}
