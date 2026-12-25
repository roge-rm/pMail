/*
 * The keys dialog (? or Help > Keys) and About pMail, both titled dialogs
 * with OK in the caption, made from empty templates in memory. The keys
 * are the Palm's KeysForm (palm/pMail.rcp) in its three groups, with what
 * the 360LX adds, in a report list that scrolls.
 */
#include <windows.h>
#include <commctrl.h>
#include <string.h>

#include "app.h"

#ifndef PM_VERSION
#define PM_VERSION "?"
#endif

#define IDC_KEYS 10
#define IDC_APPICON 11
#define IDC_NAME 12
#define IDC_TEXT 13

/* Key, then what it does; a NULL key leaves a gap between groups. */
static const WCHAR *const keys[] = {
	L"J or N", L"older",
	L"K or P", L"newer",
	L"O, Enter", L"open, or the rest at the end of a message",
	L"U, Esc, Backspace", L"back to the list",
	L"Space", L"a page, then the rest",
	L"Tab", L"next account (with one, the labels)",
	L"Shift+Tab", L"the account before",
	L"Up, Down", L"move or scroll, Shift a page, Ctrl to the end",
	NULL, NULL,
	L"C", L"compose",
	L"R", L"reply",
	L"A", L"reply to all",
	L"F", L"forward",
	L"E", L"archive",
	L"D, #", L"delete",
	L"L", L"label",
	NULL, NULL,
	L"Shift+N", L"get mail",
	L"Shift+I", L"mark read",
	L"Shift+U", L"mark unread",
	L"G then I", L"Inbox",
	L"G then L", L"labels",
	L"G then T", L"Sent",
	L"G then A", L"All Mail",
	L"G then D", L"newest draft",
	NULL, NULL,
	L"Ctrl+T", L"accounts",
	L"?", L"these keys",
	NULL, NULL,
	L"Ctrl+Enter", L"in compose, send",
	L"Ctrl+S", L"in compose, save the draft",
	L"Tab", L"in compose, the next field",
	L"Esc", L"in compose, close",
};

static void
centre(HWND d, int w, int h)
{
	MoveWindow(d, app_area.left + (app_area.right - app_area.left - w) / 2,
		app_area.top + (app_area.bottom - app_area.top - h) / 2, w, h, FALSE);
}

#ifdef PM_CE_WM
static WNDPROC old_keys;

/* The keys text: an edit without ES_READONLY (which WM draws tinted), so nothing may change it. */
static LRESULT CALLBACK
keys_sub(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg == WM_CHAR || msg == WM_PASTE || msg == WM_CUT || msg == WM_CLEAR || msg == WM_UNDO
		|| (msg == WM_KEYDOWN && wp == VK_DELETE))
	{
		return 0;
	}
	return CallWindowProcW(old_keys, w, msg, wp, lp);
}
#endif

static void
keys_init(HWND d)
{
	LVCOLUMNW col;
	LVITEMW it;
	RECT cr;
	HWND l;
	int i, row = 0;

	SetWindowTextW(d, L"Keys");
#ifdef PM_CE_WM
	/* Too narrow for two columns: "Key: what it does" per line in a read-only edit that wraps and scrolls. */
	{
		static WCHAR text[2200];
		int n = 0, k;

		wm_dialog(d, NULL);
		GetClientRect(d, &cr);
		for (i = 0; i < (int)(sizeof keys / sizeof keys[0]); i += 2) {
			if (keys[i] == NULL) {
				k = 2;
				if (n + k < (int)(sizeof text / sizeof text[0])) {
					memcpy(text + n, L"\r\n", k * sizeof(WCHAR));
					n += k;
				}
				continue;
			}
			k = wcslen(keys[i]) + 2 + wcslen(keys[i + 1]) + 2;
			if (n + k >= (int)(sizeof text / sizeof text[0])) {
				break;
			}
			n += wsprintfW(text + n, L"%s: %s\r\n", keys[i], keys[i + 1]);
		}
		text[n] = 0;
		l = CreateWindowExW(0, L"EDIT", text, WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE
			| ES_AUTOVSCROLL, WM_S(4), WM_S(4), cr.right - WM_S(8), cr.bottom - WM_S(8), d,
			(HMENU)IDC_KEYS, app_inst, NULL);
		SendMessageW(l, WM_SETFONT, (WPARAM)app_ui, 0);
		old_keys = (WNDPROC)SetWindowLongW(l, GWL_WNDPROC, (LONG)keys_sub);
		SendMessageW(l, EM_SETSEL, 0, 0);
		SetFocus(l);
		(void)col;
		(void)it;
		(void)row;
		return;
	}
#else
	centre(d, 440, 200);
#endif
	GetClientRect(d, &cr);
	l = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP | LVS_REPORT
		| LVS_SINGLESEL | LVS_NOSORTHEADER, 4, 4, cr.right - 8, cr.bottom - 8, d, (HMENU)IDC_KEYS,
		app_inst, NULL);
	SendMessageW(l, WM_SETFONT, (WPARAM)app_ui, 0);
	SendMessageW(l, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT);
	memset(&col, 0, sizeof col);
	col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
	col.fmt = LVCFMT_LEFT;
	col.cx = 130;
	col.pszText = L"Key";
	SendMessageW(l, LVM_INSERTCOLUMNW, 0, (LPARAM)&col);
	col.cx = cr.right - 4 - col.cx - GetSystemMetrics(SM_CXVSCROLL) - 4;
	col.pszText = L"Does";
	col.iSubItem = 1;
	SendMessageW(l, LVM_INSERTCOLUMNW, 1, (LPARAM)&col);
	memset(&it, 0, sizeof it);
	for (i = 0; i < (int)(sizeof keys / sizeof keys[0]); i += 2) {
		it.mask = LVIF_TEXT;
		it.iItem = row++;
		it.iSubItem = 0;
		it.pszText = (WCHAR *)(keys[i] != NULL ? keys[i] : L"");
		SendMessageW(l, LVM_INSERTITEMW, 0, (LPARAM)&it);
		it.iSubItem = 1;
		it.pszText = (WCHAR *)(keys[i + 1] != NULL ? keys[i + 1] : L"");
		SendMessageW(l, LVM_SETITEMTEXTW, (WPARAM)it.iItem, (LPARAM)&it);
	}
	it.mask = LVIF_STATE;
	it.iItem = 0;
	it.iSubItem = 0;
	it.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
	it.state = LVIS_SELECTED | LVIS_FOCUSED;
	SendMessageW(l, LVM_SETITEMSTATE, 0, (LPARAM)&it);
	SetFocus(l);
}

static HFONT big;
static HICON about_icon;

static void
about_init(HWND d)
{
	static const WCHAR text[] =
		L"A mail client for Palm OS, Windows CE and Windows Mobile.\r\n\r\n"
		L"Free software under the GNU General Public License version 3.\r\n\r\n"
		L"Source: github.com/roge-rm/pMail";
	WCHAR v[40];
	LOGFONTW lf;
	HWND c;
	RECT cr;

	SetWindowTextW(d, L"About pMail");
#ifdef PM_CE_WM
	/* Full screen, the same rows scaled to the screen's DPI, the text wrapped to the width. */
	wm_dialog(d, NULL);
	GetClientRect(d, &cr);
	c = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_ICON, WM_S(10), WM_S(10), WM_S(32),
		WM_S(32), d, (HMENU)IDC_APPICON, app_inst, NULL);
	about_icon = (HICON)LoadImageW(app_inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, WM_S(32), WM_S(32), 0);
	SendMessageW(c, STM_SETIMAGE, IMAGE_ICON, (LPARAM)about_icon);
	memset(&lf, 0, sizeof lf);
	GetObjectW(app_ui, sizeof lf, &lf);
	lf.lfHeight = WM_S(22);
	lf.lfWidth = 0;
	lf.lfWeight = FW_BOLD;
	big = CreateFontIndirectW(&lf);
	c = CreateWindowExW(0, L"STATIC", L"pMail", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, WM_S(52),
		WM_S(8), cr.right - WM_S(56), WM_S(26), d, (HMENU)IDC_NAME, app_inst, NULL);
	SendMessageW(c, WM_SETFONT, (WPARAM)(big != NULL ? big : app_ui), 0);
	app_wide(v, 40, "Version " PM_VERSION, -1);
	c = CreateWindowExW(0, L"STATIC", v, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, WM_S(52), WM_S(32),
		cr.right - WM_S(56), WM_S(16), d, (HMENU)(IDC_TEXT + 1), app_inst, NULL);
	SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
	c = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, WM_S(10),
		WM_S(56), cr.right - WM_S(20), cr.bottom - WM_S(60), d, (HMENU)IDC_TEXT, app_inst, NULL);
	SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
	return;
#endif
	centre(d, 470, 150);
	GetClientRect(d, &cr);
	c = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_ICON, 10, 10, 32, 32, d,
		(HMENU)IDC_APPICON, app_inst, NULL);
	about_icon = (HICON)LoadImageW(app_inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 32, 32, 0);
	SendMessageW(c, STM_SETIMAGE, IMAGE_ICON, (LPARAM)about_icon);
	memset(&lf, 0, sizeof lf);
	GetObjectW(app_ui, sizeof lf, &lf);
	lf.lfHeight = 22;
	lf.lfWidth = 0;
	lf.lfWeight = FW_BOLD;
	big = CreateFontIndirectW(&lf);
	c = CreateWindowExW(0, L"STATIC", L"pMail", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 52, 8, 200,
		26, d, (HMENU)IDC_NAME, app_inst, NULL);
	SendMessageW(c, WM_SETFONT, (WPARAM)(big != NULL ? big : app_ui), 0);
	app_wide(v, 40, "Version " PM_VERSION, -1);
	c = CreateWindowExW(0, L"STATIC", v, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 52, 32, 200, 16, d,
		(HMENU)(IDC_TEXT + 1), app_inst, NULL);
	SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
	c = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 10, 56,
		cr.right - 20, cr.bottom - 60, d, (HMENU)IDC_TEXT, app_inst, NULL);
	SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
}

static BOOL CALLBACK
help_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_INITDIALOG:
		if (lp) {
			about_init(d);
		} else {
			keys_init(d);
		}
		return FALSE;
	case WM_KEYDOWN:
	case WM_CHAR:
		EndDialog(d, IDOK);
		return TRUE;
	case WM_COMMAND:
		if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {
			EndDialog(d, IDOK);
			return TRUE;
		}
		break;
	}
	return FALSE;
}

static void
run(HWND owner, int about)
{
	/* A DLGTEMPLATE with no controls, no menu, class or title (set in init); DWORD aligned. */
	static DWORD tmpl[8];
	DLGTEMPLATE *t = (DLGTEMPLATE *)tmpl;

	memset(tmpl, 0, sizeof tmpl);
	t->style = WS_POPUP | WS_VISIBLE | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
#ifndef PM_CE_WM
	t->dwExtendedStyle = WS_EX_CAPTIONOKBTN;
#endif
	t->cx = 150;
	t->cy = 100;
	applog(about ? "Showing About" : "Showing keys");
	DialogBoxIndirectParamW(app_inst, t, owner, help_proc, (LPARAM)about);
	if (big != NULL) {
		DeleteObject(big);
		big = NULL;
	}
	if (about_icon != NULL) {
		DestroyIcon(about_icon);
		about_icon = NULL;
	}
}

void
help_keys(HWND owner)
{
	run(owner, 0);
}

void
help_about(HWND owner)
{
	run(owner, 1);
}
