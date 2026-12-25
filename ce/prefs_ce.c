/*
 * Preferences: the Palm's app preferences record (palm/prefs.h) in the
 * "pMail Prefs" store, and File > Preferences, a titled dialog with OK in
 * its caption: Check for mail, Get mail at launch, Mark as read when
 * opened, Confirm before delete, Message font and Keep a log, and a Lock group with
 * the passphrase's Set, Change and Remove (applied at once, as on the
 * Palm), Lock after and Encrypt the cache (with a passphrase, kept in the
 * lock record). The dialog keeps the other choices until OK.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "pm_plat.h"

#define STORE     "pMail Prefs"
#define REC_PREFS 0
#define REC_ACCT  1

enum {
	ID_G_MAIL = 100, ID_G_LOCK,
	ID_CHECK = 200, ID_LAUNCH, ID_READ, ID_CONFIRM, ID_FONT, ID_PASS, ID_REMOVE, ID_IDLE, ID_CACHE, ID_LOG,
	ID_L_CHECK = 300, ID_L_FONT, ID_L_PASS, ID_L_IDLE
};

#define ROW_Y(r)  (17 + (r) * 21)
#define ROW_H     20
#define LX        12
#define CX        128
#define GROUP_W   250
#define LOCK_X    (GROUP_W + 10)  /* the Lock group */
#define LOCK_W    220
#define LLX       (LOCK_X + 8)
#define LCX       (LOCK_X + 84)
#define DLG_W     (LOCK_X + LOCK_W + 10)
#define DLG_H     176

ce_prefs prefs;

static const char *const min_names[] = { "Off", "5 min", "15 min", "30 min" };
static const unsigned char mins[] = { 0, 5, 15, 30 };
static const char *const font_names[] = { "Normal", "Large" };

void
prefs_load(void)
{
	unsigned char rec[1 + sizeof prefs];
	unsigned long size = 0, n;
	long h;

	memset(&prefs, 0, sizeof prefs);
	h = pm_plat_store_open(STORE);
	if (h < 0) {
		return;
	}
	if (pm_plat_store_get(h, REC_PREFS, rec, sizeof rec, &size) == PM_OK && size >= 1 && rec[0] >= 1) {
		n = size - 1 < sizeof prefs ? size - 1 : sizeof prefs;
		memcpy(&prefs, rec + 1, n);
	}
	pm_plat_store_close(h);
	if (prefs.action > 2) {
		prefs.action = 0;
	}
	if (prefs.keep_log > 1) {
		prefs.keep_log = 0;
	}
	if (prefs.font > PREFS_FONT_LARGE) {
		prefs.font = PREFS_FONT_NORMAL;
	}
	if (prefs.check_min != 0 && prefs.check_min != 5 && prefs.check_min != 15 && prefs.check_min != 30) {
		prefs.check_min = 0;
	}
}

void
prefs_save(void)
{
	unsigned char rec[1 + sizeof prefs];
	long h;

	rec[0] = PREFS_VERSION;
	memcpy(rec + 1, &prefs, sizeof prefs);
	h = pm_plat_store_open(STORE);
	if (h >= 0) {
		pm_plat_store_put(h, REC_PREFS, rec, sizeof rec, NULL, 0);
		pm_plat_store_close(h);
	}
}

void
prefs_acct_get(char *address, int max)
{
	unsigned long size = 0;
	long h;

	address[0] = 0;
	h = pm_plat_store_open(STORE);
	if (h < 0) {
		return;
	}
	if (pm_plat_store_get(h, REC_ACCT, address, (unsigned long)(max - 1), &size) == PM_OK) {
		address[size < (unsigned long)max ? size : (unsigned long)(max - 1)] = 0;
	} else {
		address[0] = 0;
	}
	pm_plat_store_close(h);
}

void
prefs_acct_set(const char *address)
{
	char now[PM_IMAP_USER_MAX + 1];
	long h;

	prefs_acct_get(now, sizeof now);
	if (strcmp(now, address) == 0) {
		return;
	}
	h = pm_plat_store_open(STORE);
	if (h < 0) {
		return;
	}
	if (pm_plat_store_count(h) == 0) {
		pm_plat_store_close(h);
		prefs_save();
		h = pm_plat_store_open(STORE);
		if (h < 0) {
			return;
		}
	}
	pm_plat_store_put(h, REC_ACCT, address, strlen(address), NULL, 0);
	pm_plat_store_close(h);
}

int
prefs_fast(void)
{
	static int fast = -1;

	if (fast < 0) {
		fast = applog_beside(L"pmail-fast.txt");
	}
	return fast;
}

unsigned long
prefs_check_ms(void)
{
	return (unsigned long)prefs.check_min * (prefs_fast() ? 1000UL : 60000UL);
}

/* ---- the dialog ---- */

static HWND
make(HWND d, const WCHAR *cls, const WCHAR *text, DWORD style, int id, int x, int y, int w, int h)
{
	HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, d, (HMENU)id,
		app_inst, NULL);

	if (c != NULL) {
		SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
	}
	return c;
}

static void
combo(HWND d, int id, int x, int r, const char *const *names, int n, int sel)
{
	HWND c = make(d, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, id, x, ROW_Y(r), 100,
		ROW_H + 96);
	WCHAR t[20];
	int i;

	for (i = 0; i < n; i++) {
		app_wide(t, 20, names[i], -1);
		SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)t);
	}
	SendMessageW(c, CB_SETCURSEL, (WPARAM)sel, 0);
}

static void
check(HWND d, int id, int x, int r, const WCHAR *text, int on)
{
	HWND c = make(d, L"BUTTON", text, WS_TABSTOP | BS_AUTOCHECKBOX, id, x, ROW_Y(r) + 1,
		x >= LOCK_X ? LOCK_W - 16 : GROUP_W - 20, ROW_H - 2);

	SendMessageW(c, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
}

static int
min_index(unsigned m)
{
	int i;

	for (i = 3; i > 0 && mins[i] != m; i--) {
	}
	return i;
}

/* The lock's controls as the lock is now: Set or Change, the rest only with a passphrase. */
static void
lock_read(HWND d)
{
	int on = lock_on(), i;
	static const int ids[] = { ID_REMOVE, ID_L_IDLE, ID_IDLE, ID_CACHE };

	SetWindowTextW(GetDlgItem(d, ID_PASS), on ? L"Change..." : L"Set...");
	for (i = 0; i < 4; i++) {
		ShowWindow(GetDlgItem(d, ids[i]), on ? SW_SHOW : SW_HIDE);
	}
	SendMessageW(GetDlgItem(d, ID_IDLE), CB_SETCURSEL, (WPARAM)min_index(lock_idle()), 0);
	SendMessageW(GetDlgItem(d, ID_CACHE), BM_SETCHECK, lock_cache_on() ? BST_CHECKED : BST_UNCHECKED, 0);
}

static void
init(HWND d)
{
	int r = 0, n = 6;

	SetWindowTextW(d, L"Preferences");
	MoveWindow(d, app_area.left + (app_area.right - app_area.left - DLG_W) / 2,
		app_area.top + (app_area.bottom - app_area.top - DLG_H) / 2, DLG_W, DLG_H, FALSE);
	make(d, L"STATIC", L"Check for mail", SS_LEFT, ID_L_CHECK, LX, ROW_Y(r) + 3, CX - LX - 4, 16);
	combo(d, ID_CHECK, CX, r++, min_names, 4, min_index(prefs.check_min));
	check(d, ID_LAUNCH, LX, r++, L"Get mail at launch", !prefs.no_launch);
	check(d, ID_READ, LX, r++, L"Mark as read when opened", !prefs.no_mark);
	check(d, ID_CONFIRM, LX, r++, L"Confirm before delete", prefs.confirm);
	make(d, L"STATIC", L"Message font", SS_LEFT, ID_L_FONT, LX, ROW_Y(r) + 3, CX - LX - 4, 16);
	combo(d, ID_FONT, CX, r++, font_names, 2, prefs.font);
	check(d, ID_LOG, LX, r++, L"Keep a log", prefs.keep_log);
	/* The lock: the buttons apply at once, Lock after and Encrypt the cache on OK. */
	r = 0;
	make(d, L"STATIC", L"Passphrase", SS_LEFT, ID_L_PASS, LLX, ROW_Y(r) + 3, LCX - LLX - 4, 16);
	make(d, L"BUTTON", L"Set...", WS_TABSTOP | BS_PUSHBUTTON, ID_PASS, LCX, ROW_Y(r), 62, ROW_H);
	make(d, L"BUTTON", L"Remove", WS_TABSTOP | BS_PUSHBUTTON, ID_REMOVE, LCX + 66, ROW_Y(r), 62, ROW_H);
	r++;
	make(d, L"STATIC", L"Lock after", SS_LEFT, ID_L_IDLE, LLX, ROW_Y(r) + 3, LCX - LLX - 4, 16);
	combo(d, ID_IDLE, LCX, r++, min_names, 4, 0);
	check(d, ID_CACHE, LLX, r++, L"Encrypt the cache", 0);
	lock_read(d);
	/* The group boxes last, under the controls, clipped so they don't paint over them. */
	make(d, L"BUTTON", L"Mail", BS_GROUPBOX | WS_CLIPSIBLINGS, ID_G_MAIL, 4, 0, GROUP_W, ROW_Y(n) + 4);
	make(d, L"BUTTON", L"Lock", BS_GROUPBOX | WS_CLIPSIBLINGS, ID_G_LOCK, LOCK_X, 0, LOCK_W, ROW_Y(n) + 4);
#ifdef PM_CE_WM
	wm_dialog(d, NULL);
	wm_flow(d);
#endif
	SetFocus(GetDlgItem(d, ID_CHECK));
}

static int
checked(HWND d, int id)
{
	return SendMessageW(GetDlgItem(d, id), BM_GETCHECK, 0, 0) == BST_CHECKED;
}

/* The lock's settings from the dialog. 0 if the caches couldn't all be converted (the dialog stays). */
static int
lock_save(HWND d)
{
	int i;

	if (!lock_on()) {
		return 1;
	}
	if (checked(d, ID_CACHE) != lock_cache_on()) {
		mail_hold();
		if (!lock_cache_set(checked(d, ID_CACHE))) {
			lock_read(d);
			MessageBoxW(d, L"Cache not all converted, storage may be full", L"Preferences", MB_OK);
			return 0;
		}
	}
	i = (int)SendMessageW(GetDlgItem(d, ID_IDLE), CB_GETCURSEL, 0, 0);
	lock_idle_set(mins[i >= 0 && i < 4 ? i : 0]);
	return 1;
}

/* Set or Change (remove 0) or Remove, at once; mail is closed so the caches can be converted. */
static void
pass(HWND d, int remove)
{
	if (remove && !lock_on()) {
		return;
	}
	mail_hold();
	lock_pass_run(d, remove);
	lock_read(d);
	/* Back on the first control, so Enter is OK and not the button again. */
	SetFocus(GetDlgItem(d, ID_CHECK));
}

static int
save(HWND d)
{
	char s[80];
	int i, was;

	if (!lock_save(d)) {
		return 0;
	}
	i = (int)SendMessageW(GetDlgItem(d, ID_CHECK), CB_GETCURSEL, 0, 0);

	prefs.check_min = mins[i >= 0 && i < 4 ? i : 0];
	prefs.no_launch = (unsigned char)!checked(d, ID_LAUNCH);
	prefs.no_mark = (unsigned char)!checked(d, ID_READ);
	prefs.confirm = (unsigned char)checked(d, ID_CONFIRM);
	i = (int)SendMessageW(GetDlgItem(d, ID_FONT), CB_GETCURSEL, 0, 0);
	prefs.font = (unsigned char)(i == PREFS_FONT_LARGE ? PREFS_FONT_LARGE : PREFS_FONT_NORMAL);
	was = prefs.keep_log;
	prefs.keep_log = (unsigned char)checked(d, ID_LOG);
	prefs_save();
	/* Turned on, a new log starts; turned off, the log is deleted. */
	if (prefs.keep_log != was) {
		applog_open();
	}
	sprintf(s, "Preferences: check %u min, launch %d, mark %d, confirm %d, font %d, log %d",
		(unsigned)prefs.check_min, !prefs.no_launch, !prefs.no_mark, prefs.confirm, prefs.font,
		prefs.keep_log);
	applog(s);
	return 1;
}

static BOOL CALLBACK
prefs_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
	(void)lp;
	switch (msg) {
	case WM_INITDIALOG:
		init(d);
		return FALSE;
#ifdef PM_CE_WM
	case WM_VSCROLL:
		return wm_scroll_msg(d, msg, wp);
	case WM_SETTINGCHANGE:
	case WM_SIZE:
		wm_scroll_sip(d, msg, wp, lp);
		return FALSE;
#endif
	case WM_COMMAND:
		if (LOWORD(wp) == IDOK) {
			if (save(d)) {
				EndDialog(d, IDOK);
			}
			return TRUE;
		}
		if (LOWORD(wp) == ID_PASS || LOWORD(wp) == ID_REMOVE) {
			pass(d, LOWORD(wp) == ID_REMOVE);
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

int
prefs_run(HWND owner)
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
	applog("Showing Preferences");
	return DialogBoxIndirectParamW(app_inst, t, owner, prefs_proc, 0);
}
