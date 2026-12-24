/*
 * The progress dialog (app.h). A modeless dialog with the work's title in
 * its caption, the stage, the seconds so far and Cancel, made once the work
 * has taken SHOW_MS. While busy, prog_alive pumps the message queue itself:
 * paints and timers go through, Escape stops the work, and other keys and
 * taps (but those on the dialog) are dropped, so nothing else runs inside the
 * network calls. A failure goes in a message box once the dialog is gone.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "plat_ce.h"
#include "pm_prog.h"

#define SHOW_MS  500UL
#define DLG_W    320
#define DLG_H    92
#define BTN_W    64
#define BTN_H    22
#define ID_STAGE 100
#define ID_SECS  101

static int depth, shown, stopped, failed;
static const char *title, *stage;
static unsigned long cnt_n, cnt_total, t0, last_secs;
static HWND dlg, back, focus;   /* back and focus: the active window and focus before, given back after */

static int hook(int what, unsigned long n, unsigned long total);

static unsigned long
elapsed(void)
{
	return GetTickCount() - t0;
}

static void
set_item(int id, const char *s)
{
	WCHAR w[120];
	HWND c;

	if (dlg != NULL) {
		app_wide(w, 120, s, -1);
		c = GetDlgItem(dlg, id);
		SetWindowTextW(c, w);
		/* Painted now: CE's PeekMessage doesn't hand the pump the WM_PAINT while the work runs. */
		UpdateWindow(c);
	}
}

/* The stage line and the seconds. */
static void
update(void)
{
	char s[120];

	if (stopped) {
		strcpy(s, "Stopping");
	} else if (stage == NULL) {
		strcpy(s, "Working");
	} else if (cnt_total != 0) {
		sprintf(s, "%.80s (%lu of %lu)", stage, cnt_n, cnt_total);
	} else if (cnt_n != 0) {
		sprintf(s, "%.80s (%lu)", stage, cnt_n);
	} else {
		sprintf(s, "%.80s", stage);
	}
	set_item(ID_STAGE, s);
	sprintf(s, "%lu s", last_secs);
	set_item(ID_SECS, s);
}

static BOOL CALLBACK
dlg_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	(void)w;
	(void)lp;
	if (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL) {
		if (!stopped) {
			stopped = 1;
			applog("Progress: Cancel");
			update();
		}
		return TRUE;
	}
	return msg == WM_INITDIALOG;
}

static HWND
child(const WCHAR *cls, const WCHAR *text, DWORD style, int id, int x, int y, int w, int h)
{
	HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, dlg, (HMENU)id,
		app_inst, NULL);

	if (c != NULL) {
		SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
	}
	return c;
}

static void
show(void)
{
	/* A DLGTEMPLATE with no controls, then the caption; DWORD aligned. */
	static DWORD tmpl[16];
	DLGTEMPLATE *t = (DLGTEMPLATE *)tmpl;
	WCHAR wt[80];
	RECT r;
	int x, y;

	if (shown) {
		return;
	}
	memset(tmpl, 0, sizeof tmpl);
	t->style = WS_POPUP | WS_CAPTION | DS_MODALFRAME;
	t->cx = 100;
	t->cy = 40;
	dlg = CreateDialogIndirectParamW(app_inst, t, app_main, dlg_proc, 0);
	if (dlg == NULL) {
		return;
	}
	app_wide(wt, 80, title != NULL ? title : "pMail", -1);
	SetWindowTextW(dlg, wt);
#ifdef PM_CE_WM
	/* Full screen with no OK: the stage over the seconds, Cancel under them. */
	(void)x;
	(void)y;
	wm_dialog_ex(dlg, NULL, 0);
	GetClientRect(dlg, &r);
	child(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, ID_STAGE, WM_S(8), WM_S(12), r.right - WM_S(16), WM_S(32));
	child(L"STATIC", L"", SS_LEFT, ID_SECS, WM_S(8), WM_S(46), r.right - WM_S(16), WM_S(16));
	child(L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL, (r.right - WM_S(BTN_W)) / 2, WM_S(72),
		WM_S(BTN_W), WM_S(BTN_H));
#else
	x = app_area.left + (app_area.right - app_area.left - DLG_W) / 2;
	y = app_area.top + (app_area.bottom - app_area.top - DLG_H) / 2;
	MoveWindow(dlg, x, y, DLG_W, DLG_H, FALSE);
	GetClientRect(dlg, &r);
	child(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, ID_STAGE, 10, 10, r.right - 70, 16);
	child(L"STATIC", L"", SS_RIGHT, ID_SECS, r.right - 60, 10, 50, 16);
	child(L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL, r.right - BTN_W - 10,
		r.bottom - BTN_H - 8, BTN_W, BTN_H);
#endif
	update();
	ShowWindow(dlg, SW_SHOWNORMAL);
	UpdateWindow(dlg);
	shown = 1;
	applog("Progress: shown");
}

static void
hide(void)
{
	if (dlg != NULL) {
		DestroyWindow(dlg);
		dlg = NULL;
		applog("Progress: gone");
	}
	shown = 0;
}

static int
is_ours(HWND w)
{
	return w != NULL && dlg != NULL && (w == dlg || IsChild(dlg, w));
}

/* One message from the queue: what can go through goes, Escape stops. */
static void
handle(MSG *m)
{
	pm_ce_stir(m->message ^ (m->wParam << 12) ^ (unsigned long)m->lParam);
	if (m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN) {
		if (m->wParam == VK_ESCAPE && !stopped) {
			stopped = 1;
			applog("Progress: Escape");
			update();
		}
		return;
	}
	if (m->message == WM_KEYUP || m->message == WM_CHAR || m->message == WM_SYSKEYUP
		|| m->message == WM_SYSCHAR)
	{
		return;
	}
	if (m->message >= WM_MOUSEFIRST && m->message <= WM_MOUSELAST && !is_ours(m->hwnd)) {
		return;
	}
	TranslateMessage(m);
	DispatchMessageW(m);
}

static void
pump(void)
{
	MSG m;

	while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
		if (m.message == WM_QUIT) {
			PostQuitMessage((int)m.wParam);
			stopped = 1;
			break;
		}
		handle(&m);
	}
}

void
prog_begin(const char *t)
{
	if (depth++ > 0) {
		return;
	}
	back = GetActiveWindow();
	focus = GetFocus();
	title = t;
	stage = NULL;
	cnt_n = cnt_total = 0;
	shown = stopped = failed = 0;
	t0 = GetTickCount();
	last_secs = 0;
	pm_prog_fn = hook;
	if (t != NULL) {
		char s[80];

		sprintf(s, "Progress: %.60s", t);
		applog(s);
	}
}

void
prog_end(void)
{
	if (depth == 0 || --depth > 0) {
		return;
	}
	pm_prog_fn = NULL;
	hide();
	/* Destroying the popup can leave the desktop in front; the window under it comes back. */
	if (back != NULL && IsWindow(back)) {
		SetForegroundWindow(back);
		back = NULL;
	}
	if (focus != NULL && IsWindow(focus) && IsWindowVisible(focus)) {
		SetFocus(focus);
	}
	focus = NULL;
	mail_idle();
}

int
prog_busy(void)
{
	return depth > 0;
}

void
prog_stage(const char *what)
{
	stage = what;
	cnt_n = cnt_total = 0;
	if (what != NULL) {
		char s[100];

		sprintf(s, "Stage: %.80s", what);
		applog(s);
	}
	if (shown) {
		update();
	}
	prog_alive();
}

void
prog_count(unsigned long n, unsigned long total)
{
	cnt_n = n;
	cnt_total = total;
	if (shown) {
		update();
	}
}

int
prog_alive(void)
{
	unsigned long secs;

	if (depth == 0 || failed) {
		return stopped;
	}
	pump();
	if (!shown && elapsed() >= SHOW_MS) {
		show();
	} else if (shown) {
		secs = elapsed() / 1000UL;
		if (secs != last_secs) {
			last_secs = secs;
			update();
		}
	}
	return stopped;
}

void
prog_fail(const char *msg)
{
	WCHAR w[300], wt[80];
	HWND owner;
	char s[340];

	if (depth == 0) {
		return;
	}
	sprintf(s, "Progress: failed: %.300s", msg);
	applog(s);
	failed = 1;
	hide();
	owner = back != NULL && IsWindow(back) ? back : app_main;
	app_wide(w, 300, msg, -1);
	app_wide(wt, 80, title != NULL ? title : "pMail", -1);
	MessageBoxW(owner, w, wt, MB_OK | MB_ICONEXCLAMATION);
	applog("Progress: OK");
}

static int
hook(int what, unsigned long n, unsigned long total)
{
	switch (what) {
	case PM_PROG_CONNECT:
		prog_stage(n ? "Connecting to the server" : "Connecting to Pollen");
		break;
	case PM_PROG_SECURE:
		prog_stage("Securing the link");
		break;
	case PM_PROG_SERVER:
		prog_stage("Reaching the mail server");
		break;
	case PM_PROG_COUNT:
		prog_count(n, total);
		break;
	default:
		break;
	}
	return prog_alive();
}
