/*
 * pMail for Windows CE 2.0 (the HP 360LX, 640 x 240), laid out as the ROM's
 * Inbox: a command bar with menus, toolbar buttons and the ? and X, the
 * account's labels down the left, the messages in a report view list
 * (From, Subject, Date, Size) and a status bar. A message takes the window
 * with its own command bar, pMail's header drawn at the top as on the Palm
 * (From and the date, To and Cc, the subject) and the text in a read-only
 * edit, ending in a "Load the rest" line when there's more. pMail's keys
 * (j, k, G L, Shift+N and the rest) work on top of the controls' own.
 * Writing mail is compose_ce.c's window, over this one while it's open. The
 * mail engine (core/pm_eng.h) does the work; the progress dialog
 * (prog_ce.c) is up while it waits on the network.
 *
 * Unicode Win32 only, no C runtime: CE calls the entry with WinMain's
 * arguments. Mail text is Latin-1, which widens to Unicode as it is.
 */
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "plat_ce.h"
#include "pm_prog.h"
#include "pm_folders.h"
#include "pm_plat.h"
#include "pm_queue.h"

/* Commands, from the menus and the toolbar buttons */
enum {
	ID_OPEN = 101, ID_DELETE, ID_LABELS, ID_EXIT, ID_CLOSE, ID_REST, ID_PREV, ID_NEXT,
	ID_COPY = 201, ID_SELALL,
	ID_NEW = 301, ID_REPLY, ID_REPLYALL, ID_FORWARD, ID_ARCHIVE, ID_OPTIONS, ID_LABEL, ID_READ, ID_UNREAD, ID_DRAFT,
	ID_GET = 401, ID_REFRESH,
	ID_INBOX = 501, ID_SENT, ID_ALLMAIL,
	ID_PREFS = 601, ID_KEYS, ID_ABOUT,
	ID_NEXTACCT = 701, ID_PREVACCT
};

/* Child windows */
enum {
	IDC_BAR_LIST = 1, IDC_BAR_VIEW, IDC_PANE, IDC_LIST, IDC_VHEAD, IDC_BODY, IDC_STATUS, IDC_HEAD
};

/* The list's columns */
enum { COL_ICON, COL_FROM, COL_SUBJ, COL_DATE, COL_SIZE };

/* A message's header rows */
enum { VH_FROM, VH_TOCC, VH_SUBJ, VH_ATT };

#define TIMER_G      1
#define TIMER_CHECK  2           /* Check for mail, once a second while it's on */
#define TIMER_LOCK   3           /* the lock's idle time and sleeps, once a second */
#define HOLD_MS      500UL       /* a tap and hold on a list row */
#define HOLD_PX      4           /* how far the pen may wander while held */
#define G_WAIT_MS    2000UL      /* for the key after G */
#define EXIT_MS      2000UL      /* each LOGOUT read or write when leaving */
#define DIAL_MS      120000UL
#define TEXT_MAX     PM_ENG_TEXT_MAX
#define WIDE_MAX     (2 * TEXT_MAX + 160)   /* every \n as \r\n, and the footer */
#define HEAD_PAD     3           /* above and below a message's header */
#define W_ICON       22
#ifdef PM_CE_WM
/* One pane at a time on Pocket PC: the labels take the width, the columns share it,
 * and Size shows only from 400 pixels across (landscape VGA). app_cx is the client width. */
static int app_cx = 240;
#define PANE_W       app_cx
#define W_FROM       (app_cx * 28 / 100)
#define W_DATE       (app_cx * 25 / 100)
#define W_SIZE       (app_cx >= 400 ? app_cx * 52 / 640 : 0)
#elif defined(PM_CE_ARM)
/* The pane and the From, Date and Size columns are the 360LX's widths at 640 pixels,
 * scaled to the client width (app_cx, set when the controls are made). */
static int app_cx = 640;
#define PANE_W       (app_cx * 112 / 640)
#define W_FROM       (app_cx * 140 / 640)
#define W_DATE       (app_cx * 64 / 640)
#define W_SIZE       (app_cx * 52 / 640)
#else
#define PANE_W       112
#define W_FROM       140
#define W_DATE       64
#define W_SIZE       52
#endif
#define WM_APP_START (WM_USER + 1)
#define HIDDEN_MAX   40

#define V pm_eng_v

enum { SCR_NONE, SCR_LIST, SCR_VIEW, SCR_LABELS };

RECT app_area;
HINSTANCE app_inst;
HWND app_main;
HFONT app_ui, app_bold;

static HFONT f_bold, f_large;
static int head_h = 18;   /* the list's column headers, in pixels */
static HWND bar_list, bar_view, head, pane, lv, vhead, body, sbar;
static HIMAGELIST icons;
#ifdef PM_CE_WM
static HIMAGELIST icons_tall;    /* no images, only there to make the rows two lines tall */
static int two_line = -1;        /* narrow: sender and date over the subject */
static void draw_fit(HDC dc, const char *s, int x, int y, int w);
#endif
static WNDPROC old_lv, old_pane, old_body;
static int bar_h, text_h, body_h;

static ce_acct acct;
static pm_eng_acct eacct;
static int acct_idx, acct_n, ready, cache_ok, started;
static DWORD synced_at;          /* GetTickCount at the last sync, or when the account opened */
static int timed;                /* a timed check: a failure goes in the status bar only */
static int idle_tick;            /* TIMER_CHECK came straight from the main message loop */
static int lock_tick_main;       /* TIMER_LOCK did */
static int held;                 /* mail closed for the lock's conversions, to open again */
static int unlocking;            /* the unlock dialog is up */
static HWND cover;               /* "pMail is locked" over the window while it's locked */
static HWND hidden[HIDDEN_MAX];  /* the controls the cover hid */
static int nhidden;
static int laid_late;             /* layout() came while covered */
static int screen = SCR_NONE;
static int nhdr, sel, cur, lsel, unread;
static int vh_rows[4], vh_n;   /* the message header's VH_* rows */
static char *text;
static WCHAR *wide;
static unsigned long textlen;
static int loading;
static char status[120];
static int status_err;
static int g_on;
static char net_fail[80];
static char *net_dial = "";
static int hdr_at = -1;          /* the header in hdr_c, -1 none */
static pm_imap_hdr hdr_c;
static int ndrafts;              /* the account's drafts */
static int covered;              /* compose is over the window */
static int reply_list;           /* the reply open came from the list */

static int modal;                /* message boxes and dialogs up */
static int quit_wanted;          /* a close came while one was, or while busy */

#define modal_up() (modal > 0)

static void act(int k);
static void g_done(void);
static void enable_buttons(void);
static const pm_imap_hdr *hdr(int i);

/* ---- text ---- */

int
app_wide(WCHAR *out, int max, const char *s, int len)
{
	int i, n = 0;

	for (i = 0; (len < 0 ? s[i] != 0 : i < len) && n + 1 < max; i++) {
		if (s[i] == '\r') {
			continue;
		}
		out[n++] = s[i] == '\t' ? L' ' : (WCHAR)(unsigned char)s[i];
	}
	out[n] = 0;
	return n;
}

void
app_narrow(char *out, int max, const WCHAR *w)
{
	int i;

	for (i = 0; w[i] != 0 && i + 1 < max; i++) {
		out[i] = w[i] < 256 ? (char)w[i] : '?';
	}
	out[i] = 0;
}

static void
fmt_size(char *s, unsigned long n)
{
	if (n < 1024) {
		sprintf(s, "%lu bytes", n);
	} else {
		sprintf(s, "%lu KB", (n + 512) / 1024);
	}
}

/* "9 Dec" this year, "9 Dec 2025" otherwise. buf has PM_IMAP_DATE bytes. */
static const char *
date_fit(const char *d, char *buf)
{
	SYSTEMTIME st;
	const char *p;
	int n;

	for (p = d + strlen(d); p > d && *p != ' '; p--) {
	}
	if (p == d) {
		return d;
	}
	GetLocalTime(&st);
	if (atoi(p + 1) != st.wYear) {
		return d;
	}
	n = (int)(p - d);
	if (n >= PM_IMAP_DATE) {
		return d;
	}
	memcpy(buf, d, n);
	buf[n] = 0;
	return buf;
}

/* ---- the status bar ---- */

static int
has_footer(void)
{
	return !V.has_text || V.more;
}

static unsigned long
shown_bytes(void)
{
	return V.restart ? textlen : V.body_offset;
}

static int
text_full(void)
{
	return TEXT_MAX - textlen <= PM_TEXTDEC_OUT + 1;
}

static int
can_rest(void)
{
	return screen == SCR_VIEW && !loading && V.has_text && V.more && !text_full();
}

static void
show_status(void)
{
	char s[160], a[16], b[16];
	WCHAR w[160];

	s[0] = 0;
	if (status[0] != 0) {
		strcpy(s, status);
	} else if (screen == SCR_LIST && ready) {
		if (V.exists > (unsigned long)nhdr) {
			sprintf(s, "%d of %lu messages", nhdr, V.exists);
		} else {
			sprintf(s, "%d message%s", nhdr, nhdr == 1 ? "" : "s");
		}
		sprintf(s + strlen(s), ", %d unread", unread);
		if (ndrafts > 0) {
			sprintf(s + strlen(s), ", %d draft%s", ndrafts, ndrafts == 1 ? "" : "s");
		}
	} else if (screen == SCR_VIEW) {
		sprintf(s, "%d of %d", cur + 1, nhdr);
		if (V.more) {
			fmt_size(a, shown_bytes());
			fmt_size(b, V.body_size);
			sprintf(s + strlen(s), ", %s of %s", a, b);
		}
	} else if (screen == SCR_LABELS) {
		sprintf(s, "%d of %d labels", lsel + 1, V.folders.n);
	}
	app_wide(w, 160, s, -1);
	SendMessageW(sbar, SB_SETTEXTW, 0, (LPARAM)w);
	app_wide(w, 160, ready ? acct.address : "", -1);
	SendMessageW(sbar, SB_SETTEXTW, 1, (LPARAM)w);
	enable_buttons();
}

static void
say_status(const char *s, int err)
{
	strncpy(status, s, sizeof status - 1);
	status[sizeof status - 1] = 0;
	status_err = err && s[0] != 0;
	if (s[0] != 0) {
		char line[140];

		sprintf(line, "Status: %s", status);
		applog(line);
	}
	show_status();
}

/* ---- the command bars' buttons and menus ---- */

/*
 * Can the server archive? What the session found, else the kept list:
 * \Archive or All Mail, or not listed yet (the queue gives it up if not).
 */
static int
can_archive(void)
{
	int i;

	if (V.specials) {
		return V.allmail[0] != 0;
	}
	if (V.folders.n <= 1) {
		return 1;
	}
	for (i = 0; i < V.folders.n; i++) {
		if (V.folders.b[i].flags & (PM_BOX_ARCHIVE | PM_BOX_ALL)) {
			return 1;
		}
	}
	return 0;
}

/* The message the actions are for: the open one, or the selected row on the list. NULL for none. */
static const pm_imap_hdr *
act_hdr(void)
{
	if (!ready) {
		return NULL;
	}
	if (screen == SCR_VIEW) {
		return &V.cur;
	}
	if (screen == SCR_LIST && nhdr > 0) {
		return hdr(sel);
	}
	return NULL;
}

static void
enable_buttons(void)
{
	int on = act_hdr() != NULL, i;

	SendMessageW(bar_view, TB_ENABLEBUTTON, ID_REST, MAKELONG(can_rest(), 0));
	SendMessageW(bar_view, TB_ENABLEBUTTON, ID_PREV, MAKELONG(screen == SCR_VIEW && cur > 0, 0));
	SendMessageW(bar_view, TB_ENABLEBUTTON, ID_NEXT, MAKELONG(screen == SCR_VIEW && cur + 1 < nhdr, 0));
	SendMessageW(bar_list, TB_ENABLEBUTTON, ID_GET, MAKELONG(ready, 0));
	for (i = 0; i < 2; i++) {
		HWND b = i == 0 ? bar_list : bar_view;

		SendMessageW(b, TB_ENABLEBUTTON, ID_REPLY, MAKELONG(on, 0));
		SendMessageW(b, TB_ENABLEBUTTON, ID_REPLYALL, MAKELONG(on, 0));
		SendMessageW(b, TB_ENABLEBUTTON, ID_FORWARD, MAKELONG(on, 0));
		SendMessageW(b, TB_ENABLEBUTTON, ID_ARCHIVE, MAKELONG(on && can_archive(), 0));
		SendMessageW(b, TB_ENABLEBUTTON, ID_LABEL, MAKELONG(on, 0));
		SendMessageW(b, TB_ENABLEBUTTON, ID_DELETE, MAKELONG(on, 0));
	}
}

static void
enable_menu(HMENU m)
{
	static const int re[] = { ID_REPLY, ID_REPLYALL, ID_FORWARD };
	static const int go[] = { ID_INBOX, ID_SENT, ID_ALLMAIL };
	const pm_imap_hdr *h = act_hdr();
	int i, seen = h != NULL && (h->flags & PM_IMAP_SEEN);

	for (i = 0; i < 3; i++) {
		EnableMenuItem(m, go[i], MF_BYCOMMAND | (ready ? MF_ENABLED : MF_GRAYED));
	}
	EnableMenuItem(m, ID_NEXTACCT, MF_BYCOMMAND | (acct_n > 1 ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_PREVACCT, MF_BYCOMMAND | (acct_n > 1 ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_NEW, MF_BYCOMMAND | (ready ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_DRAFT, MF_BYCOMMAND | (ready && ndrafts > 0 ? MF_ENABLED : MF_GRAYED));
	for (i = 0; i < 3; i++) {
		EnableMenuItem(m, re[i], MF_BYCOMMAND | (h != NULL ? MF_ENABLED : MF_GRAYED));
	}
	EnableMenuItem(m, ID_ARCHIVE, MF_BYCOMMAND | (h != NULL && can_archive() ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_DELETE, MF_BYCOMMAND | (h != NULL ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_LABEL, MF_BYCOMMAND | (h != NULL ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_READ, MF_BYCOMMAND | (h != NULL && !seen ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_UNREAD, MF_BYCOMMAND | (h != NULL && seen ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_OPEN, MF_BYCOMMAND | (ready && nhdr > 0 ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_LABELS, MF_BYCOMMAND | (ready ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_GET, MF_BYCOMMAND | (ready ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_REFRESH, MF_BYCOMMAND | (ready ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_REST, MF_BYCOMMAND | (can_rest() ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_PREV, MF_BYCOMMAND | (cur > 0 ? MF_ENABLED : MF_GRAYED));
	EnableMenuItem(m, ID_NEXT, MF_BYCOMMAND | (cur + 1 < nhdr ? MF_ENABLED : MF_GRAYED));
}

/* ---- the engine's hooks ---- */

void
pm_eng_log(int show, const char *s)
{
	(void)show;
	applog(s);
}

void
pm_eng_stage(const char *s)
{
	prog_stage(s);
}

int
pm_eng_alive(int sending, unsigned long bytes)
{
	(void)sending;
	pm_ce_stir(bytes);
	return prog_alive();
}

unsigned long
pm_eng_net_open(void)
{
	int err;

	if (net_dial[0] != 0 && pm_ce_link_state() != PM_CE_LINK_UP) {
		prog_stage("Dialling");
	}
	err = pm_ce_net_open(net_dial, DIAL_MS);
	if (err == PM_OK) {
		return 0;
	}
	if (err == PM_ERR_TIMEOUT) {
		sprintf(net_fail, "No connection in time dialling %.30s", net_dial);
	} else if (err != PM_ERR_CANCEL) {
		sprintf(net_fail, "Dialling %.30s didn't connect", net_dial);
	}
	return 1;
}

void
pm_eng_dhe(unsigned long t)
{
	acct.last_dhe = t;
	eacct.last_dhe = t;
	acct_note_dhe(acct_idx, acct.address, t);
}

void *
pm_eng_mem(unsigned long n)
{
	return LocalAlloc(LMEM_FIXED, n);
}

void
pm_eng_mem_free(void *p)
{
	if (p != NULL) {
		LocalFree(p);
	}
}

static void
plat_log(const char *s)
{
	applog(s);
}

/* ---- connection ---- */

static void
busy(const char *title)
{
	net_fail[0] = 0;
	UpdateWindow(app_main);
	/* The list paints from the cache now, as its cells are empty once busy. */
	UpdateWindow(lv);
	prog_begin(title);
}

/* Shows what failed in a message box (the progress dialog is still counted as up) and the status bar. */
static int
shown(int err)
{
	char s[60 + PM_IMAP_TEXT + PM_IMAP_CODE + 80], line[300];

	if (err == PM_OK) {
		return err;
	}
	sprintf(line, "%s: %s (%d)", V.what, pm_err_text(err), err);
	applog(line);
	if (err == PM_ERR_CANCEL || prog_alive()) {
		say_status("Stopped", 0);
		return err;
	}
	if (timed) {
		/* A timed check tries again next time. */
		sprintf(s, "Not checked: %s", pm_err_text(err));
		say_status(s, 0);
		return err;
	}
	if (V.err_online && (V.code[0] != 0 || V.text[0] != 0)) {
		sprintf(line, "Server: [%s] %.110s", V.code, V.text);
		applog(line);
	}
	if (net_fail[0] != 0) {
		strcpy(s, net_fail);
	} else {
		sprintf(s, "%s: %s", V.what[0] != 0 ? V.what : "Get mail", pm_err_text(err));
		if (V.err_online && V.text[0] != 0) {
			sprintf(s + strlen(s), ": %.110s", V.text);
		}
	}
	say_status(s, 1);
	prog_fail(s);
	return err;
}

/* ---- the list ---- */

static const pm_imap_hdr *
hdr(int i)
{
	if (i != hdr_at) {
		hdr_at = -1;
		if (pm_eng_hdr(i, &hdr_c) != PM_OK) {
			return NULL;
		}
		hdr_at = i;
	}
	return &hdr_c;
}

static int
page(void)
{
	int n = (int)SendMessageW(lv, LVM_GETCOUNTPERPAGE, 0, 0);

	return n < 2 ? 2 : n;
}

/* The list's rows again, from the engine's headers. */
static void
list_fill(void)
{
	LVITEMW it;
	int i;

	hdr_at = -1;
	nhdr = ready ? V.nhdr : 0;
	unread = ready ? pm_eng_unread() : 0;
	SendMessageW(lv, WM_SETREDRAW, FALSE, 0);
	SendMessageW(lv, LVM_DELETEALLITEMS, 0, 0);
	SendMessageW(lv, LVM_SETITEMCOUNT, (WPARAM)nhdr, 0);
	memset(&it, 0, sizeof it);
	it.mask = LVIF_TEXT | LVIF_IMAGE;
	it.pszText = LPSTR_TEXTCALLBACKW;
	it.iImage = I_IMAGECALLBACK;
	for (i = 0; i < nhdr; i++) {
		it.iItem = i;
		SendMessageW(lv, LVM_INSERTITEMW, 0, (LPARAM)&it);
	}
	SendMessageW(lv, WM_SETREDRAW, TRUE, 0);
	InvalidateRect(lv, NULL, TRUE);
	if (sel >= nhdr) {
		sel = nhdr > 0 ? nhdr - 1 : 0;
	}
	if (cur >= nhdr) {
		cur = nhdr > 0 ? nhdr - 1 : 0;
	}
	if (nhdr > 0) {
		/* The new rows keep the selection, whatever comes next. */
		memset(&it, 0, sizeof it);
		it.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
		it.state = LVIS_SELECTED | LVIS_FOCUSED;
		SendMessageW(lv, LVM_SETITEMSTATE, (WPARAM)sel, (LPARAM)&it);
		SendMessageW(lv, LVM_ENSUREVISIBLE, (WPARAM)sel, FALSE);
	}
}

/* After the engine changed the list: the rows again if their number did, else a redraw. */
static void
list_fix(void)
{
	if (ready && V.nhdr != nhdr) {
		list_fill();
	} else {
		hdr_at = -1;
		InvalidateRect(lv, NULL, FALSE);
	}
}

static void
list_select(int to)
{
	if (to >= nhdr) {
		to = nhdr - 1;
	}
	if (to < 0) {
		to = 0;
	}
	sel = to;
	if (nhdr > 0) {
		LVITEMW it;

		memset(&it, 0, sizeof it);
		it.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
		it.state = LVIS_SELECTED | LVIS_FOCUSED;
		SendMessageW(lv, LVM_SETITEMSTATE, (WPARAM)sel, (LPARAM)&it);
		SendMessageW(lv, LVM_ENSUREVISIBLE, (WPARAM)sel, FALSE);
	}
}

static void
list_move(int to)
{
	if (nhdr == 0) {
		return;
	}
	list_select(to);
	show_status();
}

/* The text for one cell. */
static void
cell(int i, int col, WCHAR *out, int max)
{
	const pm_imap_hdr *h = hdr(i);
	char s[PM_IMAP_SUBJ + 4], d[PM_IMAP_DATE];

	out[0] = 0;
	if (h == NULL || max < 2) {
		return;
	}
	switch (col) {
	case COL_FROM:
		app_wide(out, max, h->from, -1);
		break;
	case COL_SUBJ:
		app_wide(out, max, h->subject[0] != 0 ? h->subject : "(no subject)", -1);
		break;
	case COL_DATE:
		app_wide(out, max, date_fit(h->date, d), -1);
		break;
	case COL_SIZE:
		/* Whole KB rounded up, as Inbox shows them. */
		sprintf(s, "%lu KB", (h->size + 1023) / 1024);
		app_wide(out, max, s, -1);
		break;
	default:
		break;
	}
}

#ifdef PM_CE_WM
/* A two-line row: the icon, the sender (bold when unread) and the date, then the subject. */
static void
list_draw2(HDC dc, int i, const pm_imap_hdr *h)
{
	RECT r;
	char d[PM_IMAP_DATE];
	WCHAR wd[PM_IMAP_DATE];
	SIZE sz;
	int n, x, y, on, dw = 0, ih = WM_S(16);

	r.left = LVIR_BOUNDS;
	if (!SendMessageW(lv, LVM_GETITEMRECT, (WPARAM)i, (LPARAM)&r)) {
		return;
	}
	on = (SendMessageW(lv, LVM_GETITEMSTATE, (WPARAM)i, LVIS_SELECTED) & LVIS_SELECTED) != 0;
	FillRect(dc, &r, GetSysColorBrush(on ? COLOR_HIGHLIGHT : COLOR_WINDOW));
	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, GetSysColor(on ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
	x = r.left + WM_S(W_ICON);
	y = r.top + 2;
	if (icons != NULL) {
		ImageList_Draw(icons, h != NULL && (h->flags & PM_IMAP_SEEN) ? 1 : 0, dc, r.left + WM_S(3),
			r.top + (r.bottom - r.top - ih) / 2, ILD_TRANSPARENT);
	}
	if (h != NULL) {
		SelectObject(dc, app_ui);
		n = app_wide(wd, PM_IMAP_DATE, date_fit(h->date, d), -1);
		GetTextExtentExPointW(dc, wd, n, 0, NULL, NULL, &sz);
		dw = sz.cx;
		ExtTextOutW(dc, r.right - WM_S(4) - dw, y, 0, NULL, wd, n, NULL);
		SelectObject(dc, !(h->flags & PM_IMAP_SEEN) && f_bold != NULL ? f_bold : app_ui);
		draw_fit(dc, h->from, x, y, r.right - x - dw - WM_S(10));
		draw_fit(dc, h->subject[0] != 0 ? h->subject : "(no subject)", x, y + text_h, r.right - x - WM_S(4));
		SelectObject(dc, app_ui);
	}
	r.top = r.bottom - 1;
	FillRect(dc, &r, GetSysColorBrush(COLOR_BTNFACE));
}
#endif

static LRESULT
list_notify(NMHDR *nm)
{
	switch (nm->code) {
	case LVN_GETDISPINFOW: {
		NMLVDISPINFOW *d = (NMLVDISPINFOW *)nm;
		const pm_imap_hdr *h;

		/* Empty while busy: the cache may be part way through a change. */
		if (prog_busy()) {
			if (d->item.mask & LVIF_IMAGE) {
				d->item.iImage = 1;
			}
			if ((d->item.mask & LVIF_TEXT) && d->item.cchTextMax > 0) {
				d->item.pszText[0] = 0;
			}
			return 0;
		}
		h = hdr(d->item.iItem);
		if (d->item.mask & LVIF_IMAGE) {
			d->item.iImage = h != NULL && (h->flags & PM_IMAP_SEEN) ? 1 : 0;
		}
		if (d->item.mask & LVIF_TEXT) {
			cell(d->item.iItem, d->item.iSubItem, d->item.pszText, d->item.cchTextMax);
		}
		return 0;
	}
	case NM_CUSTOMDRAW: {
		NMLVCUSTOMDRAW *c = (NMLVCUSTOMDRAW *)nm;
		const pm_imap_hdr *h;

		if (c->nmcd.dwDrawStage == CDDS_PREPAINT) {
			return CDRF_NOTIFYITEMDRAW;
		}
		if (c->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
			h = prog_busy() ? NULL : hdr((int)c->nmcd.dwItemSpec);
#ifdef PM_CE_WM
			if (two_line) {
				list_draw2(c->nmcd.hdc, (int)c->nmcd.dwItemSpec, h);
				return CDRF_SKIPDEFAULT;
			}
#endif
			if (h != NULL && !(h->flags & PM_IMAP_SEEN) && f_bold != NULL) {
				SelectObject(c->nmcd.hdc, f_bold);
				return CDRF_NEWFONT;
			}
		}
		return CDRF_DODEFAULT;
	}
	case LVN_ITEMCHANGED: {
		NMLISTVIEW *l = (NMLISTVIEW *)nm;

		if ((l->uChanged & LVIF_STATE) && (l->uNewState & LVIS_SELECTED) && l->iItem != sel) {
			sel = l->iItem;
			show_status();
		}
		return 0;
	}
	case NM_DBLCLK:
		if (!prog_busy()) {
			act(-1);
		}
		return 0;
#ifdef PM_CE_WM
	case NM_CLICK: {
		/* A tap on a row opens it, as Pocket PC lists do. */
		LVHITTESTINFO hit;
		DWORD at = GetMessagePos();

		memset(&hit, 0, sizeof hit);
		hit.pt.x = WM_S(W_ICON) + 4;
		hit.pt.y = (short)HIWORD(at);
		ScreenToClient(lv, &hit.pt);
		hit.pt.x = WM_S(W_ICON) + 4;
		if (!prog_busy() && (int)SendMessageW(lv, LVM_HITTEST, 0, (LPARAM)&hit) >= 0 && hit.iItem >= 0
			&& hit.iItem < nhdr)
		{
			act(-1);
		}
		return 0;
	}
#endif
	case NM_SETFOCUS:
		if (screen == SCR_LABELS) {
			screen = SCR_LIST;
			status[0] = 0;
			show_status();
		}
		return 0;
	}
	return 0;
}

/* ---- the window's layout ---- */

/* The message header's height: its rows, the padding and the rule under them. */
static int
vhead_h(void)
{
	return vh_n * text_h + 2 * HEAD_PAD + 2;
}

#ifdef PM_CE_WM
static HMENU wm_menu(int kind);
static int bar_kind = -1;        /* the screen the menu bar is for */

/* The column widths for the client width. */
static void
columns(void)
{
	RECT r;

	DWORD st;
	int two;

	GetClientRect(app_main, &r);
	app_cx = r.right;
	two = app_cx < 400;
	if (two != two_line) {
		/* Two lines with no column headers when narrow, the columns when wide. */
		two_line = two;
		st = (DWORD)GetWindowLongW(lv, GWL_STYLE);
		SetWindowLongW(lv, GWL_STYLE, two ? st | LVS_NOCOLUMNHEADER : st & ~LVS_NOCOLUMNHEADER);
		SendMessageW(lv, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)(two && icons_tall != NULL ? icons_tall : icons));
		SetWindowPos(lv, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
	}
	if (two) {
		SendMessageW(lv, LVM_SETCOLUMNWIDTH, COL_ICON, 0);
		SendMessageW(lv, LVM_SETCOLUMNWIDTH, COL_FROM, 0);
		SendMessageW(lv, LVM_SETCOLUMNWIDTH, COL_DATE, 0);
		SendMessageW(lv, LVM_SETCOLUMNWIDTH, COL_SIZE, 0);
		SendMessageW(lv, LVM_SETCOLUMNWIDTH, COL_SUBJ, r.right - GetSystemMetrics(SM_CXVSCROLL) - 4);
		return;
	}
	SendMessageW(lv, LVM_SETCOLUMNWIDTH, COL_ICON, WM_S(W_ICON));
	SendMessageW(lv, LVM_SETCOLUMNWIDTH, COL_FROM, W_FROM);
	SendMessageW(lv, LVM_SETCOLUMNWIDTH, COL_DATE, W_DATE);
	SendMessageW(lv, LVM_SETCOLUMNWIDTH, COL_SIZE, W_SIZE);
	SendMessageW(lv, LVM_SETCOLUMNWIDTH, COL_SUBJ, r.right - WM_S(W_ICON) - W_FROM - W_DATE - W_SIZE
		- GetSystemMetrics(SM_CXVSCROLL) - 4);
}

/* The soft keys for the screen showing: a new bar when it changed, and the window fitted above it. */
static void
wm_screen_bar(void)
{
	int kind = screen == SCR_NONE ? SCR_LIST : screen;
	HWND b;

	if (kind == bar_kind) {
		return;
	}
	bar_kind = kind;
	b = wm_bar(app_main, wm_menu(kind));
	if (b != NULL) {
		if (bar_list != NULL) {
			DestroyWindow(bar_list);
		}
		bar_list = b;
		bar_view = b;
	}
	wm_fit(app_main, bar_list);
}

/* One pane at a time: the labels (with the account over them), the list or the message. */
static void
layout(void)
{
	RECT r, s;
	int bottom, w, sh;

	if (cover != NULL) {
		laid_late = 1;
		return;
	}
	wm_screen_bar();
	GetClientRect(app_main, &r);
	SendMessageW(sbar, WM_SIZE, 0, 0);
	GetWindowRect(sbar, &s);
	bottom = r.bottom - (s.bottom - s.top);
	w = r.right;
	if (w != app_cx || two_line < 0) {
		columns();
	}
	sh = screen == SCR_LABELS;
	MoveWindow(head, 0, 0, w, head_h + 2, FALSE);
	MoveWindow(pane, 0, head_h + 1, w, bottom - head_h - 1, FALSE);
	MoveWindow(lv, 0, 0, w, bottom, FALSE);
	MoveWindow(vhead, 0, 0, w, vhead_h(), FALSE);
	MoveWindow(body, 0, vhead_h(), w, bottom - vhead_h(), FALSE);
	ShowWindow(head, sh ? SW_SHOW : SW_HIDE);
	ShowWindow(pane, sh ? SW_SHOW : SW_HIDE);
	ShowWindow(lv, screen == SCR_LIST || screen == SCR_NONE ? SW_SHOW : SW_HIDE);
	ShowWindow(vhead, screen == SCR_VIEW ? SW_SHOW : SW_HIDE);
	ShowWindow(body, screen == SCR_VIEW ? SW_SHOW : SW_HIDE);
	/* The window may have moved under them with the bar, leaving old bits. */
	InvalidateRect(vhead, NULL, TRUE);
	InvalidateRect(body, NULL, TRUE);
	InvalidateRect(lv, NULL, TRUE);
	InvalidateRect(app_main, NULL, TRUE);
}
#else
static void
layout(void)
{
	RECT r, s;
	int top, bottom, w, view = screen == SCR_VIEW;

	/* Nothing shows over the cover; cover_set(0) lays out again. */
	if (cover != NULL) {
		laid_late = 1;
		return;
	}
	GetClientRect(app_main, &r);
	SendMessageW(sbar, WM_SIZE, 0, 0);
	GetWindowRect(sbar, &s);
	top = bar_h;
	bottom = r.bottom - (s.bottom - s.top);
	w = r.right;
	/* The account's name lines up with the list's column headers. */
	MoveWindow(head, 0, top, PANE_W, head_h + 2, FALSE);
	MoveWindow(pane, 0, top + head_h + 1, PANE_W, bottom - top - head_h - 1, FALSE);
	MoveWindow(lv, PANE_W, top, w - PANE_W, bottom - top, FALSE);
	MoveWindow(vhead, 0, top, w, vhead_h(), FALSE);
	MoveWindow(body, 0, top + vhead_h(), w, bottom - top - vhead_h(), FALSE);
	ShowWindow(head, view ? SW_HIDE : SW_SHOW);
	ShowWindow(pane, view ? SW_HIDE : SW_SHOW);
	ShowWindow(lv, view ? SW_HIDE : SW_SHOW);
	ShowWindow(vhead, view ? SW_SHOW : SW_HIDE);
	ShowWindow(body, view ? SW_SHOW : SW_HIDE);
	CommandBar_Show(bar_list, !view);
	CommandBar_Show(bar_view, view);
	InvalidateRect(app_main, NULL, TRUE);
}
#endif

/* ---- the labels down the left ---- */

static void
pane_fill(void)
{
	char name[PM_IMAP_BOX + 16];
	WCHAR w[PM_IMAP_BOX + 16];
	const pm_imap_box *b;
	int i;

	SendMessageW(pane, WM_SETREDRAW, FALSE, 0);
	SendMessageW(pane, LB_RESETCONTENT, 0, 0);
	for (i = 0; ready && i < V.folders.n; i++) {
		b = &V.folders.b[i];
		pm_folders_show(b->name, b->flags, V.folders.delim, name, PM_IMAP_BOX);
		if (V.qwait[i] > 0) {
			sprintf(name + strlen(name), " (%d)", V.qwait[i]);
		}
		app_wide(w, PM_IMAP_BOX + 16, name, -1);
		SendMessageW(pane, LB_ADDSTRING, 0, (LPARAM)w);
	}
	i = ready ? pm_folders_find(&V.folders, V.folder) : -1;
	SendMessageW(pane, LB_SETCURSEL, (WPARAM)i, 0);
	SendMessageW(pane, WM_SETREDRAW, TRUE, 0);
	InvalidateRect(pane, NULL, TRUE);
}

static void
labels_select(int to)
{
	if (to >= V.folders.n) {
		to = V.folders.n - 1;
	}
	if (to < 0) {
		to = 0;
	}
	lsel = to;
	SendMessageW(pane, LB_SETCURSEL, (WPARAM)lsel, 0);
	show_status();
}

static void
back_to_list(void)
{
	int was = screen;

	screen = SCR_LIST;
#ifdef PM_CE_WM
	(void)was;
	layout();
#else
	if (was == SCR_VIEW || was == SCR_NONE) {
		layout();
	}
#endif
	pane_fill();
	list_select(sel);
	SetFocus(lv);
	show_status();
	enable_buttons();
	applog("Showing list");
}

static void
labels_show(void)
{
	int i = pm_folders_find(&V.folders, V.folder);

	if (screen == SCR_VIEW) {
		screen = SCR_LIST;
		layout();
	}
	screen = SCR_LABELS;
#ifdef PM_CE_WM
	layout();
#endif
	status[0] = 0;
	pane_fill();
	SetFocus(pane);
	labels_select(i >= 0 ? i : 0);
	enable_buttons();
	applog("Showing labels");
}

static void
labels_refresh(void)
{
	busy("Getting the labels");
	shown(pm_eng_labels());
	prog_end();
	pane_fill();
	labels_select(lsel);
}

/* Fetches what's new into the cache and shows the list. */
static int
reload(void)
{
	char s[40];
	int err, n;

	busy("Getting mail");
	err = shown(pm_eng_sync());
	prog_end();
	synced_at = GetTickCount();
	list_fill();
	pane_fill();
	if (err != PM_OK) {
		show_status();
		return err;
	}
	n = V.newn;
	status[0] = 0;
	status_err = 0;
	if (V.alert[0] != 0) {
		sprintf(status, "Alert: %.100s", V.alert);
	} else if (V.note[0] != 0) {
		strncpy(status, V.note, sizeof status - 1);
	} else if (n > 0) {
		sprintf(status, "%d new", n);
	}
	sprintf(s, "Synced: %d new, %d in the list", n, nhdr);
	applog(s);
	if (screen == SCR_VIEW && n > 0 && n < PM_ENG_PAGE) {
		/* The open message moved down with the new ones over it. */
		sel += n;
		cur += n;
	} else if (screen == SCR_LIST && sel > 0 && n > 0 && n < PM_ENG_PAGE) {
		sel += n;
	} else if (screen != SCR_VIEW) {
		sel = 0;
	}
	if (screen == SCR_LIST || screen == SCR_NONE) {
		back_to_list();
	} else {
		if (screen == SCR_LABELS) {
			list_select(sel);
		}
		show_status();
		enable_buttons();
	}
	return PM_OK;
}

/* The folder's cached list at once, then a sync. */
static void
open_folder(const char *name)
{
	char s[PM_IMAP_BOX + 20];
	int err;

	if (strcmp(name, V.folder) == 0) {
		back_to_list();
		return;
	}
	err = pm_eng_folder(name);
	list_fill();
	if (err != PM_OK) {
		say_status("Cache can't be opened", 1);
		return;
	}
	sprintf(s, "Folder %s", name);
	applog(s);
	sel = 0;
	status[0] = 0;
	back_to_list();
	UpdateWindow(app_main);
	reload();
}

/* G then I, T or A: Inbox, or the folder with that SPECIAL-USE flag. */
static void
go_folder(int which)
{
	int i;

	if (which == 0) {
		open_folder("INBOX");
		return;
	}
	for (i = 0; i < V.folders.n; i++) {
		if (V.folders.b[i].flags & which) {
			open_folder(V.folders.b[i].name);
			return;
		}
	}
	say_status(V.folders.n <= 1 ? "No labels yet, get mail first"
		: which == PM_BOX_SENT ? "This server has no Sent folder"
		: "This server has no All Mail folder", 0);
}

/* ---- the message ---- */

/* The open message is read: in the list now, and on the server now or when next connected. */
static void
mark_seen(void)
{
	int err;

	if (V.cur.flags & PM_IMAP_SEEN) {
		return;
	}
	err = pm_eng_change(PM_Q_SEEN, V.cur.uid);
	if (unread > 0) {
		unread--;
	}
	list_fix();
	if (err != PM_OK || !V.online) {
		return;
	}
	busy("Sending changes");
	pm_eng_queue_now(V.cur.uid);
	prog_end();
	list_fix();
}

static int
lines_shown(void)
{
	RECT r;

	GetClientRect(body, &r);
	return r.bottom / (body_h > 0 ? body_h : 13);
}

static int
first_line(void)
{
	return (int)SendMessageW(body, EM_GETFIRSTVISIBLELINE, 0, 0);
}

/* The end of the text (and the footer) is on screen. */
static int
at_end(void)
{
	return first_line() + lines_shown() >= (int)SendMessageW(body, EM_GETLINECOUNT, 0, 0);
}

static void
view_scroll(int by)
{
	SendMessageW(body, EM_LINESCROLL, 0, by);
}

/* The header's rows for the open message: From, To and Cc when known, the
   subject and the attachments. */
static void
vhead_fill(void)
{
	vh_n = 0;
	vh_rows[vh_n++] = VH_FROM;
	if (V.env_have && (V.to[0] != 0 || V.cc[0] != 0)) {
		vh_rows[vh_n++] = VH_TOCC;
	}
	vh_rows[vh_n++] = VH_SUBJ;
	if (V.att[0] != 0) {
		vh_rows[vh_n++] = VH_ATT;
	}
}

/* s at x, y, cut with "..." to fit w pixels. */
static void
draw_fit(HDC dc, const char *s, int x, int y, int w)
{
	static WCHAR t[PM_ENV_LIST + PM_IMAP_SUBJ + 20];
	SIZE sz;
	int n, fit;

	if (w <= 0) {
		return;
	}
	n = app_wide(t, (int)(sizeof t / sizeof t[0]) - 3, s, -1);
	fit = n;
	if (GetTextExtentExPointW(dc, t, n, w, &fit, NULL, &sz) && fit < n) {
		GetTextExtentExPointW(dc, L"...", 3, 0, NULL, NULL, &sz);
		fit = 0;
		GetTextExtentExPointW(dc, t, n, w > sz.cx ? w - sz.cx : 0, &fit, NULL, &sz);
		t[fit] = L'.';
		t[fit + 1] = L'.';
		t[fit + 2] = L'.';
		n = fit + 3;
	}
	ExtTextOutW(dc, x, y, 0, NULL, t, n, NULL);
}

/* "To: ..." or "Cc: ..." cut to w. */
static void
draw_field(HDC dc, const char *name, const char *v, int x, int y, int w)
{
	static char s[PM_ENV_LIST + 8];

	sprintf(s, "%s: %.*s", name, PM_ENV_LIST - 1, v);
	draw_fit(dc, s, x, y, w);
}

static void
vhead_paint(HWND w, HDC dc)
{
	static char s[PM_IMAP_SUBJ + 80];
	char d[PM_IMAP_DATE];
	WCHAR wd[PM_IMAP_DATE];
	RECT r;
	SIZE sz;
	int i, n, x = 4, y = HEAD_PAD, tw, dw;

	GetClientRect(w, &r);
	tw = r.right - 2 * x;
	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
	for (i = 0; i < vh_n; i++, y += text_h) {
		SelectObject(dc, app_ui);
		switch (vh_rows[i]) {
		case VH_FROM:
			n = app_wide(wd, PM_IMAP_DATE, date_fit(V.cur.date, d), -1);
			GetTextExtentExPointW(dc, wd, n, 0, NULL, NULL, &sz);
			dw = sz.cx;
			ExtTextOutW(dc, r.right - x - dw, y, 0, NULL, wd, n, NULL);
			SelectObject(dc, f_bold);
			sprintf(s, "From: %.*s", PM_IMAP_SUBJ, V.cur.from);
			draw_fit(dc, s, x, y, tw - dw - 12);
			break;
		case VH_TOCC:
			if (V.to[0] != 0 && V.cc[0] != 0) {
				draw_field(dc, "To", V.to, x, y, tw / 2 - 8);
				draw_field(dc, "Cc", V.cc, x + tw / 2, y, tw / 2);
			} else {
				draw_field(dc, V.to[0] != 0 ? "To" : "Cc", V.to[0] != 0 ? V.to : V.cc, x, y, tw);
			}
			break;
		case VH_SUBJ:
			SelectObject(dc, f_bold);
			draw_fit(dc, V.cur.subject[0] != 0 ? V.cur.subject : "(no subject)", x, y, tw);
			break;
		default:
			draw_fit(dc, V.att, x, y, tw);
			break;
		}
	}
	r.left = x;
	r.right -= x;
	r.top = y + HEAD_PAD;
	r.bottom = r.top + 1;
	FillRect(dc, &r, GetSysColorBrush(COLOR_BTNSHADOW));
	SelectObject(dc, app_ui);
}

/* A tap on To and Cc or the attachments shows them in full. */
static void
vhead_tap(int y)
{
	static char s[2 * PM_ENV_LIST + PM_ENG_ATT + 20];
	static WCHAR w[2 * PM_ENV_LIST + PM_ENG_ATT + 20];
	int i = (y - HEAD_PAD) / (text_h > 0 ? text_h : 13);

	if (y < HEAD_PAD || i >= vh_n) {
		return;
	}
	s[0] = 0;
	if (vh_rows[i] == VH_TOCC) {
		if (V.to[0] != 0) {
			sprintf(s, "To: %s", V.to);
		}
		if (V.cc[0] != 0) {
			sprintf(s + strlen(s), "%sCc: %s", s[0] != 0 ? "\n\n" : "", V.cc);
		}
	} else if (vh_rows[i] == VH_ATT) {
		strcpy(s, V.att);
	}
	if (s[0] != 0) {
		app_wide(w, (int)(sizeof w / sizeof w[0]), s, -1);
		MessageBoxW(app_main, w, vh_rows[i] == VH_TOCC ? L"To and Cc" : L"Attached", MB_OK);
	}
}

static LRESULT CALLBACK
vhead_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	PAINTSTRUCT ps;

	switch (msg) {
	case WM_PAINT:
		vhead_paint(w, BeginPaint(w, &ps));
		EndPaint(w, &ps);
		return 0;
	case WM_LBUTTONUP:
		if (!prog_busy()) {
			vhead_tap((short)HIWORD(lp));
		}
		return 0;
	default:
		return DefWindowProcW(w, msg, wp, lp);
	}
}

/* The text into the edit, with a line at the end for what's left out. */
static void
body_fill(int keep)
{
	char a[16], s[80];
	unsigned long i;
	int n = 0, top = keep ? first_line() : 0;

	for (i = 0; i < textlen && n < WIDE_MAX - 100; i++) {
		char c = text[i];

		if (c == '\r') {
			continue;
		}
		if (c == '\n') {
			wide[n++] = L'\r';
		}
		wide[n++] = c == '\t' ? L' ' : (WCHAR)(unsigned char)c;
	}
	s[0] = 0;
	if (loading) {
		strcpy(s, "Loading...");
	} else if (!V.has_text) {
		strcpy(s, "No text in this message");
	} else if (has_footer() && text_full()) {
		fmt_size(a, shown_bytes());
		sprintf(s, "Cut off at %s, the limit for one message", a);
	} else if (has_footer()) {
		if (V.restart || V.body_size <= shown_bytes()) {
			strcpy(s, "Load the rest");
		} else {
			fmt_size(a, V.body_size - shown_bytes());
			sprintf(s, "Load the rest (%s more)", a);
		}
	}
	if (s[0] != 0) {
		if (n > 0) {
			wide[n++] = L'\r';
			wide[n++] = L'\n';
			wide[n++] = L'\r';
			wide[n++] = L'\n';
		}
		n += app_wide(wide + n, WIDE_MAX - n, s, -1);
	}
	wide[n] = 0;
	SetWindowTextW(body, wide);
	if (top > 0) {
		view_scroll(top);
	}
}

static void
say_showing(void)
{
	char s[60 + PM_IMAP_SUBJ];

	sprintf(s, "Showing uid %lu, %lu bytes%s", V.cur.uid, textlen, V.more ? ", more to load" : "");
	if (!lock_on()) {
		sprintf(s + strlen(s), ": %s", V.cur.subject);
	}
	applog(s);
}

static void
view_show(void)
{
	screen = SCR_VIEW;
	vhead_fill();
	layout();
	body_fill(0);
	SetFocus(app_main);
	show_status();
	enable_buttons();
}

static void
show_msg(void)
{
	textlen = V.textlen;
	if (!prefs.no_mark) {
		mark_seen();
	}
	view_show();
	say_showing();
}

static void
open_msg(int i)
{
	int err;

	if (i < 0 || i >= nhdr) {
		return;
	}
	cur = i;
	list_select(i);
	status[0] = 0;
	err = pm_eng_open(i);
	if (err == PM_OK) {
		applog("Opened from the cache");
		show_msg();
		return;
	}
	if (err != PM_ERR_NOENT) {
		return;
	}
	textlen = 0;
	loading = 1;
	view_show();
	UpdateWindow(app_main);
	busy("Opening the message");
	err = shown(pm_eng_fetch());
	prog_end();
	loading = 0;
	list_fix();
	if (err != PM_OK) {
		textlen = 0;
		back_to_list();
		return;
	}
	show_msg();
}

static void
load_rest(void)
{
	int err;

	if (!V.has_text || !V.more) {
		return;
	}
	if (text_full()) {
		say_status("No room for more", 0);
		return;
	}
	loading = 1;
	enable_buttons();
	busy("Loading the rest");
	err = shown(pm_eng_rest());
	prog_end();
	loading = 0;
	list_fix();
	textlen = V.textlen;
	body_fill(1);
	show_status();
	enable_buttons();
	if (err == PM_OK) {
		say_showing();
	}
}

static void
view_space(void)
{
	if (at_end() && V.has_text && V.more) {
		load_rest();
	} else {
		view_scroll(lines_shown() - 1);
	}
}

static void
view_step(int by)
{
	int to = cur + by;

	if (to < 0 || to >= nhdr) {
		say_status(by > 0 ? "No older messages" : "No newer messages", 0);
		return;
	}
	open_msg(to);
}

/* ---- acting on a message: archive, delete, label, read or unread ---- */

static int pick_idx[PM_FOLDERS_MAX], npick, pick_sel;

/* Back where the keys were after a dialog or message box. */
static void
focus_back(void)
{
	SetFocus(screen == SCR_LIST ? lv : screen == SCR_LABELS ? pane : app_main);
}

/* Flags of the open folder in the label list, 0 if it isn't there. */
static int
folder_flags(void)
{
	int i = pm_folders_find(&V.folders, V.folder);

	return i >= 0 ? V.folders.b[i].flags : 0;
}

/* Is the open folder the archive (PM_BOX_ALL) or Trash (PM_BOX_TRASH)? Gmail's names if not listed yet. */
static int
folder_is(int which)
{
	if (which == PM_BOX_ALL && V.specials) {
		return strcmp(V.folder, V.allmail) == 0;
	}
	if (folder_flags() & (which == PM_BOX_ALL ? PM_BOX_ALL | PM_BOX_ARCHIVE : which)) {
		return 1;
	}
	return strcmp(V.folder, which == PM_BOX_ALL ? "[Gmail]/All Mail" : "[Gmail]/Trash") == 0;
}

/*
 * Sends what's queued for uid now if there's a session; else it waits for
 * the next check. 1 if nothing for this folder is left waiting.
 */
static int
queue_now(unsigned long uid)
{
	int err;

	if (!V.online) {
		return 0;
	}
	busy("Sending changes");
	err = pm_eng_queue_now(uid);
	prog_end();
	list_fix();
	return err == PM_OK && V.qfolder == 0;
}

static int
confirm_delete(void)
{
	int r;

	mail_modal(1);
	r = MessageBoxW(app_main, L"Delete this message?", L"Delete", MB_YESNO | MB_ICONQUESTION);
	mail_modal(0);

	focus_back();
	return r == IDYES;
}

/* A change the queue couldn't take: the log and the status bar. */
static void
not_queued(const char *what, unsigned long uid, int err, const char *full)
{
	char s[120];

	sprintf(s, "%s uid %lu not queued: %s (%d)", what, uid, pm_err_text(err), err);
	applog(s);
	say_status(err == PM_ERR_NOMEM ? "Too many changes waiting, get mail first" : full, 1);
}

/*
 * Deletes (moves to Trash) or archives message uid: out of the cache and
 * the list at once, through the queue, sent now if connected. 0 if it
 * wasn't, which the status bar says.
 */
static int
remove_msg(int op, unsigned long uid)
{
	char s[100];
	const char *what = op == PM_Q_TRASH ? "Deleted" : "Archived";
	int err, waiting, sent;

	if (op == PM_Q_ARCHIVE && !can_archive()) {
		say_status("This server has no archive folder", 0);
		return 0;
	}
	/* Nothing to do for these; deleting forever is left out. */
	if (folder_is(op == PM_Q_TRASH ? PM_BOX_TRASH : PM_BOX_ALL)) {
		say_status(op == PM_Q_TRASH ? "Already in Trash" : "Already archived", 0);
		return 0;
	}
	if (op == PM_Q_TRASH && prefs.confirm && !confirm_delete()) {
		applog("Delete not confirmed");
		return 0;
	}
	err = pm_eng_change(op, uid);
	list_fix();
	if (err != PM_OK) {
		not_queued(what, uid, err, op == PM_Q_TRASH ? "Storage full, not deleted" : "Storage full, not archived");
		return 0;
	}
	sent = queue_now(uid);
	waiting = V.qfolder;
	sprintf(s, "%s uid %lu, %s, %d waiting, %d in the list", what, uid, sent ? "sent" : "queued", waiting,
		nhdr);
	applog(s);
	if (waiting > 0) {
		sprintf(s, "%s, %d change%s to send", what, waiting, waiting > 1 ? "s" : "");
	} else {
		strcpy(s, what);
	}
	pane_fill();
	say_status(s, 0);
	return 1;
}

/* E, D or # on the list: the selected message goes, and the next one is selected. */
static void
list_remove(int op)
{
	const pm_imap_hdr *h;

	if (screen != SCR_LIST || nhdr == 0 || (h = hdr(sel)) == NULL || !remove_msg(op, h->uid)) {
		return;
	}
	list_select(sel);
	SetFocus(lv);
	show_status();
}

/*
 * E, D or # in the view: the open message goes, then the next (older) one
 * opens. Back to the list when there's none, or when it isn't cached and
 * there's no connection.
 */
static void
view_remove(int op)
{
	const pm_imap_hdr *h;
	char keep[sizeof status];
	int err, at = cur;

	if (!remove_msg(op, V.cur.uid)) {
		return;
	}
	strcpy(keep, status);
	err = status_err;
	/* The message after it now has its place in the list. */
	h = at < nhdr ? hdr(at) : NULL;
	if (h != NULL && (V.online || pm_eng_has_body(h->uid))) {
		open_msg(at);
	} else {
		sel = at < nhdr ? at : nhdr - 1;
		if (sel < 0) {
			sel = 0;
		}
		back_to_list();
	}
	if (status[0] == 0) {
		say_status(keep, err);
	}
}

static void
act_remove(int op)
{
	if (screen == SCR_VIEW) {
		view_remove(op);
	} else {
		list_remove(op);
	}
}

/* Shift+I and Shift+U: the selected message on the list, or the open one, read or unread. */
static void
mark_read(int read)
{
	const pm_imap_hdr *h = act_hdr();
	unsigned long uid;
	char s[60];
	int err;

	if (h == NULL) {
		return;
	}
	uid = h->uid;
	if (((h->flags & PM_IMAP_SEEN) != 0) != read) {
		err = pm_eng_change(read ? PM_Q_SEEN : PM_Q_UNSEEN, uid);
		if (err != PM_OK) {
			list_fix();
			not_queued(read ? "Mark read" : "Mark unread", uid, err, "Storage full, not marked");
			return;
		}
		unread += read ? -1 : 1;
		if (unread < 0) {
			unread = 0;
		}
		list_fix();
		sprintf(s, "Marked uid %lu %s", uid, read ? "read" : "unread");
		applog(s);
		queue_now(uid);
	}
	say_status(read ? "Marked read" : "Marked unread", 0);
}

/* The labels a message can be given: not Inbox, the system folders or the one open. */
static void
pick_build(void)
{
	const pm_imap_box *b;
	int i;

	npick = 0;
	for (i = 0; i < V.folders.n; i++) {
		b = &V.folders.b[i];
		if (b->flags == 0 && !pm_folders_is_inbox(b->name) && strcmp(b->name, V.folder) != 0) {
			pick_idx[npick++] = i;
		}
	}
}

#define IDC_PICK 10

static void
pick_init(HWND d)
{
	char name[PM_IMAP_BOX];
	WCHAR w[PM_IMAP_BOX];
	const pm_imap_box *b;
	HWND l;
	RECT cr;
	int i, wd = 280, ht = 180;

	SetWindowTextW(d, L"Label as");
	MoveWindow(d, app_area.left + (app_area.right - app_area.left - wd) / 2,
		app_area.top + (app_area.bottom - app_area.top - ht) / 2, wd, ht, FALSE);
	GetClientRect(d, &cr);
	l = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_TABSTOP
		| LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 4, 4, cr.right - 8, cr.bottom - 8, d, (HMENU)IDC_PICK,
		app_inst, NULL);
	SendMessageW(l, WM_SETFONT, (WPARAM)app_ui, 0);
	for (i = 0; i < npick; i++) {
		b = &V.folders.b[pick_idx[i]];
		pm_folders_show(b->name, b->flags, V.folders.delim, name, PM_IMAP_BOX);
		app_wide(w, PM_IMAP_BOX, name, -1);
		SendMessageW(l, LB_ADDSTRING, 0, (LPARAM)w);
	}
	SendMessageW(l, LB_SETCURSEL, 0, 0);
#ifdef PM_CE_WM
	wm_dialog(d, NULL);
	wm_flow(d);
#endif
	SetFocus(l);
}

static BOOL CALLBACK
pick_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
	(void)lp;
	switch (msg) {
	case WM_INITDIALOG:
		pick_init(d);
		return FALSE;
	case WM_COMMAND:
		if (LOWORD(wp) == IDOK || (LOWORD(wp) == IDC_PICK && HIWORD(wp) == LBN_DBLCLK)) {
			pick_sel = (int)SendMessageW(GetDlgItem(d, IDC_PICK), LB_GETCURSEL, 0, 0);
			EndDialog(d, IDOK);
			return TRUE;
		}
		if (LOWORD(wp) == IDCANCEL) {
			EndDialog(d, IDCANCEL);
			return TRUE;
		}
		break;
	}
	return FALSE;
}

/* The label picker: a titled dialog with the list and OK in its caption. The pick_idx index, -1 for none. */
static int
pick_run(void)
{
	/* A DLGTEMPLATE with no controls, no menu, class or title (set in pick_init); DWORD aligned. */
	static DWORD tmpl[8];
	DLGTEMPLATE *t = (DLGTEMPLATE *)tmpl;
	int r;

	memset(tmpl, 0, sizeof tmpl);
	t->style = WS_POPUP | WS_VISIBLE | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
#ifndef PM_CE_WM
	t->dwExtendedStyle = WS_EX_CAPTIONOKBTN;
#endif
	t->cx = 150;
	t->cy = 100;
	pick_sel = -1;
	mail_modal(1);
	r = DialogBoxIndirectParamW(app_inst, t, app_main, pick_proc, 0);
	mail_modal(0);
	focus_back();
	return r == IDOK && pick_sel >= 0 && pick_sel < npick ? pick_sel : -1;
}

/* A label picked: added to message uid through the queue, sent now if connected. */
static void
label_add(unsigned long uid, int k)
{
	char name[PM_IMAP_BOX], show[PM_IMAP_BOX], s[60 + 2 * PM_IMAP_BOX];
	int err, waiting, sent;

	strcpy(name, V.folders.b[k].name);
	pm_folders_show(name, V.folders.b[k].flags, V.folders.delim, show, sizeof show);
	err = pm_eng_label(uid, name);
	list_fix();
	if (err != PM_OK) {
		not_queued("Label", uid, err, "Storage full, not labelled");
		return;
	}
	waiting = V.qfolder;
	queue_now(uid);
	/* Sent when it left the queue; the count is of all waiting. */
	sent = V.qfolder < waiting;
	waiting = V.qfolder;
	sprintf(s, "Labelled uid %lu %s, %s, %d waiting", uid, name, sent ? "sent" : "queued", waiting);
	applog(s);
	if (!sent) {
		sprintf(s, "Labelled, %d change%s to send", waiting, waiting > 1 ? "s" : "");
	} else {
		sprintf(s, "Labelled %.*s", PM_IMAP_BOX - 1, show);
	}
	pane_fill();
	say_status(s, 0);
}

/*
 * L or Label...: the selected message on the list, or the open one, gets a
 * label picked from the cached ones, listed first if there are none yet
 * and there's a session.
 */
static void
label_msg(void)
{
	const pm_imap_hdr *h = act_hdr();
	unsigned long uid;
	int k;

	if (h == NULL) {
		return;
	}
	uid = h->uid;
	if (V.folders.n <= 1 && V.online) {
		busy("Getting the labels");
		shown(pm_eng_labels());
		prog_end();
		list_fix();
		pane_fill();
	}
	pick_build();
	if (npick == 0) {
		say_status(V.folders.n <= 1 ? "No labels yet, get mail first" : "No labels to add", 0);
		return;
	}
	applog("Showing labels to add");
	k = pick_run();
	if (k < 0) {
		applog("Label cancelled");
		return;
	}
	label_add(uid, pick_idx[k]);
}

/* The actions for the selected row, as a menu at x, y in the list; its commands come back through command(). */
static void
row_pop(int x, int y)
{
	const pm_imap_hdr *h = hdr(sel);
	HMENU m;
	POINT p;
	char s[48];
	int seen;

	if (h == NULL) {
		return;
	}
	seen = (h->flags & PM_IMAP_SEEN) != 0;
	m = CreatePopupMenu();
	AppendMenuW(m, MF_STRING, ID_ARCHIVE, L"Archive");
	AppendMenuW(m, MF_STRING, ID_DELETE, L"Delete");
	AppendMenuW(m, MF_STRING, ID_LABEL, L"Label...");
	AppendMenuW(m, MF_STRING, seen ? ID_UNREAD : ID_READ, seen ? L"Mark as Unread" : L"Mark as Read");
	AppendMenuW(m, MF_SEPARATOR, 0, NULL);
	AppendMenuW(m, MF_STRING, ID_REPLY, L"Reply");
	AppendMenuW(m, MF_STRING, ID_FORWARD, L"Forward");
	enable_menu(m);
	p.x = x;
	p.y = y;
	ClientToScreen(lv, &p);
	sprintf(s, "Row pop-up at %d,%d", (int)p.x, (int)p.y);
	applog(s);
	if (!TrackPopupMenuEx(m, TPM_LEFTALIGN | TPM_TOPALIGN, p.x, p.y, app_main, NULL)) {
		sprintf(s, "Row pop-up failed: %lu", (unsigned long)GetLastError());
		applog(s);
	}
	DestroyMenu(m);
}

/*
 * A tap and hold on a list row (CE 2.0 has no gesture call for it): the pen
 * held HOLD_MS within HOLD_PX selects the row, and once it's lifted the
 * row's actions pop up there. 0 when the pen came up or moved first, so the
 * list takes the tap as usual.
 */
static int
list_hold(LPARAM lp)
{
	LVHITTESTINFO hit;
	DWORD t0 = GetTickCount();
	int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
	MSG m;

	if (!ready || screen == SCR_VIEW || prog_busy()) {
		return 0;
	}
	/* Hit the first column, as rows only count as hit there. */
	memset(&hit, 0, sizeof hit);
#ifdef PM_CE_WM
	hit.pt.x = WM_S(W_ICON) + 4;
#else
	hit.pt.x = W_ICON + 4;
#endif
	hit.pt.y = y;
	if ((int)SendMessageW(lv, LVM_HITTEST, 0, (LPARAM)&hit) < 0 || hit.iItem < 0 || hit.iItem >= nhdr) {
		return 0;
	}
	SetCapture(lv);
	for (;;) {
		if (PeekMessageW(&m, lv, WM_MOUSEFIRST, WM_MOUSELAST, PM_NOREMOVE)) {
			if (m.message == WM_MOUSEMOVE && abs((short)LOWORD(m.lParam) - x) <= HOLD_PX
				&& abs((short)HIWORD(m.lParam) - y) <= HOLD_PX)
			{
				PeekMessageW(&m, lv, WM_MOUSEMOVE, WM_MOUSEMOVE, PM_REMOVE);
				continue;
			}
			ReleaseCapture();
			return 0;
		}
		if (GetTickCount() - t0 >= HOLD_MS) {
			break;
		}
		Sleep(20);
	}
	if (screen == SCR_LABELS) {
		screen = SCR_LIST;
		status[0] = 0;
	}
	SetFocus(lv);
	list_select(hit.iItem);
	show_status();
	UpdateWindow(lv);
	/* Until the pen comes up, which the list doesn't see. */
	t0 = GetTickCount();
	while (GetTickCount() - t0 < 30000UL) {
		if (PeekMessageW(&m, lv, WM_MOUSEFIRST, WM_MOUSELAST, PM_REMOVE)) {
			if (m.message == WM_LBUTTONUP) {
				break;
			}
			continue;
		}
		Sleep(20);
	}
	ReleaseCapture();
	applog("Hold: pen up");
	row_pop(x, y);
	return 1;
}

/* ---- writing mail: compose_ce.c's window over this one ---- */

const ce_acct *
mail_acct(void)
{
	return &acct;
}

void
mail_busy(const char *title)
{
	busy(title);
}

const char *
mail_net_fail(void)
{
	return net_fail;
}

void
mail_cover(int on)
{
	if (on && !covered) {
		covered = 1;
		CommandBar_Show(bar_list, FALSE);
		CommandBar_Show(bar_view, FALSE);
		ShowWindow(head, SW_HIDE);
		ShowWindow(pane, SW_HIDE);
		ShowWindow(lv, SW_HIDE);
		ShowWindow(vhead, SW_HIDE);
		ShowWindow(body, SW_HIDE);
		ShowWindow(sbar, SW_HIDE);
	} else if (!on && covered) {
		covered = 0;
		ShowWindow(sbar, SW_SHOW);
#ifdef PM_CE_WM
		ShowWindow(bar_list, SW_SHOW);
#endif
		layout();
	}
}

void
mail_compose_done(const char *note, int err)
{
	mail_cover(0);
	if (ready) {
		ndrafts = compose_drafts(acct.address);
	}
	list_fix();
	if (reply_list && screen == SCR_VIEW) {
		back_to_list();
	} else {
		focus_back();
	}
	reply_list = 0;
	say_status(note, err);
}

/* C or New Message. */
static void
write_new(void)
{
	if (ready && !compose_active()) {
		compose_new();
	}
}

/* R, A or F (PM_ENG_RE_*): from the list the message opens first, as the Palm's pop-up does. */
static void
write_reply(int kind)
{
	const pm_imap_hdr *h = act_hdr();
	unsigned long uid;

	if (h == NULL || compose_active()) {
		return;
	}
	uid = h->uid;
	if (screen != SCR_VIEW) {
		open_msg(sel);
		if (screen != SCR_VIEW || V.cur.uid != uid) {
			return;
		}
		reply_list = 1;
	}
	compose_reply(kind);
}

/* ---- the account and starting ---- */

static void
head_text(const WCHAR *w)
{
	HDITEMW it;

	memset(&it, 0, sizeof it);
	it.mask = HDI_TEXT;
	it.pszText = (WCHAR *)w;
	SendMessageW(head, HDM_SETITEMW, 0, (LPARAM)&it);
}

/* The account's name over the labels: Gmail, or the address's domain; with several, the address before the @. */
static void
head_set(void)
{
	const char *at = strchr(acct.address, '@');
	char h[PM_TLS_HOST_MAX];
	WCHAR w[PM_TLS_HOST_MAX];
	int i;

	for (i = 0; acct.imap_host[i] != 0 && i < PM_TLS_HOST_MAX - 1; i++) {
		h[i] = (char)(acct.imap_host[i] >= 'A' && acct.imap_host[i] <= 'Z' ? acct.imap_host[i] + 32
			: acct.imap_host[i]);
	}
	h[i] = 0;
	if (acct_n >= 2 && at != NULL && at > acct.address) {
		i = (int)(at - acct.address);
		if (i > PM_TLS_HOST_MAX - 1) {
			i = PM_TLS_HOST_MAX - 1;
		}
		memcpy(h, acct.address, i);
		h[i] = 0;
		app_wide(w, PM_TLS_HOST_MAX, h, -1);
	} else if (strstr(h, "gmail.com") != NULL || strstr(h, "googlemail.com") != NULL) {
		app_wide(w, PM_TLS_HOST_MAX, "Gmail", -1);
	} else {
		app_wide(w, PM_TLS_HOST_MAX, at != NULL && at[1] != 0 ? at + 1 : acct.imap_host, -1);
	}
	head_text(w);
}

static int
open_account(int idx)
{
	char s[200];
	int err;

	acct_idx = idx;
	if (acct_load(idx, &acct) != PM_OK) {
		say_status("Account can't be read", 1);
		return 0;
	}
	acct_eng(&acct, &eacct);
	net_dial = acct.dial;
	head_set();
	sprintf(s, "Account %d: %.60s at %.40s:%u %s%.40s, dial %s", idx + 1, acct.address,
		acct.imap_host, acct.imap_port, acct.via == PM_VIA_DIRECT ? "TLS on the device"
		: "through ", acct.via == PM_VIA_DIRECT ? "" : eacct.helper_host,
		acct.dial[0] != 0 ? acct.dial : "nothing");
	applog(s);
	err = pm_eng_account(&eacct);
	if (err != PM_OK) {
		sprintf(s, "Cache: %s (%d)", pm_err_text(err), err);
		applog(s);
		say_status("Cache can't be opened", 1);
		return 0;
	}
	cache_ok = 1;
	ready = 1;
	sel = 0;
	ndrafts = compose_drafts(acct.address);
	list_fill();
	return 1;
}

static void
mail_close(void)
{
	head_text(L"");
	if (V.online) {
		busy("Logging out");
		pm_eng_close(1, EXIT_MS);
		prog_end();
	}
	if (cache_ok) {
		pm_eng_cache_close();
		cache_ok = 0;
	}
	acct_wipe(&acct);
	memset(&eacct, 0, sizeof eacct);
	pm_eng_secrets(NULL);
	ready = 0;
	list_fill();
	pane_fill();
}

/* Opens account idx (else the first) and shows its cached list, then gets mail when get is set. */
static void
mail_start(int idx, int get)
{
	char s[60];

	acct_n = acct_count();
	if (idx < 0 || idx >= acct_n) {
		idx = 0;
	}
	screen = SCR_NONE;
	status[0] = 0;
	status_err = 0;
	if (!open_account(idx)) {
		layout();
		return;
	}
	prefs_acct_set(acct.address);
	synced_at = GetTickCount();
	sprintf(s, "Cached: %d in %s", nhdr, V.folder);
	applog(s);
	back_to_list();
	UpdateWindow(app_main);
	if (get) {
		reload();
	}
}

/* The account remembered from last time, else the first. */
static int
remembered(void)
{
	char a[PM_IMAP_USER_MAX + 1];
	int i;

	prefs_acct_get(a, sizeof a);
	i = acct_find(a);
	return i >= 0 ? i : 0;
}

/* File > Accounts: the list with New, Edit and Delete, then the account shown before (or the first). */
static void
accounts(void)
{
	if (prog_busy() || compose_active()) {
		return;
	}
	mail_close();
	screen = SCR_NONE;
	layout();
	show_status();
	mail_modal(1);
	setup_list(app_main, acct_idx);
	if (acct_count() == 0) {
		applog("No accounts left");
		if (setup_run(app_main, 0, 1) != IDOK) {
			mail_modal(0);
			applog("Setup cancelled");
			PostMessageW(app_main, WM_CLOSE, 0, 0);
			return;
		}
	}
	mail_modal(0);
	SetFocus(app_main);
	mail_start(remembered(), !prefs.no_launch);
}

/* Tab and Shift+Tab: the next account (by 1) or the one before (by -1), its cached list, then a sync. */
static void
switch_account(int by)
{
	char s[40];
	int to;

	if (acct_n < 2 || compose_active()) {
		return;
	}
	to = (acct_idx + acct_n + by) % acct_n;
	sprintf(s, "Switching to account %d", to + 1);
	applog(s);
	mail_close();
	sel = 0;
	cur = 0;
	mail_start(to, 1);
}

/* File > Preferences: saved on OK, the message font and Check for mail used at once. */
static void set_body_font(void);
static void check_timer(void);

static void
preferences(void)
{
	int r;

	if (prog_busy()) {
		return;
	}
	mail_modal(1);
	if (lock_convert_pending()) {
		/* A conversion cut short finishes now, with mail closed. */
		mail_hold();
		lock_cache_finish();
	}
	r = prefs_run(app_main);
	if (held) {
		held = 0;
		mail_start(acct_idx, 0);
	}
	if (r == IDOK) {
		set_body_font();
		if (screen == SCR_VIEW) {
			body_fill(1);
		}
		check_timer();
	}
	mail_modal(0);
	focus_back();
}

/* ---- Check for mail ---- */

static void
check_timer(void)
{
	KillTimer(app_main, TIMER_CHECK);
	if (prefs_check_ms() != 0) {
		SetTimer(app_main, TIMER_CHECK, 1000, NULL);
	}
}

/*
 * When due, the same sync as Shift+N, but only on the list or a message
 * with nothing over them: no menu, box, dialog, compose or progress
 * dialog, and the tick straight from the main message loop (a menu or a
 * box runs its own). A failure goes in the status bar; it tries again next time.
 */
static void
check_tick(void)
{
	unsigned long wait = prefs_check_ms();
	char s[40];
	int err;

	if (!idle_tick || wait == 0 || lock_due() || !ready || !cache_ok || loading || prog_busy() || compose_active()
		|| modal_up() || g_on || (screen != SCR_LIST && screen != SCR_VIEW)
		|| GetForegroundWindow() != app_main || GetCapture() != NULL)
	{
		return;
	}
	if ((unsigned long)(GetTickCount() - synced_at) < wait) {
		return;
	}
	applog("Timed check");
	timed = 1;
	err = reload();
	timed = 0;
	synced_at = GetTickCount();
	if (err == PM_OK) {
		sprintf(s, "Timed check: %d new", V.newn);
		applog(s);
	}
}

/* ---- the lock ---- */

int
mail_cache_open(void)
{
	return cache_ok;
}

void
mail_hold(void)
{
	if (ready || cache_ok) {
		mail_close();
		held = 1;
	}
}

/* The window's controls hidden under "pMail is locked" (on), or shown again (off). */
static void
cover_set(int on)
{
	RECT r;
	HWND c;
	int i;

	if (on && cover == NULL) {
		nhidden = 0;
		for (c = GetWindow(app_main, GW_CHILD); c != NULL; c = GetWindow(c, GW_HWNDNEXT)) {
			if (IsWindowVisible(c) && nhidden < HIDDEN_MAX) {
				hidden[nhidden++] = c;
			}
		}
		for (i = 0; i < nhidden; i++) {
			ShowWindow(hidden[i], SW_HIDE);
		}
		GetClientRect(app_main, &r);
		cover = CreateWindowExW(0, L"STATIC", L"pMail is locked", WS_CHILD | WS_VISIBLE | SS_CENTER,
			0, 8, r.right, 20, app_main, NULL, app_inst, NULL);
		if (cover != NULL) {
			SendMessageW(cover, WM_SETFONT, (WPARAM)(f_bold != NULL ? f_bold : app_ui), 0);
		}
		/* No hidden control keeps the keys. */
		SetFocus(app_main);
		UpdateWindow(app_main);
	} else if (!on && cover != NULL) {
		DestroyWindow(cover);
		cover = NULL;
		for (i = 0; i < nhidden; i++) {
			ShowWindow(hidden[i], SW_SHOW);
		}
		nhidden = 0;
		if (laid_late && !compose_active()) {
			layout();
		}
		laid_late = 0;
	}
}

/* The account's password and key read again after an unlock. */
static void
secrets_back(void)
{
	ce_acct *a;

	if (!ready) {
		return;
	}
	a = (ce_acct *)LocalAlloc(LMEM_FIXED, sizeof *a);
	if (a == NULL) {
		return;
	}
	if (acct_load(acct_idx, a) == PM_OK && strcmp(a->address, acct.address) == 0) {
		memcpy(acct.password, a->password, sizeof acct.password);
		memcpy(acct.pair_key, a->pair_key, sizeof acct.pair_key);
		acct.stored = a->stored;
		acct_eng(&acct, &eacct);
		pm_eng_secrets(&eacct);
	}
	acct_wipe(a);
	LocalFree(a);
}

/*
 * The unlock dialog over the covered window. Quit closes pMail (0); Start
 * again leaves the accounts without passwords and opens mail again empty.
 */
static int
unlock(void)
{
	int r;

	if (unlocking || !lock_due()) {
		return 1;
	}
	unlocking = 1;
	g_done();
	cover_set(1);
	mail_modal(1);
	r = lock_run(app_main);
	unlocking = 0;
	if (r == LOCK_QUIT) {
		quit_wanted = 1;
		mail_modal(0);
		return 0;
	}
	cover_set(0);
	if (r == LOCK_AGAIN) {
		/* Start again drops an open compose window, so the main one shows. */
		if (!compose_active()) {
			reply_list = 0;
			mail_cover(0);
		}
		if (held) {
			held = 0;
			acct_n = acct_count();
			mail_start(acct_idx, 0);
		}
	} else {
		secrets_back();
	}
	mail_modal(0);
	SetFocus(app_main);
	return 1;
}

/* Locks now: the connection goes without a word to the server, and the secrets with the key. */
static void
lock_app(const char *why)
{
	applog(why);
	g_done();
	if (V.online) {
		pm_eng_close(0, 0);
	}
	memset(acct.password, 0, sizeof acct.password);
	memset(acct.pair_key, 0, sizeof acct.pair_key);
	memset(eacct.password, 0, sizeof eacct.password);
	memset(eacct.pair_key, 0, sizeof eacct.pair_key);
	pm_eng_secrets(NULL);
	lock_now();
	cover_set(1);
	/* After the cover, as hanging up takes a few seconds. */
	pm_ce_net_close();
}

/*
 * Once a second: locks once the idle time has run out or the device slept,
 * then shows the unlock dialog when pMail is in front. Only from the main
 * message loop with nothing over the window (a menu, box, dialog or the
 * progress dialog), so a lock waits for them to close.
 */
static void
lock_tick(void)
{
	int why = lock_check();

	if (!lock_tick_main || unlocking || modal_up() || prog_busy() || GetCapture() != NULL) {
		return;
	}
	if (why != 0) {
		lock_app(why == LOCK_SLEPT ? "Locked after a sleep" : "Locked after idle");
	}
	if (lock_due() && GetForegroundWindow() == app_main) {
		unlock();
	}
}

int
mail_test_login(ce_acct *a, char *server, unsigned long max)
{
	pm_eng_acct *e;
	char *old;
	int err;

	server[0] = 0;
	e = (pm_eng_acct *)LocalAlloc(LMEM_FIXED, sizeof *e);
	if (e == NULL) {
		return PM_ERR_NOMEM;
	}
	acct_eng(a, e);
	old = net_dial;
	net_dial = a->dial;
	net_fail[0] = 0;
	err = pm_eng_test(e, server, max);
	if (err != PM_OK && err != PM_ERR_CANCEL && net_fail[0] != 0 && server[0] == 0) {
		strncpy(server, net_fail, max - 1);
		server[max - 1] = 0;
	}
	net_dial = old;
	if (V.test_dhe) {
		a->last_dhe = pm_plat_time();
	}
	memset(e, 0, sizeof *e);
	LocalFree(e);
	return err;
}

static void
start(void)
{
	char s[80];

	if (started) {
		return;
	}
	started = 1;
	/* Keep a log decides whether the log is kept. */
	prefs_load();
	applog_open();
	sprintf(s, "pMail for Windows CE, built %lu", (unsigned long)PM_BUILD_TIME);
	applog(s);
	text = (char *)LocalAlloc(LMEM_FIXED, TEXT_MAX);
	wide = (WCHAR *)LocalAlloc(LMEM_FIXED, WIDE_MAX * sizeof *wide);
	if (text == NULL || wide == NULL || pm_eng_start(text, 0) != PM_OK) {
		say_status("Not enough memory to start", 1);
		return;
	}
	if (!pm_eng_rand()) {
		applog("No random generator");
	}
	set_body_font();
	lock_init();
	if (lock_on() && !unlock()) {
		return;
	}
	SetTimer(app_main, TIMER_LOCK, 1000, NULL);
	if (acct_count() == 0) {
		applog("First run");
		if (setup_run(app_main, 0, 1) != IDOK) {
			applog("Setup cancelled");
			PostMessageW(app_main, WM_CLOSE, 0, 0);
			return;
		}
		SetFocus(app_main);
	}
	mail_start(remembered(), !prefs.no_launch);
	check_timer();
}

/* ---- keys ---- */

static void
g_done(void)
{
	if (g_on) {
		g_on = 0;
		KillTimer(app_main, TIMER_G);
		if (strcmp(status, "G") == 0) {
			status[0] = 0;
			show_status();
		}
	}
}

static void
g_key(WCHAR c)
{
	g_done();
	if (c >= 'A' && c <= 'Z') {
		c = (WCHAR)(c - 'A' + 'a');
	}
	switch (c) {
	case 'i':
		go_folder(0);
		break;
	case 'l':
		labels_show();
		break;
	case 't':
		go_folder(PM_BOX_SENT);
		break;
	case 'a':
		go_folder(PM_BOX_ALL);
		break;
	case 'd':
		if (!compose_active()) {
			compose_draft();
		}
		break;
	default:
		break;
	}
}

enum { K_NONE, K_UP, K_DOWN, K_PGUP, K_PGDN, K_TOP, K_END, K_OPEN, K_BACK, K_SPACE,
	K_OLDER, K_NEWER, K_SYNC, K_GO, K_TAB, K_BACKTAB, K_COMPOSE, K_REPLY, K_REPLYALL, K_FORWARD, K_ARCHIVE, K_DELETE, K_LABEL, K_READ, K_UNREAD };

/* k: a K_*, or -1 for a double tap on the list (open what's selected). */
static void
act(int k)
{
	if (k == -1) {
		if (ready && screen == SCR_LIST) {
			open_msg(sel);
		}
		return;
	}
	if (k != K_NONE && status[0] != 0 && !status_err) {
		status[0] = 0;
		show_status();
	}
	if (!ready) {
		return;
	}
	if (k == K_GO && screen != SCR_NONE) {
		g_on = 1;
		SetTimer(app_main, TIMER_G, G_WAIT_MS, NULL);
		say_status("G", 0);
		return;
	}
	if (k != K_NONE) {
		status_err = 0;
	}
	if ((k == K_TAB || k == K_BACKTAB) && acct_n >= 2 && screen != SCR_NONE) {
		switch_account(k == K_TAB ? 1 : -1);
		return;
	}
	if (k == K_COMPOSE && screen != SCR_NONE) {
		write_new();
		return;
	}
	if (k >= K_REPLY && k <= K_FORWARD) {
		write_reply(k == K_REPLY ? PM_ENG_RE_REPLY : k == K_REPLYALL ? PM_ENG_RE_ALL : PM_ENG_RE_FWD);
		return;
	}
	if ((screen == SCR_LIST || screen == SCR_VIEW) && k >= K_ARCHIVE) {
		if (k == K_ARCHIVE || k == K_DELETE) {
			act_remove(k == K_ARCHIVE ? PM_Q_ARCHIVE : PM_Q_TRASH);
		} else if (k == K_LABEL) {
			label_msg();
		} else {
			mark_read(k == K_READ);
		}
		return;
	}
	switch (screen) {
	case SCR_LIST:
		if (k == K_UP || k == K_NEWER) {
			list_move(sel - 1);
		} else if (k == K_DOWN || k == K_OLDER) {
			list_move(sel + 1);
		} else if (k == K_PGUP) {
			list_move(sel - (page() - 1));
		} else if (k == K_PGDN || k == K_SPACE) {
			list_move(sel + (page() - 1));
		} else if (k == K_TOP) {
			list_move(0);
		} else if (k == K_END) {
			list_move(nhdr - 1);
		} else if (k == K_OPEN) {
			open_msg(sel);
		} else if (k == K_SYNC) {
			reload();
		} else if (k == K_TAB) {
			labels_show();
		}
		break;
	case SCR_VIEW:
		if (k == K_UP) {
			view_scroll(-1);
		} else if (k == K_DOWN) {
			view_scroll(1);
		} else if (k == K_PGUP) {
			view_scroll(-(lines_shown() - 1));
		} else if (k == K_PGDN) {
			view_scroll(lines_shown() - 1);
		} else if (k == K_TOP) {
			view_scroll(-30000);
		} else if (k == K_END) {
			view_scroll(30000);
		} else if (k == K_SPACE) {
			view_space();
		} else if (k == K_OPEN) {
			if (at_end() && can_rest()) {
				load_rest();
			}
		} else if (k == K_OLDER) {
			view_step(1);
		} else if (k == K_NEWER) {
			view_step(-1);
		} else if (k == K_SYNC) {
			reload();
		} else if (k == K_BACK) {
			back_to_list();
		}
		break;
	case SCR_LABELS:
		if (k == K_UP || k == K_NEWER) {
			labels_select(lsel - 1);
		} else if (k == K_DOWN || k == K_OLDER) {
			labels_select(lsel + 1);
		} else if (k == K_PGUP) {
			labels_select(lsel - 8);
		} else if (k == K_PGDN || k == K_SPACE) {
			labels_select(lsel + 8);
		} else if (k == K_TOP) {
			labels_select(0);
		} else if (k == K_END) {
			labels_select(V.folders.n - 1);
		} else if (k == K_OPEN) {
			if (lsel < V.folders.n) {
				char name[PM_IMAP_BOX];

				strcpy(name, V.folders.b[lsel].name);
				open_folder(name);
			}
		} else if (k == K_SYNC) {
			labels_refresh();
		} else if (k == K_BACK || k == K_TAB) {
			back_to_list();
		}
		break;
	default:
		if (k == K_OPEN || k == K_SYNC) {
			reload();
		}
		break;
	}
}

static int
shift_down(void)
{
	return GetKeyState(VK_SHIFT) < 0;
}

static int
ctrl_down(void)
{
	return GetKeyState(VK_CONTROL) < 0;
}

/* WM_KEYDOWN: the keys with no character. */
static int
vkey(WPARAM vk)
{
	switch (vk) {
	case VK_UP:
		return ctrl_down() ? K_TOP : shift_down() ? K_PGUP : K_UP;
	case VK_DOWN:
		return ctrl_down() ? K_END : shift_down() ? K_PGDN : K_DOWN;
	case VK_PRIOR:
		return K_PGUP;
	case VK_NEXT:
		return K_PGDN;
	case VK_HOME:
		return K_TOP;
	case VK_END:
		return K_END;
	case VK_RETURN:
		return K_OPEN;
	case VK_ESCAPE:
	case VK_BACK:
		return K_BACK;
	case VK_TAB:
		return shift_down() ? K_BACKTAB : K_TAB;
	default:
		return K_NONE;
	}
}

static int
ckey(WCHAR c)
{
	switch (c) {
	case ' ':
		return K_SPACE;
	case 'o':
	case 'O':
		return K_OPEN;
	case 'u':
		return K_BACK;
	case 'U':
		return shift_down() ? K_UNREAD : K_BACK;
	case 'I':
		return shift_down() ? K_READ : K_NONE;
	case 'e':
	case 'E':
		return K_ARCHIVE;
	case '#':
	case 'd':
	case 'D':
		return K_DELETE;
	case 'l':
	case 'L':
		return K_LABEL;
	case 'c':
	case 'C':
		return K_COMPOSE;
	case 'r':
	case 'R':
		return K_REPLY;
	case 'a':
	case 'A':
		return K_REPLYALL;
	case 'f':
	case 'F':
		return K_FORWARD;
	case 'j':
	case 'J':
	case 'n':
		return K_OLDER;
	case 'N':
		return shift_down() ? K_SYNC : K_OLDER;
	case 'k':
	case 'K':
	case 'p':
	case 'P':
		return K_NEWER;
	case 'g':
	case 'G':
		return K_GO;
	default:
		return K_NONE;
	}
}

static void command(int id);

static int
is_edit(HWND w)
{
	return w == body;
}

/* A key for the main window or one of its controls: 1 when pMail took it. */
static int
on_key(HWND from, UINT msg, WPARAM wp)
{
	int k;

	pm_ce_stir((unsigned long)wp);
	if (prog_busy()) {
		return 1;
	}
	if (msg == WM_KEYDOWN && is_edit(from) && (wp == VK_DELETE || wp == VK_INSERT)) {
		return 1;   /* the edits only show text */
	}
	if (msg == WM_KEYDOWN) {
		if (ctrl_down() && wp >= 'A' && wp <= 'Z') {
			if (wp == 'T') {
				command(ID_OPTIONS);
				return 1;
			}
			if (wp == 'A' && screen == SCR_VIEW) {
				command(ID_SELALL);
				return 1;
			}
			return 0;   /* Ctrl+C in the text goes to the edit */
		}
		k = vkey(wp);
		if (g_on && k != K_NONE) {
			g_done();
			if (wp == VK_ESCAPE) {
				return 1;
			}
		}
		if (k == K_NONE) {
			return 0;
		}
		act(k);
		return 1;
	}
	/* WM_CHAR: in the text only Ctrl+C (3) gets to the edit. */
	if (wp < ' ') {
		return !is_edit(from) || wp != 3;
	}
	if (g_on) {
		g_key((WCHAR)wp);
		return 1;
	}
	if (wp == '?') {
		mail_help(app_main);
		return 1;
	}
	act(ckey((WCHAR)wp));
	return 1;
}

/* A tap on the text's last line, "Load the rest", loads it (once the tap is done). */
static void
body_tap(int y)
{
	DWORD a = 0, b = 0;
	LRESULT pos;
	int last;

	if (prog_busy() || !can_rest()) {
		return;
	}
	SendMessageW(body, EM_GETSEL, (WPARAM)&a, (LPARAM)&b);
	if (a != b) {
		return;
	}
	last = (int)SendMessageW(body, EM_GETLINECOUNT, 0, 0) - 1;
	pos = SendMessageW(body, EM_POSFROMCHAR, (WPARAM)SendMessageW(body, EM_LINEINDEX, (WPARAM)last, 0), 0);
	if (pos != -1 && y >= (short)HIWORD(pos) && y < (short)HIWORD(pos) + body_h) {
		PostMessageW(app_main, WM_COMMAND, ID_REST, 0);
	}
}

/* The controls' keys go through on_key first. */
static LRESULT CALLBACK
sub_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	WNDPROC old = w == lv ? old_lv : w == pane ? old_pane : old_body;
	LRESULT r;

	if ((msg == WM_KEYDOWN || msg == WM_CHAR) && (lock_due() || on_key(w, msg, wp))) {
		return 0;
	}
	if (msg == WM_PASTE || msg == WM_CUT || msg == WM_CLEAR || msg == WM_UNDO) {
		return 0;
	}
	if (msg == WM_LBUTTONDOWN) {
		pm_ce_stir((unsigned long)lp);
		if (w == lv && list_hold(lp)) {
			return 0;
		}
	}
	r = CallWindowProcW(old, w, msg, wp, lp);
	if (msg == WM_LBUTTONUP && w == body) {
		body_tap((short)HIWORD(lp));
	}
	return r;
}

static WNDPROC
subclass(HWND w)
{
	return (WNDPROC)SetWindowLongW(w, GWL_WNDPROC, (LONG)sub_proc);
}

/* ---- the window ---- */

/* The message text in the Message font, and body_h its line height. */
static void
set_body_font(void)
{
	HFONT f = prefs.font == PREFS_FONT_LARGE && f_large != NULL ? f_large : app_ui;
	TEXTMETRICW tm;
	HDC dc;

	SendMessageW(body, WM_SETFONT, (WPARAM)f, TRUE);
	dc = GetDC(body);
	SelectObject(dc, f);
	GetTextMetricsW(dc, &tm);
	ReleaseDC(body, dc);
	body_h = tm.tmHeight + tm.tmExternalLeading;
	SendMessageW(body, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(4, 2));
}


/* Brackets a box that runs its own loop; a close that came meanwhile is done once the last returns. */
void
mail_modal(int on)
{
	modal += on ? 1 : -1;
	lock_input();
	if (modal == 0 && quit_wanted) {
		quit_wanted = 0;
		PostMessageW(app_main, WM_CLOSE, 0, 0);
	}
}

void
mail_idle(void)
{
	InvalidateRect(lv, NULL, FALSE);
	if (modal == 0 && quit_wanted) {
		quit_wanted = 0;
		PostMessageW(app_main, WM_CLOSE, 0, 0);
	}
}

static void
quit(void)
{
	applog("Quit");
	g_done();
	compose_stop();
	if (ready) {
		mail_close();
	}
	pm_eng_stop(0, 0);
	lock_stop();
	pm_eng_quit();
	pm_ce_net_close();
	applog("Stopped");
	applog_close();
	DestroyWindow(app_main);
}

void
mail_help(HWND owner)
{
	mail_modal(1);
	help_keys(owner);
	mail_modal(0);
	if (owner == app_main) {
		focus_back();
	}
}

static void
command(int id)
{
	if (prog_busy()) {
		return;
	}
	g_done();
	switch (id) {
	case ID_OPEN:
		act(K_OPEN);
		break;
	case ID_LABELS:
		if (ready) {
			labels_show();
		}
		break;
	case ID_EXIT:
		PostMessageW(app_main, WM_CLOSE, 0, 0);
		break;
	case ID_CLOSE:
#ifdef PM_CE_WM
		if (screen == SCR_LABELS && ready) {
			back_to_list();
		}
#endif
		if (screen == SCR_VIEW) {
			back_to_list();
		}
		break;
	case ID_REST:
		if (can_rest()) {
			load_rest();
		}
		break;
	case ID_PREV:
		if (screen == SCR_VIEW) {
			view_step(-1);
		}
		break;
	case ID_NEXT:
		if (screen == SCR_VIEW) {
			view_step(1);
		}
		break;
	case ID_COPY:
		SendMessageW(body, WM_COPY, 0, 0);
		break;
	case ID_SELALL:
		SetFocus(body);
		SendMessageW(body, EM_SETSEL, 0, -1);
		break;
	case ID_OPTIONS:
		accounts();
		break;
	case ID_NEXTACCT:
	case ID_PREVACCT:
		if (screen != SCR_NONE) {
			switch_account(id == ID_NEXTACCT ? 1 : -1);
		}
		break;
	case ID_PREFS:
		preferences();
		break;
	case ID_KEYS:
		mail_help(app_main);
		break;
	case ID_ABOUT:
		mail_modal(1);
		help_about(app_main);
		mail_modal(0);
		focus_back();
		break;
	case ID_ARCHIVE:
	case ID_DELETE:
		act_remove(id == ID_ARCHIVE ? PM_Q_ARCHIVE : PM_Q_TRASH);
		break;
	case ID_LABEL:
		label_msg();
		break;
	case ID_READ:
	case ID_UNREAD:
		mark_read(id == ID_READ);
		break;
	case ID_NEW:
		write_new();
		break;
	case ID_DRAFT:
		if (ready && !compose_active()) {
			compose_draft();
		}
		break;
	case ID_REPLY:
	case ID_REPLYALL:
	case ID_FORWARD:
		write_reply(id == ID_REPLY ? PM_ENG_RE_REPLY : id == ID_REPLYALL ? PM_ENG_RE_ALL : PM_ENG_RE_FWD);
		break;
	case ID_GET:
		if (ready) {
			reload();
		}
		break;
	case ID_REFRESH:
		if (ready) {
			labels_refresh();
		}
		break;
	case ID_INBOX:
	case ID_SENT:
	case ID_ALLMAIL:
		if (ready) {
			go_folder(id == ID_INBOX ? 0 : id == ID_SENT ? PM_BOX_SENT : PM_BOX_ALL);
		}
		break;
	default:
		break;
	}
}

static HMENU
popup(const WCHAR *const *items)
{
	HMENU m = CreatePopupMenu();

	for (; *items != NULL; items += 2) {
		if (items[0][0] == 0) {
			AppendMenuW(m, MF_SEPARATOR, 0, NULL);
		} else {
#ifdef PM_CE_WM
			/* No key names on Pocket PC: the text up to the tab. */
			WCHAR t[48];
			int i;

			for (i = 0; i < 47 && items[0][i] != 0 && items[0][i] != L'\t'; i++) {
				t[i] = items[0][i];
			}
			t[i] = 0;
			AppendMenuW(m, MF_STRING, (UINT)items[1], t);
#else
			AppendMenuW(m, MF_STRING, (UINT)items[1], items[0]);
#endif
		}
	}
	return m;
}

#define MI(text, id) text, (const WCHAR *)(id)
#define SEP L"", NULL
#define ACCOUNTS MI(L"Next Accoun&t\tTab", ID_NEXTACCT), MI(L"Pre&vious Account\tShift+Tab", ID_PREVACCT)
#define ACTIONS MI(L"Arc&hive\tE", ID_ARCHIVE), MI(L"&Delete\tD", ID_DELETE), MI(L"La&bel...\tL", ID_LABEL), SEP, \
	MI(L"&Mark as Read\tShift+I", ID_READ), MI(L"Mark as &Unread\tShift+U", ID_UNREAD)

static void
add_button(HWND bar, int bmp, int id, int on)
{
	TBBUTTON b;

	memset(&b, 0, sizeof b);
	b.iBitmap = bmp;
	b.idCommand = id;
	b.fsState = (BYTE)(on ? TBSTATE_ENABLED : 0);
	b.fsStyle = (BYTE)(id == 0 ? TBSTYLE_SEP : TBSTYLE_BUTTON);
	CommandBar_AddButtons(bar, 1, &b);
}

static HWND
make_bar(HWND w, int id, int view)
{
	static const WCHAR *const list_file[] = {
		MI(L"&Open\tEnter", ID_OPEN), SEP, MI(L"&Accounts...\tCtrl+T", ID_OPTIONS),
		MI(L"&Preferences...", ID_PREFS), SEP, ACCOUNTS, SEP, MI(L"E&xit", ID_EXIT), NULL
	};
	static const WCHAR *const view_file[] = {
		MI(L"&Load the Rest\tEnter", ID_REST), SEP, MI(L"&Previous Message\tK", ID_PREV),
		MI(L"&Next Message\tJ", ID_NEXT), SEP, ACCOUNTS, SEP, MI(L"&Close\tEsc", ID_CLOSE), NULL
	};
	static const WCHAR *const view_edit[] = {
		MI(L"&Copy\tCtrl+C", ID_COPY), MI(L"Select &All\tCtrl+A", ID_SELALL), NULL
	};
	static const WCHAR *const mail[] = {
		MI(L"&Get Mail\tShift+N", ID_GET), SEP, MI(L"&New Message\tC", ID_NEW),
		MI(L"Newest &Draft\tG D", ID_DRAFT), MI(L"&Reply\tR", ID_REPLY), MI(L"Reply to A&ll\tA", ID_REPLYALL), MI(L"&Forward\tF", ID_FORWARD), SEP,
		ACTIONS, NULL
	};
	static const WCHAR *const help[] = {
		MI(L"&Keys...\t?", ID_KEYS), MI(L"&About pMail...", ID_ABOUT), NULL
	};
	static const WCHAR *const labels[] = {
		MI(L"&Inbox\tG I", ID_INBOX), MI(L"&Sent\tG T", ID_SENT), MI(L"&All Mail\tG A", ID_ALLMAIL), SEP,
		MI(L"All &Labels...\tG L", ID_LABELS), MI(L"&Refresh Labels", ID_REFRESH), NULL
	};
	HMENU menu = CreateMenu();
#ifndef PM_CE_WM
	HWND bar;
	int tools;
#endif

	AppendMenuW(menu, MF_POPUP | MF_STRING, (UINT)popup(view ? view_file : list_file), L"&File");
	if (view) {
		AppendMenuW(menu, MF_POPUP | MF_STRING, (UINT)popup(view_edit), L"&Edit");
	}
	AppendMenuW(menu, MF_POPUP | MF_STRING, (UINT)popup(mail), L"&Mail");
	AppendMenuW(menu, MF_POPUP | MF_STRING, (UINT)popup(labels), L"&Labels");
	AppendMenuW(menu, MF_POPUP | MF_STRING, (UINT)popup(help), L"&Help");
#ifdef PM_CE_WM
	(void)w;
	(void)id;
	return (HWND)menu;
}

/* The soft keys: Get Mail on the list, Back on a message or the labels, and Menu with the
 * 360LX's menus in it. */
static HMENU
wm_menu(int kind)
{
	HMENU bar = CreateMenu();

	if (kind == SCR_LIST) {
		AppendMenuW(bar, MF_STRING, ID_GET, L"Get Mail");
	} else {
		AppendMenuW(bar, MF_STRING, ID_CLOSE, L"Back");
	}
	AppendMenuW(bar, MF_POPUP | MF_STRING, (UINT)make_bar(NULL, 0, kind == SCR_VIEW), L"Menu");
	return bar;
}
#else
	bar = CommandBar_Create(app_inst, w, id);
	/* With no instance the menu argument is the menu's handle. */
	CommandBar_InsertMenubarEx(bar, NULL, (LPTSTR)menu, 0);
	tools = CommandBar_AddBitmap(bar, app_inst, IDB_TOOLS, BMP_COUNT, 16, 16);
	add_button(bar, 0, 0, 0);
	if (!view) {
		add_button(bar, tools + BMP_GET, ID_GET, 1);
		add_button(bar, 0, 0, 0);
	}
	add_button(bar, tools + BMP_REPLY, ID_REPLY, 0);
	add_button(bar, tools + BMP_REPLYALL, ID_REPLYALL, 0);
	add_button(bar, tools + BMP_FORWARD, ID_FORWARD, 0);
	add_button(bar, 0, 0, 0);
	add_button(bar, tools + BMP_ARCHIVE, ID_ARCHIVE, 0);
	add_button(bar, tools + BMP_LABEL, ID_LABEL, 0);
	add_button(bar, tools + BMP_DELETE, ID_DELETE, 0);
	if (view) {
		add_button(bar, 0, 0, 0);
		add_button(bar, tools + BMP_REST, ID_REST, 1);
		add_button(bar, 0, 0, 0);
		add_button(bar, tools + BMP_PREV, ID_PREV, 1);
		add_button(bar, tools + BMP_NEXT, ID_NEXT, 1);
	}
	CommandBar_AddAdornments(bar, CMDBAR_HELP, 0);
	return bar;
}
#endif

static HWND
make(const WCHAR *cls, DWORD style, DWORD ex, int id)
{
	HWND c = CreateWindowExW(ex, cls, L"", WS_CHILD | style, 0, 0, 10, 10, app_main, (HMENU)id, app_inst,
		NULL);

	if (c != NULL) {
		SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
	}
	return c;
}

static void
make_controls(HWND w)
{
	static const WCHAR *const heads[] = { L"", L"From", L"Subject", L"Date", L"Size" };
	static const int fmts[] = { LVCFMT_LEFT, LVCFMT_LEFT, LVCFMT_LEFT, LVCFMT_LEFT, LVCFMT_RIGHT };
	int widths[5], parts[2], i;
	LVCOLUMNW col;
	RECT r;

	app_main = w;
#ifdef PM_CE_WM
	wm_screen_bar();
#else
	bar_list = make_bar(w, IDC_BAR_LIST, 0);
	bar_view = make_bar(w, IDC_BAR_VIEW, 1);
	bar_h = CommandBar_Height(bar_list);
#endif
	sbar = CreateStatusWindowW(WS_CHILD | WS_VISIBLE, L"", w, IDC_STATUS);
	GetClientRect(w, &r);
#ifdef PM_CE_ARM
	app_cx = r.right;
#endif
	parts[0] = r.right * 3 / 5;
	parts[1] = -1;
	SendMessageW(sbar, SB_SETPARTS, 2, (LPARAM)parts);

	pane = make(L"LISTBOX", WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 0,
		IDC_PANE);
	lv = make(WC_LISTVIEWW, WS_VISIBLE | WS_BORDER | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, 0,
		IDC_LIST);
	SendMessageW(lv, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT);
#ifdef PM_CE_WM
	icons = ImageList_Create(WM_S(16), WM_S(16), ILC_COLOR | ILC_MASK, 2, 0);
	icons_tall = ImageList_Create(1, 2 * text_h + 5, ILC_COLOR, 1, 0);
#else
	icons = ImageList_Create(16, 16, ILC_COLOR | ILC_MASK, 2, 0);
#endif
	if (icons != NULL) {
		HBITMAP b = LoadBitmapW(app_inst, MAKEINTRESOURCEW(IDB_LIST));

#ifdef PM_CE_WM
		b = wm_scaled(b);
#endif
		ImageList_AddMasked(icons, b, RGB(255, 0, 255));
		DeleteObject(b);
		SendMessageW(lv, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)icons);
	}
#ifdef PM_CE_WM
	widths[COL_ICON] = WM_S(W_ICON);
#else
	widths[COL_ICON] = W_ICON;
#endif
	widths[COL_FROM] = W_FROM;
	widths[COL_DATE] = W_DATE;
	widths[COL_SIZE] = W_SIZE;
#ifdef PM_CE_WM
	widths[COL_SUBJ] = r.right - WM_S(W_ICON) - W_FROM - W_DATE - W_SIZE - GetSystemMetrics(SM_CXVSCROLL) - 4;
#else
	widths[COL_SUBJ] = r.right - PANE_W - W_ICON - W_FROM - W_DATE - W_SIZE - GetSystemMetrics(SM_CXVSCROLL)
		- 4;
#endif
	memset(&col, 0, sizeof col);
	col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
	for (i = 0; i < 5; i++) {
		col.fmt = fmts[i];
		col.cx = widths[i];
		col.pszText = (WCHAR *)heads[i];
		col.iSubItem = i;
		SendMessageW(lv, LVM_INSERTCOLUMNW, (WPARAM)i, (LPARAM)&col);
	}
	{
		HWND lh = (HWND)SendMessageW(lv, LVM_GETHEADER, 0, 0);
		HDITEMW hi;
		RECT hr;

		if (lh != NULL && GetWindowRect(lh, &hr) && hr.bottom > hr.top) {
			head_h = hr.bottom - hr.top;
		}
		head = make(WC_HEADERW, WS_VISIBLE | WS_BORDER, 0, IDC_HEAD);
		memset(&hi, 0, sizeof hi);
		hi.mask = HDI_TEXT | HDI_WIDTH | HDI_FORMAT;
		hi.fmt = HDF_LEFT | HDF_STRING;
		hi.cxy = PANE_W;
		hi.pszText = L"";
		SendMessageW(head, HDM_INSERTITEMW, 0, (LPARAM)&hi);
	}

	vhead = make(L"pMailHead", 0, 0, IDC_VHEAD);
	/* Not ES_READONLY, which CE draws grey: sub_proc keeps the text from changing. */
	body = make(L"EDIT", WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL, 0, IDC_BODY);
	SendMessageW(body, EM_LIMITTEXT, 0, 0);
	SendMessageW(body, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(4, 2));

	old_lv = subclass(lv);
	old_pane = subclass(pane);
	old_body = subclass(body);
	layout();
}

static void
make_fonts(void)
{
	TEXTMETRICW tm;
	LOGFONTW lf;
	HDC dc;

	app_ui = (HFONT)GetStockObject(SYSTEM_FONT);
	dc = GetDC(NULL);
	SelectObject(dc, app_ui);
	GetTextMetricsW(dc, &tm);
	memset(&lf, 0, sizeof lf);
	lf.lfHeight = tm.tmHeight;
	lf.lfWeight = FW_BOLD;
	lf.lfCharSet = ANSI_CHARSET;
	GetTextFaceW(dc, LF_FACESIZE, lf.lfFaceName);
	ReleaseDC(NULL, dc);
	text_h = tm.tmHeight + tm.tmExternalLeading;
	f_bold = CreateFontIndirectW(&lf);
	app_bold = f_bold;
	/* Message font Large: the same face a third taller, for the message text. */
	lf.lfHeight = tm.tmHeight * 4 / 3;
	lf.lfWeight = FW_NORMAL;
	f_large = CreateFontIndirectW(&lf);
	body_h = text_h;
}

static LRESULT CALLBACK
wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_CREATE:
		make_controls(w);
		PostMessageW(w, WM_APP_START, 0, 0);
		return 0;
	case WM_APP_START:
		start();
		return 0;
#ifdef PM_CE_WM
	case WM_SIZE:
		/* Turned, or the SIP up or down. */
		if (lv != NULL && !compose_active()) {
			layout();
		}
		return 0;
	case WM_ACTIVATE:
	case WM_SETTINGCHANGE:
		wm_shell_msg(w, msg, wp, lp);
		break;
#endif
	case WM_SETFOCUS:
		/* Locked, the keys stay with the main window. */
		if (cover != NULL || lock_due()) {
			return 0;
		}
		if (compose_active()) {
			compose_focus();
		} else if (screen == SCR_LIST) {
			SetFocus(lv);
		} else if (screen == SCR_LABELS) {
			SetFocus(pane);
		}
		return 0;
	case WM_KEYDOWN:
	case WM_CHAR:
		if (!lock_due()) {
			on_key(w, msg, wp);
		}
		return 0;
	case WM_TIMER:
		if (wp == TIMER_G) {
			g_done();
		} else if (wp == TIMER_CHECK) {
			check_tick();
			idle_tick = 0;
		} else if (wp == TIMER_LOCK) {
			lock_tick();
			lock_tick_main = 0;
		}
		return 0;
	case WM_LBUTTONDOWN:
		pm_ce_stir((unsigned long)lp);
		return 0;
	case WM_NOTIFY:
		if (((NMHDR *)lp)->hwndFrom == lv) {
			return list_notify((NMHDR *)lp);
		}
		break;
	case WM_HELP:
		if (!prog_busy()) {
			mail_help(app_main);
		}
		return 0;
	case WM_INITMENUPOPUP:
		enable_menu((HMENU)wp);
		return 0;
	case WM_COMMAND:
		if (LOWORD(wp) == IDC_PANE) {
			/* A tap on a label opens it; keys move the selection without a notice. */
			if (HIWORD(wp) == LBN_SELCHANGE && ready && !prog_busy()) {
				int i = (int)SendMessageW(pane, LB_GETCURSEL, 0, 0);

				if (i >= 0 && i < V.folders.n) {
					char name[PM_IMAP_BOX];

					lsel = i;
					strcpy(name, V.folders.b[i].name);
					open_folder(name);
				}
			}
			return 0;
		}
		if (!lock_due()) {
			command(LOWORD(wp));
		}
		return 0;
	case WM_CLOSE:
		if (modal > 0 || prog_busy()) {
			quit_wanted = 1;
		} else {
			quit();
		}
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(w, msg, wp, lp);
}

int WINAPI
WinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show)
{
	WNDCLASSW wc;
	HWND w;
	MSG m;

	(void)prev;
	(void)cmd;
	app_inst = inst;
	pm_ce_inst = inst;
	pm_ce_log = plat_log;
	InitCommonControls();
#ifdef PM_CE_WM
	wm_init();
	/* One copy: a second start brings the first forward. */
	w = FindWindowW(L"pMail", NULL);
	if (w != NULL) {
		SetForegroundWindow((HWND)((DWORD)w | 1));
		return 0;
	}
#endif
	if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &app_area, 0)) {
		app_area.left = 0;
		app_area.top = 0;
		app_area.right = GetSystemMetrics(SM_CXSCREEN);
		app_area.bottom = GetSystemMetrics(SM_CYSCREEN) - 26;
	}
	make_fonts();
	memset(&wc, 0, sizeof wc);
	wc.lpfnWndProc = wndproc;
	wc.hInstance = inst;
	wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
	wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
	wc.lpszClassName = L"pMail";
	if (!RegisterClassW(&wc)) {
		return 0;
	}
	wc.lpfnWndProc = vhead_proc;
	wc.hIcon = NULL;
	wc.lpszClassName = L"pMailHead";
	if (!RegisterClassW(&wc)) {
		return 0;
	}
	w = CreateWindowExW(0, L"pMail", L"pMail", WS_VISIBLE, app_area.left, app_area.top,
		app_area.right - app_area.left, app_area.bottom - app_area.top, NULL, NULL, inst, NULL);
	if (w == NULL) {
		return 0;
	}
	SendMessageW(w, WM_SETICON, ICON_SMALL,
		(LPARAM)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 16, 16, 0));
	ShowWindow(w, show);
	UpdateWindow(w);
	while (GetMessageW(&m, NULL, 0, 0)) {
		TranslateMessage(&m);
		/* A timed check only from here, not from a menu's or a box's own loop. */
		idle_tick = m.message == WM_TIMER && m.hwnd == w && m.wParam == TIMER_CHECK;
		lock_tick_main = m.message == WM_TIMER && m.hwnd == w && m.wParam == TIMER_LOCK;
		if (m.message == WM_KEYDOWN || m.message == WM_LBUTTONDOWN) {
			lock_input();
		}
		DispatchMessageW(&m);
		idle_tick = 0;
		lock_tick_main = 0;
	}
	return (int)m.wParam;
}
