/*
 * Pocket PC (make WM=1): the shell's menu bars, full-screen dialogs, the
 * SIP and the screen's DPI, for the UI in ce/. Only in the WM build.
 * Pocket PC 2003 and later take a menu bar made from a menu handle
 * (SHCMBF_HMENU); on WM5 and later its two top items are the soft keys.
 */
#include <windows.h>
#include <string.h>
#include <aygshell.h>

#include "app.h"

#ifndef SHCMBF_HMENU
#define SHCMBF_HMENU 0x0010
#endif

int wm_dpi = 96;

static SHACTIVATEINFO sai;
static HWND scroll_d;            /* the one dialog scrolling, its full height and where it is */
static int scroll_h, scroll_pos;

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
	if (msg == WM_ACTIVATE) {
		SHHandleWMActivate(w, wp, lp, &sai, 0);
	} else if (msg == WM_SETTINGCHANGE) {
		SHHandleWMSettingChange(w, wp, lp, &sai);
	}
}

void
wm_dialog(HWND d, HMENU menu)
{
	SHINITDLGINFO di;

	memset(&di, 0, sizeof di);
	di.dwMask = SHIDIM_FLAGS;
	di.hDlg = d;
	di.dwFlags = SHIDIF_DONEBUTTON | SHIDIF_SIZEDLGFULLSCREEN | SHIDIF_SIPDOWN;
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
}

void
wm_scroll_set(HWND d, int h)
{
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

	if (d != scroll_d || msg != WM_VSCROLL) {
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

	if (d != scroll_d || c == NULL) {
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
