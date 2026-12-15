/*
 * pMail for Windows CE 2.0 (the HP 360LX, 640 x 240). The main window
 * fills the screen above the taskbar, with a command bar holding the
 * Palm's menus and three screens drawn here as on the Palm (palm/mailview.c):
 * the message list, the message view and the folder or label list. The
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

/* Menu commands */
#define ID_REST      101
#define ID_GET       201
#define ID_LABELS    202
#define ID_ACCOUNTS  301

#define TIMER_G      1
#define G_WAIT_MS    2000UL      /* for the key after G */
#define EXIT_MS      2000UL      /* each LOGOUT read or write when leaving */
#define DIAL_MS      120000UL
#define TEXT_MAX     PM_ENG_TEXT_MAX
#define LINES_MAX    3000
#define HEAD_H       17          /* the title row under the command bar */
#define TEXT_X       6
#define W_FROM       170
#define W_DATE       64
#define WM_APP_START (WM_USER + 1)

#define V pm_eng_v

enum { SCR_NONE, SCR_LIST, SCR_VIEW, SCR_LABELS };

RECT app_area;
HINSTANCE app_inst;
HWND app_main;
HFONT app_font, app_bold, app_ui;

static HFONT f_link;
static HWND bar;
static int line_h, bar_h;

static ce_acct acct;
static pm_eng_acct eacct;
static int acct_idx, ready, cache_ok, started;
static int screen = SCR_NONE;
static int nhdr, sel, ltop, cur, lsel, ltop_l;
static unsigned vtop;
static char *text;
static unsigned short *lines;
static unsigned nlines;
static unsigned long textlen;
static int loading;
static char status[120];
static int status_err;
static int g_on;
static char net_fail[80];
static char *net_dial = "";

static void draw_all(void);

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

int
app_width(HDC dc, const char *s, int len)
{
	WCHAR w[300];
	SIZE sz;
	int n;

	n = app_wide(w, 300, s, len);
	sz.cx = 0;
	GetTextExtentExPointW(dc, w, n, 0, NULL, NULL, &sz);
	return sz.cx;
}

void
app_text(HDC dc, const char *s, int len, int x, int y, int w)
{
	WCHAR t[300];
	SIZE sz;
	int n, fit;

	n = app_wide(t, 296, s, len);
	fit = n;
	if (w <= 0) {
		return;
	}
	GetTextExtentExPointW(dc, t, n, w, &fit, NULL, &sz);
	if (fit < n) {
		GetTextExtentExPointW(dc, L"...", 3, 0, NULL, NULL, &sz);
		GetTextExtentExPointW(dc, t, n, w - sz.cx > 0 ? w - sz.cx : 0, &fit, NULL, &sz);
		t[fit] = L'.';
		t[fit + 1] = L'.';
		t[fit + 2] = L'.';
		fit += 3;
	}
	ExtTextOutW(dc, x, y, 0, NULL, t, fit, NULL);
}

/* Right-aligned to end at x. */
static void
text_right(HDC dc, const char *s, int x, int y, int w)
{
	int n = app_width(dc, s, -1);

	if (n > w) {
		n = w;
	}
	app_text(dc, s, -1, x - n, y, w);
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

/* ---- layout ---- */

static void
client(RECT *r)
{
	GetClientRect(app_main, r);
}

static int
row_top(void)
{
	return bar_h + HEAD_H + 1;
}

static int
rows(void)
{
	RECT r;
	int n;

	client(&r);
	n = (r.bottom - row_top()) / line_h;
	return n < 1 ? 1 : n;
}

static int
text_w(void)
{
	RECT r;

	client(&r);
	return r.right - 2 * TEXT_X;
}

/* ---- the view's rows ---- */

static int
has_footer(void)
{
	return !V.has_text || V.more;
}

static int
tocc_rows(void)
{
	return V.env_have && (V.to[0] != 0 || V.cc[0] != 0) ? 1 : 0;
}

static unsigned
hdr_rows(void)
{
	return (unsigned)(2 + tocc_rows() + (V.att[0] != 0));
}

static unsigned
view_rows(void)
{
	return hdr_rows() + nlines + has_footer() + 1;   /* a blank row under the header */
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

/* The screen row of the "Load the rest" line, -1 when it isn't on screen. */
static int
rest_row(void)
{
	int r;

	if (screen != SCR_VIEW || loading || !V.has_text || !V.more || text_full()) {
		return -1;
	}
	r = (int)view_rows() - 1 - (int)vtop;
	return r >= 0 && r < rows() ? r : -1;
}

/* Chars of text from pos that make one line: to a newline (taken too) or the last space that fits. */
static unsigned
fit_line(HDC dc, unsigned long pos, int w)
{
	WCHAR buf[320];
	SIZE sz;
	unsigned long i;
	int n, fit, k, nl;

	nl = 0;
	for (n = 0, i = pos; i < textlen && n < 300; i++, n++) {
		char c = text[i];

		if (c == '\n') {
			nl = 1;
			break;
		}
		buf[n] = c == '\t' || c == '\r' ? L' ' : (WCHAR)(unsigned char)c;
	}
	if (n == 0) {
		return nl ? 1 : 1;
	}
	fit = n;
	GetTextExtentExPointW(dc, buf, n, w, &fit, NULL, &sz);
	if (fit >= n) {
		return (unsigned)(n + nl);
	}
	for (k = fit; k > 0 && buf[k] != L' '; k--) {
	}
	if (k > 0) {
		return (unsigned)(k + 1);
	}
	return (unsigned)(fit > 0 ? fit : 1);
}

static void
wrap(void)
{
	HDC dc;
	unsigned long pos;
	int w;

	dc = GetDC(app_main);
	SelectObject(dc, app_font);
	w = text_w();
	nlines = 0;
	pos = 0;
	while (pos < textlen && nlines < LINES_MAX) {
		lines[nlines++] = (unsigned short)pos;
		pos += fit_line(dc, pos, w);
	}
	ReleaseDC(app_main, dc);
}

/* ---- drawing ---- */

static void
title_left(char *l, const char *what)
{
	sprintf(l, "%.60s", what);
}

static void
draw_head(HDC dc)
{
	RECT r;
	char l[PM_IMAP_BOX + 8], rt[140], a[16], b[16];
	int x;

	client(&r);
	r.top = bar_h;
	r.bottom = bar_h + HEAD_H;
	FillRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
	if (screen == SCR_NONE) {
		strcpy(l, "pMail");
	} else if (screen == SCR_LABELS) {
		strcpy(l, "Labels");
	} else {
		char f[PM_IMAP_BOX];

		pm_folders_show(V.folder, 0, V.folders.delim, f, sizeof f);
		{
			int i = pm_folders_find(&V.folders, V.folder);

			if (i >= 0) {
				pm_folders_show(V.folder, V.folders.b[i].flags, V.folders.delim, f, sizeof f);
			}
		}
		title_left(l, f);
	}
	rt[0] = 0;
	if (status[0] != 0) {
		strcpy(rt, status);
	} else if (screen == SCR_LIST && nhdr > 0) {
		sprintf(rt, "%d of %d", sel + 1, nhdr);
		if (V.exists > (unsigned long)nhdr) {
			sprintf(rt + strlen(rt), ", %lu in all", V.exists);
		}
	} else if (screen == SCR_VIEW) {
		sprintf(rt, "%d of %d", cur + 1, nhdr);
		if (V.more) {
			fmt_size(a, shown_bytes());
			fmt_size(b, V.body_size);
			sprintf(rt + strlen(rt), ", %s of %s", a, b);
		}
	} else if (screen == SCR_LABELS) {
		sprintf(rt, "%d of %d", lsel + 1, V.folders.n);
	}
	SetBkMode(dc, TRANSPARENT);
	SelectObject(dc, app_bold);
	app_text(dc, l, -1, TEXT_X, bar_h + 2, 240);
	x = TEXT_X + app_width(dc, l, -1) + 12;
	SelectObject(dc, app_font);
	if (ready && x < 300) {
		app_text(dc, acct.address, -1, x, bar_h + 2, 300 - x);
	}
	SelectObject(dc, status_err ? app_bold : app_font);
	text_right(dc, rt, r.right - TEXT_X, bar_h + 2, r.right - 320);
	r.top = bar_h + HEAD_H;
	r.bottom = r.top + 1;
	FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
}

static void
row_rect(int r, RECT *rc)
{
	client(rc);
	rc->top = row_top() + r * line_h;
	rc->bottom = rc->top + line_h;
}

static void
draw_list_row(HDC dc, int i)
{
	pm_imap_hdr h;
	RECT rc;
	char date[PM_IMAP_DATE];
	const char *subj;
	int y, sel_row;

	row_rect(i - ltop, &rc);
	sel_row = i == sel;
	FillRect(dc, &rc, (HBRUSH)GetStockObject(sel_row ? BLACK_BRUSH : WHITE_BRUSH));
	if (pm_eng_hdr(i, &h) != PM_OK) {
		return;
	}
	y = rc.top + 1;
	SetTextColor(dc, sel_row ? RGB(255, 255, 255) : RGB(0, 0, 0));
	SelectObject(dc, (h.flags & PM_IMAP_SEEN) ? app_font : app_bold);
	if (!(h.flags & PM_IMAP_SEEN)) {
		ExtTextOutW(dc, 3, y, 0, NULL, L"\x2022", 1, NULL);
	}
	subj = h.subject[0] != 0 ? h.subject : "(no subject)";
	app_text(dc, h.from, -1, 14, y, W_FROM - 6);
	app_text(dc, subj, -1, 14 + W_FROM, y, rc.right - 14 - W_FROM - W_DATE - 8);
	text_right(dc, date_fit(h.date, date), rc.right - TEXT_X, y, W_DATE);
	SetTextColor(dc, RGB(0, 0, 0));
}

static void
draw_view_row(HDC dc, unsigned i, int r)
{
	RECT rc;
	char s[PM_ENV_LIST + PM_IMAP_SUBJ + 20], a[16], d[PM_IMAP_DATE];
	unsigned long start, end;
	unsigned hr = hdr_rows();
	int y, w;

	row_rect(r, &rc);
	FillRect(dc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
	y = rc.top + 1;
	w = rc.right - 2 * TEXT_X;
	if (i < hr) {
		if (i > 0 && !tocc_rows()) {
			i++;
		}
		SelectObject(dc, app_font);
		if (i == 0) {
			sprintf(s, "From: %s", V.cur.from);
			SelectObject(dc, app_bold);
			app_text(dc, s, -1, TEXT_X, y, w - W_DATE - 10);
			SelectObject(dc, app_font);
			text_right(dc, date_fit(V.cur.date, d), rc.right - TEXT_X, y, W_DATE);
		} else if (i == 1) {
			if (V.to[0] != 0 && V.cc[0] != 0) {
				sprintf(s, "To: %.200s", V.to);
				app_text(dc, s, -1, TEXT_X, y, w / 2 - 8);
				sprintf(s, "Cc: %.200s", V.cc);
				app_text(dc, s, -1, TEXT_X + w / 2, y, w / 2);
			} else {
				sprintf(s, "%s: %.200s", V.to[0] != 0 ? "To" : "Cc", V.to[0] != 0 ? V.to : V.cc);
				app_text(dc, s, -1, TEXT_X, y, w);
			}
		} else if (i == 2) {
			sprintf(s, "Subject: %s", V.cur.subject[0] != 0 ? V.cur.subject : "(no subject)");
			app_text(dc, s, -1, TEXT_X, y, w);
		} else {
			SelectObject(dc, app_bold);
			app_text(dc, V.att, -1, TEXT_X, y, w);
		}
		return;
	}
	if (i == hr) {
		/* The blank row under the header, with a line through it. */
		rc.top += line_h / 2;
		rc.bottom = rc.top + 1;
		rc.left = TEXT_X;
		rc.right -= TEXT_X;
		FillRect(dc, &rc, (HBRUSH)GetStockObject(GRAY_BRUSH));
		return;
	}
	i -= hr + 1;
	SelectObject(dc, app_font);
	if (i < nlines) {
		WCHAR buf[320];
		int n = 0;

		start = lines[i];
		end = i + 1 < nlines ? lines[i + 1] : textlen;
		while (end > start && (text[end - 1] == '\n' || text[end - 1] == ' ' || text[end - 1] == '\r')) {
			end--;
		}
		while (start < end && n < 318) {
			char c = text[start++];

			buf[n++] = c == '\t' || c == '\r' ? L' ' : (WCHAR)(unsigned char)c;
		}
		ExtTextOutW(dc, TEXT_X, y, ETO_CLIPPED, &rc, buf, n, NULL);
		return;
	}
	SelectObject(dc, app_bold);
	if (loading) {
		strcpy(s, "Loading...");
	} else if (!V.has_text) {
		strcpy(s, "No text in this message");
	} else if (text_full()) {
		fmt_size(a, shown_bytes());
		sprintf(s, "Cut off at %s, the limit for one message", a);
	} else {
		if (V.restart || V.body_size <= shown_bytes()) {
			strcpy(s, "Load the rest");
		} else {
			fmt_size(a, V.body_size - shown_bytes());
			sprintf(s, "Load the rest (%s more)", a);
		}
		SelectObject(dc, f_link);
	}
	app_text(dc, s, -1, TEXT_X, y, w);
}

static void
draw_label_row(HDC dc, int i)
{
	RECT rc;
	char name[PM_IMAP_BOX + 4], s[24];
	const pm_imap_box *b;
	int sel_row, open;

	row_rect(i - ltop_l, &rc);
	sel_row = i == lsel;
	FillRect(dc, &rc, (HBRUSH)GetStockObject(sel_row ? BLACK_BRUSH : WHITE_BRUSH));
	if (i >= V.folders.n) {
		return;
	}
	b = &V.folders.b[i];
	open = strcmp(b->name, V.folder) == 0;
	pm_folders_show(b->name, b->flags, V.folders.delim, name, sizeof name);
	SetTextColor(dc, sel_row ? RGB(255, 255, 255) : RGB(0, 0, 0));
	SelectObject(dc, open ? app_bold : app_font);
	app_text(dc, name, -1, 14, rc.top + 1, 400);
	if (V.qwait[i] > 0) {
		sprintf(s, "%d waiting", V.qwait[i]);
		SelectObject(dc, app_font);
		text_right(dc, s, rc.right - TEXT_X, rc.top + 1, 120);
	}
	SetTextColor(dc, RGB(0, 0, 0));
}

static void
set_scroll(void)
{
	SCROLLINFO si;
	int total, top;

	if (screen == SCR_LIST) {
		total = nhdr;
		top = ltop;
	} else if (screen == SCR_VIEW) {
		total = (int)view_rows();
		top = (int)vtop;
	} else if (screen == SCR_LABELS) {
		total = V.folders.n;
		top = ltop_l;
	} else {
		total = 0;
		top = 0;
	}
	memset(&si, 0, sizeof si);
	si.cbSize = sizeof si;
	si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL;
	si.nMin = 0;
	si.nMax = total > 0 ? total - 1 : 0;
	si.nPage = (UINT)rows();
	si.nPos = top;
	SetScrollInfo(app_main, SB_VERT, &si, TRUE);
}

static void
paint(HDC dc, const RECT *upd)
{
	RECT r, b;
	int i, n = rows();

	SetBkMode(dc, TRANSPARENT);
	draw_head(dc);
	client(&r);
	if (screen == SCR_LIST) {
		for (i = 0; i < n; i++) {
			row_rect(i, &b);
			if (b.bottom <= upd->top || b.top >= upd->bottom) {
				continue;
			}
			if (ltop + i < nhdr) {
				draw_list_row(dc, ltop + i);
			} else {
				FillRect(dc, &b, (HBRUSH)GetStockObject(WHITE_BRUSH));
			}
		}
		if (nhdr == 0) {
			SelectObject(dc, app_font);
			app_text(dc, ready ? "No messages" : "", -1, TEXT_X, row_top() + 1, 300);
		}
	} else if (screen == SCR_VIEW) {
		for (i = 0; i < n; i++) {
			row_rect(i, &b);
			if (b.bottom <= upd->top || b.top >= upd->bottom) {
				continue;
			}
			if (vtop + i < view_rows()) {
				draw_view_row(dc, vtop + (unsigned)i, i);
			} else {
				FillRect(dc, &b, (HBRUSH)GetStockObject(WHITE_BRUSH));
			}
		}
	} else if (screen == SCR_LABELS) {
		for (i = 0; i < n; i++) {
			row_rect(i, &b);
			if (b.bottom <= upd->top || b.top >= upd->bottom) {
				continue;
			}
			if (ltop_l + i < V.folders.n) {
				draw_label_row(dc, ltop_l + i);
			} else {
				FillRect(dc, &b, (HBRUSH)GetStockObject(WHITE_BRUSH));
			}
		}
	}
	/* Below the last whole row. */
	b = r;
	b.top = row_top() + n * line_h;
	if (b.top < b.bottom) {
		FillRect(dc, &b, (HBRUSH)GetStockObject(WHITE_BRUSH));
	}
}

static void
draw_all(void)
{
	set_scroll();
	InvalidateRect(app_main, NULL, FALSE);
}

static void
draw_head_only(void)
{
	RECT r;

	client(&r);
	r.top = bar_h;
	r.bottom = bar_h + HEAD_H + 1;
	InvalidateRect(app_main, &r, FALSE);
}

static void
draw_row(int r)
{
	RECT rc;

	if (r < 0 || r >= rows()) {
		return;
	}
	row_rect(r, &rc);
	InvalidateRect(app_main, &rc, FALSE);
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
	draw_head_only();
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
	prog_begin(title);
}

/* Shows what failed in the progress dialog (still up) and on the title row. */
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

static void
list_select(int to)
{
	int n = rows();

	if (to >= nhdr) {
		to = nhdr - 1;
	}
	if (to < 0) {
		to = 0;
	}
	sel = to;
	if (sel < ltop) {
		ltop = sel;
	} else if (sel >= ltop + n) {
		ltop = sel - n + 1;
	}
}

static void
back_to_list(void)
{
	screen = SCR_LIST;
	list_select(sel);
	draw_all();
	applog("Showing list");
}

/* Fetches what's new into the cache and shows the list. */
static void
reload(void)
{
	char s[40];
	int err, n;

	busy("Getting mail");
	err = shown(pm_eng_sync());
	prog_end();
	list_fix();
	if (err != PM_OK) {
		draw_all();
		return;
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
	if (screen == SCR_LIST && sel > 0 && n > 0 && n < PM_ENG_PAGE) {
		ltop += n;
		list_select(sel + n);
	} else if (screen != SCR_VIEW) {
		sel = 0;
		ltop = 0;
	}
	if (screen != SCR_VIEW) {
		back_to_list();
	} else {
		draw_all();
	}
}

/* The open message is read: in the list now, and on the server now or when next connected. */
static void
mark_seen(void)
{
	int err;

	if (V.cur.flags & PM_IMAP_SEEN) {
		return;
	}
	err = pm_eng_change(PM_Q_SEEN, V.cur.uid);
	list_fix();
	if (err != PM_OK || !V.online) {
		return;
	}
	busy("Sending changes");
	pm_eng_queue_now(V.cur.uid);
	prog_end();
	list_fix();
}

static void
say_showing(void)
{
	char s[60 + PM_IMAP_SUBJ];

	sprintf(s, "Showing uid %lu, %u rows, %lu bytes%s: %s", V.cur.uid, view_rows(), textlen,
		V.more ? ", more to load" : "", V.cur.subject);
	applog(s);
}

static void
show_msg(void)
{
	textlen = V.textlen;
	screen = SCR_VIEW;
	wrap();
	mark_seen();
	draw_all();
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
	nlines = 0;
	vtop = 0;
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
	screen = SCR_VIEW;
	loading = 1;
	draw_all();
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
	draw_all();
	busy("Loading the rest");
	err = shown(pm_eng_rest());
	prog_end();
	loading = 0;
	list_fix();
	textlen = V.textlen;
	if (err == PM_OK) {
		wrap();
	}
	draw_all();
	if (err == PM_OK) {
		say_showing();
	}
}

static void
view_scroll(int by)
{
	int top, max;

	max = (int)view_rows() - rows();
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
	if ((unsigned)top != vtop) {
		vtop = (unsigned)top;
		draw_all();
	}
}

static void
view_space(void)
{
	if (vtop + rows() >= view_rows() && V.has_text && V.more) {
		load_rest();
	} else {
		view_scroll(rows() - 1);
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

static void
list_move(int to)
{
	int otop = ltop, osel = sel;

	if (nhdr == 0) {
		return;
	}
	list_select(to);
	if (ltop != otop) {
		draw_all();
	} else if (sel != osel) {
		draw_row(osel - ltop);
		draw_row(sel - ltop);
		draw_head_only();
	}
}

/* ---- labels ---- */

static void
labels_select(int to)
{
	int n = rows();

	if (to >= V.folders.n) {
		to = V.folders.n - 1;
	}
	if (to < 0) {
		to = 0;
	}
	lsel = to;
	if (lsel < ltop_l) {
		ltop_l = lsel;
	} else if (lsel >= ltop_l + n) {
		ltop_l = lsel - n + 1;
	}
}

static void
labels_show(void)
{
	int i = pm_folders_find(&V.folders, V.folder);

	screen = SCR_LABELS;
	status[0] = 0;
	ltop_l = 0;
	labels_select(i >= 0 ? i : 0);
	draw_all();
	applog("Showing labels");
}

static void
labels_move(int to)
{
	int otop = ltop_l, osel = lsel;

	labels_select(to);
	if (ltop_l != otop) {
		draw_all();
	} else if (lsel != osel) {
		draw_row(osel - ltop_l);
		draw_row(lsel - ltop_l);
		draw_head_only();
	}
}

static void
labels_refresh(void)
{
	busy("Getting the labels");
	shown(pm_eng_labels());
	prog_end();
	labels_select(lsel);
	draw_all();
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
	list_fix();
	if (err != PM_OK) {
		say_status("Cache can't be opened", 1);
		return;
	}
	sprintf(s, "Folder %s", name);
	applog(s);
	sel = 0;
	ltop = 0;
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

/* ---- the account and starting ---- */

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
	nhdr = V.nhdr;
	sel = 0;
	ltop = 0;
	return 1;
}

static void
mail_close(void)
{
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
}

static void
mail_start(void)
{
	char s[60];

	if (!open_account(0)) {
		screen = SCR_NONE;
		draw_all();
		return;
	}
	sprintf(s, "Cached: %d in %s", nhdr, V.folder);
	applog(s);
	screen = SCR_LIST;
	back_to_list();
	UpdateWindow(app_main);
	reload();
}

/* Settings for the one account (several are 11c3's): the form, then the account again. */
static void
accounts(void)
{
	int r;

	if (prog_busy()) {
		return;
	}
	mail_close();
	screen = SCR_NONE;
	draw_all();
	r = setup_run(app_main, 0, 0);
	SetFocus(app_main);
	(void)r;
	mail_start();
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
	applog_open();
	sprintf(s, "pMail for Windows CE, built %lu", (unsigned long)PM_BUILD_TIME);
	applog(s);
	text = (char *)LocalAlloc(LMEM_FIXED, TEXT_MAX);
	lines = (unsigned short *)LocalAlloc(LMEM_FIXED, LINES_MAX * sizeof *lines);
	if (text == NULL || lines == NULL || pm_eng_start(text, 0) != PM_OK) {
		say_status("Not enough memory to start", 1);
		return;
	}
	if (!pm_eng_rand()) {
		applog("No random generator");
	}
	if (acct_count() == 0) {
		applog("First run");
		if (setup_run(app_main, 0, 1) != IDOK) {
			applog("Setup cancelled");
			DestroyWindow(app_main);
			return;
		}
		SetFocus(app_main);
	}
	mail_start();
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
			draw_head_only();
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
	default:
		break;
	}
}

enum { K_NONE, K_UP, K_DOWN, K_PGUP, K_PGDN, K_TOP, K_END, K_OPEN, K_BACK, K_SPACE,
	K_OLDER, K_NEWER, K_SYNC, K_GO };

static void
act(int k)
{
	if (k != K_NONE && status[0] != 0 && !status_err) {
		status[0] = 0;
		draw_head_only();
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
	switch (screen) {
	case SCR_LIST:
		if (k == K_UP || k == K_NEWER) {
			list_move(sel - 1);
		} else if (k == K_DOWN || k == K_OLDER) {
			list_move(sel + 1);
		} else if (k == K_PGUP) {
			list_move(sel - (rows() - 1));
		} else if (k == K_PGDN || k == K_SPACE) {
			list_move(sel + (rows() - 1));
		} else if (k == K_TOP) {
			list_move(0);
		} else if (k == K_END) {
			list_move(nhdr - 1);
		} else if (k == K_OPEN) {
			open_msg(sel);
		} else if (k == K_SYNC) {
			reload();
		}
		break;
	case SCR_VIEW:
		if (k == K_UP) {
			view_scroll(-1);
		} else if (k == K_DOWN) {
			view_scroll(1);
		} else if (k == K_PGUP) {
			view_scroll(-(rows() - 1));
		} else if (k == K_PGDN) {
			view_scroll(rows() - 1);
		} else if (k == K_TOP) {
			view_scroll(-(int)view_rows());
		} else if (k == K_END) {
			view_scroll((int)view_rows());
		} else if (k == K_SPACE) {
			view_space();
		} else if (k == K_OPEN) {
			if (rest_row() >= 0) {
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
			labels_move(lsel - 1);
		} else if (k == K_DOWN || k == K_OLDER) {
			labels_move(lsel + 1);
		} else if (k == K_PGUP) {
			labels_move(lsel - (rows() - 1));
		} else if (k == K_PGDN || k == K_SPACE) {
			labels_move(lsel + (rows() - 1));
		} else if (k == K_OPEN) {
			if (lsel < V.folders.n) {
				char name[PM_IMAP_BOX];

				strcpy(name, V.folders.b[lsel].name);
				open_folder(name);
			}
		} else if (k == K_SYNC) {
			labels_refresh();
		} else if (k == K_BACK) {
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
		return shift_down() ? K_NONE : K_BACK;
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

/* ---- the pen ---- */

static void
tap(int x, int y)
{
	int r;

	(void)x;
	if (!ready || y < row_top()) {
		return;
	}
	r = (y - row_top()) / line_h;
	if (r >= rows()) {
		return;
	}
	if (screen == SCR_LIST && ltop + r < nhdr) {
		list_move(ltop + r);
		UpdateWindow(app_main);
		open_msg(ltop + r);
	} else if (screen == SCR_VIEW && r == rest_row()) {
		load_rest();
	} else if (screen == SCR_LABELS && ltop_l + r < V.folders.n) {
		labels_move(ltop_l + r);
		UpdateWindow(app_main);
		act(K_OPEN);
	}
}

static void
vscroll(int code, int pos)
{
	int n = rows(), top, total;

	if (screen == SCR_LIST) {
		top = ltop;
		total = nhdr;
	} else if (screen == SCR_VIEW) {
		top = (int)vtop;
		total = (int)view_rows();
	} else if (screen == SCR_LABELS) {
		top = ltop_l;
		total = V.folders.n;
	} else {
		return;
	}
	switch (code) {
	case SB_LINEUP: top--; break;
	case SB_LINEDOWN: top++; break;
	case SB_PAGEUP: top -= n - 1; break;
	case SB_PAGEDOWN: top += n - 1; break;
	case SB_THUMBTRACK:
	case SB_THUMBPOSITION: top = pos; break;
	default: return;
	}
	if (top > total - n) {
		top = total - n;
	}
	if (top < 0) {
		top = 0;
	}
	if (screen == SCR_LIST) {
		ltop = top;
		if (sel < ltop) {
			sel = ltop;
		} else if (sel >= ltop + n) {
			sel = ltop + n - 1;
		}
	} else if (screen == SCR_VIEW) {
		vtop = (unsigned)top;
	} else {
		ltop_l = top;
		if (lsel < ltop_l) {
			lsel = ltop_l;
		} else if (lsel >= ltop_l + n) {
			lsel = ltop_l + n - 1;
		}
	}
	draw_all();
}

/* ---- the window ---- */

static void
make_bar(HWND w)
{
	HMENU menu = CreateMenu();
	HMENU msg = CreatePopupMenu();
	HMENU mail = CreatePopupMenu();
	HMENU opt = CreatePopupMenu();

	AppendMenuW(msg, MF_STRING, ID_REST, L"Load the rest");
	AppendMenuW(mail, MF_STRING, ID_GET, L"Get mail\tShift+N");
	AppendMenuW(mail, MF_STRING, ID_LABELS, L"Labels\tG L");
	AppendMenuW(opt, MF_STRING, ID_ACCOUNTS, L"Accounts");
	AppendMenuW(menu, MF_POPUP | MF_STRING, (UINT)msg, L"Message");
	AppendMenuW(menu, MF_POPUP | MF_STRING, (UINT)mail, L"Mail");
	AppendMenuW(menu, MF_POPUP | MF_STRING, (UINT)opt, L"Options");
	bar = CommandBar_Create(app_inst, w, 1);
	/* With no instance the menu argument is the menu's handle. */
	CommandBar_InsertMenubarEx(bar, NULL, (LPTSTR)menu, 0);
	CommandBar_AddAdornments(bar, 0, 0);
	bar_h = CommandBar_Height(bar);
}

static HFONT
font(int h, int weight, int underline)
{
	LOGFONTW lf;

	memset(&lf, 0, sizeof lf);
	lf.lfHeight = -h;
	lf.lfWeight = weight;
	lf.lfUnderline = (BYTE)underline;
	lf.lfCharSet = ANSI_CHARSET;
	lf.lfQuality = DEFAULT_QUALITY;
	wcscpy(lf.lfFaceName, L"Tahoma");
	return CreateFontIndirectW(&lf);
}

static void
make_fonts(void)
{
	TEXTMETRICW tm;
	HDC dc;

	app_font = font(11, FW_NORMAL, 0);
	app_bold = font(11, FW_BOLD, 0);
	f_link = font(11, FW_BOLD, 1);
	app_ui = (HFONT)GetStockObject(SYSTEM_FONT);
	dc = GetDC(NULL);
	SelectObject(dc, app_font);
	GetTextMetricsW(dc, &tm);
	ReleaseDC(NULL, dc);
	line_h = tm.tmHeight + tm.tmExternalLeading + 1;
	if (line_h < 10) {
		line_h = 13;
	}
}

static void
quit(void)
{
	applog("Quit");
	g_done();
	if (ready) {
		mail_close();
	}
	pm_eng_stop(0, 0);
	pm_eng_quit();
	pm_ce_net_close();
	applog("Stopped");
	applog_close();
	DestroyWindow(app_main);
}

static LRESULT CALLBACK
wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	int k;

	switch (msg) {
	case WM_CREATE:
		app_main = w;
		make_bar(w);
		PostMessageW(w, WM_APP_START, 0, 0);
		return 0;
	case WM_APP_START:
		start();
		return 0;
	case WM_PAINT: {
		PAINTSTRUCT ps;
		HDC dc = BeginPaint(w, &ps);

		if (!prog_busy() || screen == SCR_NONE) {
			paint(dc, &ps.rcPaint);
		}
		EndPaint(w, &ps);
		return 0;
	}
	case WM_ERASEBKGND:
		return 1;
	case WM_KEYDOWN:
		pm_ce_stir((unsigned long)wp);
		if (prog_busy()) {
			return 0;
		}
		k = vkey(wp);
		if (g_on && k != K_NONE) {
			g_done();
			if (wp == VK_ESCAPE) {
				return 0;
			}
		}
		if (k != K_NONE) {
			act(k);
		}
		return 0;
	case WM_CHAR:
		pm_ce_stir((unsigned long)wp);
		if (prog_busy() || wp < ' ') {
			return 0;
		}
		if (g_on) {
			g_key((WCHAR)wp);
			return 0;
		}
		act(ckey((WCHAR)wp));
		return 0;
	case WM_TIMER:
		if (wp == TIMER_G) {
			g_done();
		}
		return 0;
	case WM_LBUTTONDOWN:
		pm_ce_stir((unsigned long)lp);
		if (!prog_busy()) {
			tap((short)LOWORD(lp), (short)HIWORD(lp));
		}
		return 0;
	case WM_VSCROLL:
		if (!prog_busy()) {
			vscroll(LOWORD(wp), (short)HIWORD(wp));
		}
		return 0;
	case WM_INITMENUPOPUP:
		EnableMenuItem((HMENU)wp, ID_REST, MF_BYCOMMAND
			| (screen == SCR_VIEW && rest_row() >= -1 && V.has_text && V.more && !text_full()
			? MF_ENABLED : MF_GRAYED));
		return 0;
	case WM_COMMAND:
		if (prog_busy()) {
			return 0;
		}
		switch (LOWORD(wp)) {
		case ID_REST:
			if (screen == SCR_VIEW) {
				load_rest();
			}
			return 0;
		case ID_GET:
			if (ready) {
				reload();
			}
			return 0;
		case ID_LABELS:
			if (ready) {
				labels_show();
			}
			return 0;
		case ID_ACCOUNTS:
			accounts();
			return 0;
		}
		break;
	case WM_CLOSE:
		if (!prog_busy()) {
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
	wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
	wc.lpszClassName = L"pMail";
	if (!RegisterClassW(&wc)) {
		return 0;
	}
	w = CreateWindowExW(0, L"pMail", L"pMail", WS_VISIBLE | WS_VSCROLL, app_area.left,
		app_area.top, app_area.right - app_area.left, app_area.bottom - app_area.top, NULL, NULL,
		inst, NULL);
	if (w == NULL) {
		return 0;
	}
	ShowWindow(w, show);
	UpdateWindow(w);
	while (GetMessageW(&m, NULL, 0, 0)) {
		TranslateMessage(&m);
		DispatchMessageW(&m);
	}
	return (int)m.wParam;
}
