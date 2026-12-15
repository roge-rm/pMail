/*
 * The progress dialog (app.h). A popup window drawn here with a Cancel
 * button, made once the work has taken SHOW_MS. While busy, prog_alive
 * pumps the message queue itself: paints and timers go through, Escape
 * stops the work, and other keys and taps (but those on the dialog) are
 * dropped, so nothing else runs inside the network calls.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "plat_ce.h"
#include "pm_prog.h"

#define SHOW_MS  500UL
#define DLG_W    360
#define DLG_H    96
#define TITLE_H  18
#define BTN_W    72
#define BTN_H    22
#define ID_BTN   1

static int depth, shown, stopped, failed, done_fail;
static const char *title, *stage;
static unsigned long cnt_n, cnt_total, t0, last_secs;
static HWND dlg, btn, back;   /* back: the window active before, made active again after */
static char fail_msg[300];

static int hook(int what, unsigned long n, unsigned long total);

static unsigned long
elapsed(void)
{
	return GetTickCount() - t0;
}

static void
paint(HWND w)
{
	PAINTSTRUCT ps;
	RECT r;
	HDC dc;
	char s[120];
	WCHAR ws[300];
	int n;

	dc = BeginPaint(w, &ps);
	GetClientRect(w, &r);
	r.bottom = TITLE_H;
	FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
	SetBkMode(dc, TRANSPARENT);
	SelectObject(dc, app_bold);
	SetTextColor(dc, RGB(255, 255, 255));
	app_text(dc, title != NULL ? title : "pMail", -1, 6, 2, DLG_W - 70);
	sprintf(s, "%lu s", last_secs);
	n = app_width(dc, s, -1);
	app_text(dc, s, -1, DLG_W - 8 - n, 2, n + 2);
	SetTextColor(dc, RGB(0, 0, 0));
	SelectObject(dc, app_font);
	if (failed) {
		GetClientRect(w, &r);
		r.left = 8;
		r.right -= 8;
		r.top = TITLE_H + 4;
		r.bottom -= BTN_H + 8;
		n = app_wide(ws, 300, fail_msg, -1);
		DrawTextW(dc, ws, n, &r, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
	} else {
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
		app_text(dc, s, -1, 10, TITLE_H + 12, DLG_W - 20);
	}
	EndPaint(w, &ps);
}

static LRESULT CALLBACK
dlg_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_PAINT:
		paint(w);
		return 0;
	case WM_COMMAND:
		if (LOWORD(wp) == ID_BTN) {
			if (failed) {
				done_fail = 1;
			} else if (!stopped) {
				stopped = 1;
				applog("Progress: Cancel");
				InvalidateRect(w, NULL, TRUE);
			}
			return 0;
		}
		break;
	}
	return DefWindowProcW(w, msg, wp, lp);
}

static void
show(void)
{
	static int registered;
	WNDCLASSW wc;
	int x, y;

	if (shown) {
		return;
	}
	if (!registered) {
		memset(&wc, 0, sizeof wc);
		wc.lpfnWndProc = dlg_proc;
		wc.hInstance = app_inst;
		wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
		wc.lpszClassName = L"pMailProg";
		registered = RegisterClassW(&wc) != 0;
	}
	x = app_area.left + (app_area.right - app_area.left - DLG_W) / 2;
	y = app_area.top + (app_area.bottom - app_area.top - DLG_H) / 2;
	dlg = CreateWindowExW(0, L"pMailProg", L"", WS_POPUP | WS_BORDER, x, y, DLG_W, DLG_H,
		app_main, NULL, app_inst, NULL);
	if (dlg == NULL) {
		return;
	}
	btn = CreateWindowExW(0, L"BUTTON", failed ? L"OK" : L"Cancel",
		WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, DLG_W - BTN_W - 10, DLG_H - BTN_H - 8,
		BTN_W, BTN_H, dlg, (HMENU)ID_BTN, app_inst, NULL);
	SendMessageW(btn, WM_SETFONT, (WPARAM)app_ui, 0);
	ShowWindow(dlg, SW_SHOWNORMAL);
	UpdateWindow(dlg);
	shown = 1;
	applog("Progress: shown");
}

static int
is_ours(HWND w)
{
	return w != NULL && (w == dlg || w == btn);
}

/* One message from the queue: what can go through goes, Escape stops. */
static void
handle(MSG *m)
{
	pm_ce_stir(m->message ^ (m->wParam << 12) ^ (unsigned long)m->lParam);
	if (m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN) {
		if (m->wParam == VK_ESCAPE) {
			if (failed) {
				done_fail = 1;
			} else if (!stopped) {
				stopped = 1;
				applog("Progress: Escape");
				if (shown) {
					InvalidateRect(dlg, NULL, TRUE);
				}
			}
		} else if (failed && (m->wParam == VK_RETURN || m->wParam == VK_SPACE)) {
			done_fail = 1;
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
			done_fail = 1;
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
	title = t;
	stage = NULL;
	cnt_n = cnt_total = 0;
	shown = stopped = failed = done_fail = 0;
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
	if (dlg != NULL) {
		DestroyWindow(dlg);
		dlg = btn = NULL;
		applog("Progress: gone");
	}
	/* Destroying the popup can leave the desktop in front; the window under it comes back. */
	if (back != NULL && IsWindow(back)) {
		SetForegroundWindow(back);
		back = NULL;
	}
	shown = 0;
	/* The screen under it, and anything the work changed. */
	InvalidateRect(app_main, NULL, TRUE);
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
	if (shown && !failed) {
		InvalidateRect(dlg, NULL, TRUE);
	}
	prog_alive();
}

void
prog_count(unsigned long n, unsigned long total)
{
	cnt_n = n;
	cnt_total = total;
	if (shown && !failed) {
		InvalidateRect(dlg, NULL, TRUE);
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
			InvalidateRect(dlg, NULL, TRUE);
			UpdateWindow(dlg);
		}
	}
	return stopped;
}

void
prog_fail(const char *msg)
{
	MSG m;
	char s[340];

	if (depth == 0) {
		return;
	}
	strncpy(fail_msg, msg, sizeof fail_msg - 1);
	fail_msg[sizeof fail_msg - 1] = 0;
	sprintf(s, "Progress: failed: %.300s", fail_msg);
	applog(s);
	failed = 1;
	done_fail = 0;
	if (!shown) {
		show();
	} else {
		SetWindowTextW(btn, L"OK");
		InvalidateRect(dlg, NULL, TRUE);
	}
	if (dlg == NULL) {
		return;
	}
	SetFocus(btn);
	while (!done_fail) {
		if (!GetMessageW(&m, NULL, 0, 0)) {
			PostQuitMessage((int)m.wParam);
			break;
		}
		handle(&m);
	}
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
