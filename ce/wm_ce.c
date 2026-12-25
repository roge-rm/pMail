/*
 * Pocket PC (make WM=1): the shell's menu bars, full-screen dialogs, the
 * SIP and the screen's DPI, for the UI in ce/. Only in the WM build.
 * Pocket PC 2003 and later take a menu bar made from a menu handle
 * (SHCMBF_HMENU); on WM5 and later its two top items are the soft keys.
 */
#include <windows.h>
#include <string.h>
#include <aygshell.h>
#include <commctrl.h>

#include "app.h"

#ifndef SHCMBF_HMENU
#define SHCMBF_HMENU 0x0010
#endif

int wm_dpi = 96;

static SHACTIVATEINFO sai;
/* The dialogs scrolling (one may open over another): each one's full height and where it is. */
#define SCROLLS 4
static HWND sc_d[SCROLLS];
static int sc_h[SCROLLS], sc_pos[SCROLLS];
static HWND scroll_d;
static int scroll_h, scroll_pos;

/* Makes d's entry the current one in scroll_d, scroll_h and scroll_pos; 0 when d has none. */
static int
scroll_pick(HWND d)
{
	int i;

	for (i = 0; i < SCROLLS && sc_d[i] != d; i++) {
	}
	if (i == SCROLLS || d == NULL) {
		return 0;
	}
	scroll_d = d;
	scroll_h = sc_h[i];
	scroll_pos = sc_pos[i];
	return 1;
}

static void
scroll_keep(void)
{
	int i;

	for (i = 0; i < SCROLLS && sc_d[i] != scroll_d; i++) {
	}
	if (i < SCROLLS) {
		sc_h[i] = scroll_h;
		sc_pos[i] = scroll_pos;
	}
}

void
wm_init(void)
{
	HDC dc = GetDC(NULL);

	wm_dpi = GetDeviceCaps(dc, LOGPIXELSX);
	ReleaseDC(NULL, dc);
	if (wm_dpi < 96) {
		wm_dpi = 96;
	}
	memset(&sai, 0, sizeof sai);
	sai.cbSize = sizeof sai;
}

HWND
wm_bar(HWND w, HMENU menu)
{
	SHMENUBARINFO mb;

	memset(&mb, 0, sizeof mb);
	mb.cbSize = sizeof mb;
	mb.hwndParent = w;
	mb.dwFlags = SHCMBF_HMENU;
	mb.nToolBarId = (UINT)menu;
	mb.hInstRes = app_inst;
	if (!SHCreateMenuBar(&mb)) {
		return NULL;
	}
	return mb.hwndMB;
}

void
wm_fit(HWND w, HWND bar)
{
	RECT r, b;

	SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0);
	if (bar != NULL && GetWindowRect(bar, &b) && b.top > r.top && b.top < r.bottom) {
		r.bottom = b.top;
	}
	MoveWindow(w, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
}

void
wm_shell_msg(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	/* Each window keeps its own SIP state: the main window and compose. */
	static HWND who[4];
	static SHACTIVATEINFO two[4];
	SHACTIVATEINFO *a = &sai;
	int i;

	if (w != app_main) {
		for (i = 0; i < 4 && who[i] != w; i++) {
		}
		if (i == 4) {
			for (i = 0; i < 4 && who[i] != NULL && IsWindow(who[i]); i++) {
			}
			if (i == 4) {
				i = 0;
			}
			who[i] = w;
			memset(&two[i], 0, sizeof two[i]);
			two[i].cbSize = sizeof two[i];
		}
		a = &two[i];
	}
	if (msg == WM_ACTIVATE) {
		SHHandleWMActivate(w, wp, lp, a, 0);
	} else if (msg == WM_SETTINGCHANGE) {
		SHHandleWMSettingChange(w, wp, lp, a);
	}
}

void
wm_dialog(HWND d, HMENU menu)
{
	wm_dialog_ex(d, menu, 1);
}

void
wm_dialog_ex(HWND d, HMENU menu, int ok)
{
	SHINITDLGINFO di;

	memset(&di, 0, sizeof di);
	di.dwMask = SHIDIM_FLAGS;
	di.hDlg = d;
	di.dwFlags = (ok ? SHIDIF_DONEBUTTON : 0) | SHIDIF_SIZEDLGFULLSCREEN | SHIDIF_SIPDOWN;
	SHInitDialog(&di);
	if (menu != NULL) {
		wm_bar(d, menu);
	} else {
		/* An empty bar over the main window's soft keys, with the SIP button. */
		SHMENUBARINFO mb;

		memset(&mb, 0, sizeof mb);
		mb.cbSize = sizeof mb;
		mb.hwndParent = d;
		mb.dwFlags = SHCMBF_EMPTYBAR;
		SHCreateMenuBar(&mb);
	}
}

static void
scroll_info(HWND d)
{
	SCROLLINFO si;
	RECT r;

	GetClientRect(d, &r);
	memset(&si, 0, sizeof si);
	si.cbSize = sizeof si;
	si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
	si.nMax = scroll_h - 1;
	si.nPage = (UINT)r.bottom;
	si.nPos = scroll_pos;
	SetScrollInfo(d, SB_VERT, &si, TRUE);
}

static void
scroll_by(HWND d, int to)
{
	RECT r;
	int max;

	GetClientRect(d, &r);
	max = scroll_h - r.bottom;
	if (to > max) {
		to = max;
	}
	if (to < 0) {
		to = 0;
	}
	if (to != scroll_pos) {
		ScrollWindowEx(d, 0, scroll_pos - to, NULL, NULL, NULL, NULL,
			SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
		scroll_pos = to;
	}
	scroll_info(d);
	scroll_keep();
}

void
wm_scroll_set(HWND d, int h)
{
	int i;

	for (i = 0; i < SCROLLS && sc_d[i] != d; i++) {
	}
	if (i == SCROLLS) {
		for (i = 0; i < SCROLLS && sc_d[i] != NULL && IsWindow(sc_d[i]); i++) {
		}
		if (i == SCROLLS) {
			i = 0;
		}
	}
	sc_d[i] = d;
	sc_h[i] = h;
	sc_pos[i] = 0;
	scroll_d = d;
	scroll_h = h;
	scroll_pos = 0;
	scroll_info(d);
}

int
wm_scroll_msg(HWND d, UINT msg, WPARAM wp)
{
	RECT r;
	int to = scroll_pos;

	if (msg != WM_VSCROLL || !scroll_pick(d)) {
		return 0;
	}
	GetClientRect(d, &r);
	switch (LOWORD(wp)) {
	case SB_LINEUP:
		to -= WM_S(20);
		break;
	case SB_LINEDOWN:
		to += WM_S(20);
		break;
	case SB_PAGEUP:
		to -= r.bottom;
		break;
	case SB_PAGEDOWN:
		to += r.bottom;
		break;
	case SB_THUMBTRACK:
	case SB_THUMBPOSITION:
		to = HIWORD(wp);
		break;
	default:
		return 1;
	}
	scroll_by(d, to);
	return 1;
}

void
wm_scroll_to(HWND d, HWND c)
{
	RECT r, cr;
	POINT p;

	if (c == NULL || !scroll_pick(d)) {
		return;
	}
	GetClientRect(d, &r);
	GetWindowRect(c, &cr);
	p.x = cr.left;
	p.y = cr.top;
	ScreenToClient(d, &p);
	if (p.y < 0) {
		scroll_by(d, scroll_pos + p.y - WM_S(4));
	} else if (p.y + (cr.bottom - cr.top) > r.bottom) {
		scroll_by(d, scroll_pos + p.y + (cr.bottom - cr.top) - r.bottom + WM_S(4));
	}
}

void
wm_scroll_sip(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg == WM_SETTINGCHANGE) {
		if (wp == SPI_SETSIPINFO) {
			wm_shell_msg(d, msg, wp, lp);
		}
	} else if (msg == WM_SIZE && scroll_pick(d)) {
		scroll_by(d, scroll_pos);
		wm_scroll_to(d, GetFocus());
	}
}

HBITMAP
wm_scaled(HBITMAP b)
{
	BITMAP bm;
	HDC dc, src, dst;
	HBITMAP big, os, od;
	int k = wm_dpi / 96;

	if (b == NULL || k < 2 || !GetObjectW(b, sizeof bm, &bm)) {
		return b;
	}
	dc = GetDC(NULL);
	src = CreateCompatibleDC(dc);
	dst = CreateCompatibleDC(dc);
	big = CreateCompatibleBitmap(dc, bm.bmWidth * k, bm.bmHeight * k);
	ReleaseDC(NULL, dc);
	if (src == NULL || dst == NULL || big == NULL) {
		if (big != NULL) {
			DeleteObject(big);
		}
		if (src != NULL) {
			DeleteDC(src);
		}
		if (dst != NULL) {
			DeleteDC(dst);
		}
		return b;
	}
	os = (HBITMAP)SelectObject(src, b);
	od = (HBITMAP)SelectObject(dst, big);
	StretchBlt(dst, 0, 0, bm.bmWidth * k, bm.bmHeight * k, src, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
	SelectObject(src, os);
	SelectObject(dst, od);
	DeleteDC(src);
	DeleteDC(dst);
	DeleteObject(b);
	return big;
}

/* ---- wm_flow: a dialog's controls, made for the 360LX, again in one column ---- */

#define FLOW_MAX 48
enum { K_OTHER, K_LABEL, K_GROUP, K_COMBO, K_PUSH, K_TALL };

typedef struct {
	HWND w;
	RECT r;                      /* as made, in the dialog's client */
	int kind, grp, key;
} flow_c;

static flow_c fl[FLOW_MAX];
static int nfl;

/* Class names compared without case. */
static int
cls_is(const WCHAR *a, const WCHAR *b)
{
	for (; *a != 0 && *b != 0; a++, b++) {
		WCHAR x = *a >= 'a' && *a <= 'z' ? *a - 32 : *a, y = *b >= 'a' && *b <= 'z' ? *b - 32 : *b;

		if (x != y) {
			return 0;
		}
	}
	return *a == *b;
}

static int
flow_kind(HWND c)
{
	WCHAR cls[24];
	DWORD st = (DWORD)GetWindowLongW(c, GWL_STYLE);

	cls[0] = 0;
	GetClassNameW(c, cls, 24);
	if (cls_is(cls, L"BUTTON")) {
		if ((st & 0x0F) == BS_GROUPBOX) {
			return K_GROUP;
		}
		return (st & 0x0F) == BS_PUSHBUTTON || (st & 0x0F) == BS_DEFPUSHBUTTON ? K_PUSH : K_OTHER;
	}
	if (cls_is(cls, L"STATIC")) {
		return (st & 0x0F) == SS_ICON ? K_OTHER : K_LABEL;
	}
	if (cls_is(cls, L"COMBOBOX")) {
		return K_COMBO;
	}
	if (cls_is(cls, L"LISTBOX") || cls_is(cls, WC_LISTVIEWW)
		|| (cls_is(cls, L"EDIT") && (st & ES_MULTILINE)))
	{
		return K_TALL;
	}
	return K_OTHER;
}

/* A label's height for width w, its text wrapped. */
static int
label_h(HWND c, int w, int min)
{
	WCHAR t[300];
	RECT r;
	HDC dc;
	HFONT f, of;
	int n = GetWindowTextW(c, t, 300);

	if (n <= 0) {
		return 2 * min;          /* room for a note set later */
	}
	if (w <= 0) {
		return min;
	}
	dc = GetDC(c);
	f = (HFONT)SendMessageW(c, WM_GETFONT, 0, 0);
	of = f != NULL ? (HFONT)SelectObject(dc, f) : NULL;
	r.left = r.top = 0;
	r.right = w;
	r.bottom = 0;
	DrawTextW(dc, t, n, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
	if (of != NULL) {
		SelectObject(dc, of);
	}
	ReleaseDC(c, dc);
	return r.bottom > min ? r.bottom : min;
}

static int
flow_h(const flow_c *c)
{
	int h = c->r.bottom - c->r.top;

	if (c->kind == K_COMBO || c->kind == K_LABEL) {
		return WM_S(20);
	}
	return WM_S(h < 16 ? 16 : h);
}

/* Places them all for width cw (move 0 only measures); the height they take. */
static int
flow_place(int cw, int ch, int move)
{
	int m = WM_S(4), y = m, i = 0, j, k, g = -2, gtop = 0, gi = -1, x0, x1;

	while (i < nfl) {
		flow_c *a = &fl[i];
		int rowh = 0, n, sum = 0, x, w, h, lab, avail;

		if (a->kind == K_GROUP) {
			i++;
			continue;
		}
		if (a->grp != g) {
			if (gi >= 0 && move) {
				MoveWindow(fl[gi].w, m, gtop, cw - 2 * m, y - gtop + m, FALSE);
			}
			if (gi >= 0) {
				y += 3 * m;
			}
			g = a->grp;
			gi = g;
			if (gi >= 0) {
				gtop = y;
				y += WM_S(18);
			}
		}
		x0 = gi >= 0 ? 3 * m : m;
		x1 = gi >= 0 ? cw - 3 * m : cw - m;
		avail = x1 - x0;
		/* The row: the ones after a made within a few pixels of its top. */
		for (n = 1; i + n < nfl && fl[i + n].kind != K_GROUP && fl[i + n].grp == g
			&& fl[i + n].r.top - a->r.top <= 8 && a->r.top - fl[i + n].r.top <= 8; n++) {
		}
		lab = n > 1 && a->kind == K_LABEL;
		for (j = lab ? 1 : 0; j < n; j++) {
			sum += fl[i + j].r.right - fl[i + j].r.left;
		}
		if (sum <= 0) {
			sum = 1;
		}
		for (j = 0; j < n; j++) {
			h = flow_h(&fl[i + j]);
			if (rowh < h) {
				rowh = h;
			}
		}
		if (n == 1 && a->kind == K_LABEL) {
			rowh = label_h(a->w, avail, WM_S(16));
		}
		if (n == 1 && a->kind == K_TALL && i == nfl - 1 && ch - y - m > rowh) {
			rowh = ch - y - m;
		}
		x = x0;
		for (j = 0; j < n; j++) {
			flow_c *c = &fl[i + j];
			int cy = y;

			if (n == 1) {
				w = avail;
				if (c->kind == K_PUSH) {
					w = WM_S(c->r.right - c->r.left);
					if (w > avail) {
						w = avail;
					}
				}
			} else if (lab && j == 0) {
				w = avail * 2 / 5;
			} else {
				w = ((lab ? avail * 3 / 5 : avail) - (n - 1) * m) * (c->r.right - c->r.left) / sum;
			}
			h = c->kind == K_LABEL && n == 1 ? rowh : flow_h(c);
			if (c->kind == K_LABEL && n > 1) {
				cy += (rowh - label_h(c->w, w, 1)) / 2;
				h = rowh - (cy - y);
			}
			if (move) {
				MoveWindow(c->w, x, cy, w, c->kind == K_COMBO ? h + WM_S(100) : h, FALSE);
			}
			x += w + (lab && j == 0 ? 0 : m);
		}
		y += rowh + m;
		i += n;
	}
	if (gi >= 0 && move) {
		MoveWindow(fl[gi].w, m, gtop, cw - 2 * m, y - gtop + m, FALSE);
	}
	if (gi >= 0) {
		y += 2 * m;
	}
	k = y;
	return k;
}

void
wm_flow(HWND d)
{
	RECT cr;
	POINT p;
	HWND c;
	int i, j, h;
	flow_c t;

	nfl = 0;
	for (c = GetWindow(d, GW_CHILD); c != NULL && nfl < FLOW_MAX; c = GetWindow(c, GW_HWNDNEXT)) {
		flow_c *f = &fl[nfl++];

		f->w = c;
		GetWindowRect(c, &f->r);
		p.x = f->r.left;
		p.y = f->r.top;
		ScreenToClient(d, &p);
		f->r.right += p.x - f->r.left;
		f->r.bottom += p.y - f->r.top;
		f->r.left = p.x;
		f->r.top = p.y;
		f->kind = flow_kind(c);
		f->grp = -1;
	}
	/* Each control in the group box around its middle; the groups' order by where they were. */
	for (i = 0; i < nfl; i++) {
		int mx = (fl[i].r.left + fl[i].r.right) / 2, my = (fl[i].r.top + fl[i].r.bottom) / 2;

		fl[i].key = fl[i].r.top * 1024 + fl[i].r.left;
		if (fl[i].kind == K_GROUP) {
			continue;
		}
		for (j = 0; j < nfl; j++) {
			if (fl[j].kind == K_GROUP && mx >= fl[j].r.left && mx < fl[j].r.right && my >= fl[j].r.top
				&& my < fl[j].r.bottom)
			{
				fl[i].grp = j;
				break;
			}
		}
	}
	for (i = 0; i < nfl; i++) {
		int gk = fl[i].grp >= 0 ? fl[fl[i].grp].key : fl[i].key;

		fl[i].key = fl[i].kind == K_GROUP ? fl[i].key : gk;
	}
	/* By group (or own place), then top, then left; insertion sort, there are few. */
	for (i = 1; i < nfl; i++) {
		t = fl[i];
		for (j = i - 1; j >= 0; j--) {
			int before = fl[j].key < t.key || (fl[j].key == t.key && (fl[j].r.top < t.r.top - 8
				|| (fl[j].r.top <= t.r.top + 8 && fl[j].r.left <= t.r.left)));

			if (before) {
				break;
			}
			fl[j + 1] = fl[j];
		}
		fl[j + 1] = t;
	}
	/* The group indexes again after the sort. */
	for (i = 0; i < nfl; i++) {
		if (fl[i].grp >= 0) {
			for (j = 0; j < nfl; j++) {
				if (fl[j].kind == K_GROUP && fl[j].key == fl[i].key) {
					fl[i].grp = j;
					break;
				}
			}
		}
	}
	GetClientRect(d, &cr);
	h = flow_place(cr.right, cr.bottom, 0);
	if (h > cr.bottom) {
		h = flow_place(cr.right - GetSystemMetrics(SM_CXVSCROLL), cr.bottom, 1);
	} else {
		flow_place(cr.right, cr.bottom, 1);
	}
	wm_scroll_set(d, h);
	InvalidateRect(d, NULL, TRUE);
}
