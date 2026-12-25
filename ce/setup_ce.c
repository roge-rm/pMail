/*
 * The account form, as the Palm's setup (palm/setup.c) has it on one
 * screen: the mail service, address, name and password, the IMAP and SMTP
 * hosts for Other, TLS through Pollen or on the device, Pollen's host,
 * pairing and forward secrecy, and the Remote Networking entry to dial.
 * Signature... opens a box for the signature, as the Palm's Details form.
 * OK (in the caption, or Enter) tries the login through the progress
 * dialog before it saves; X or Escape leaves it. A dialog made from a
 * template in memory, its controls made here, so the dialog manager gives
 * Tab, Enter and Escape. File > Accounts is the list of accounts with New,
 * Edit and Delete, a dialog made the same way.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "plat_ce.h"
#include "pm_crypto.h"

enum {
	ID_INTRO = 100, ID_NOTE, ID_G_MAIL, ID_G_CONN,
	ID_SVC = 200, ID_ADDR, ID_NAME, ID_PASS, ID_IMAP, ID_IPORT, ID_SMTP, ID_SPORT,
	ID_VIA, ID_HELP, ID_HPORT, ID_PID, ID_PKEY, ID_FS, ID_DIAL, ID_SIG,
	ID_L_SVC = 300, ID_L_ADDR, ID_L_NAME, ID_L_PASS, ID_L_IMAP, ID_L_SMTP,
	ID_L_VIA, ID_L_HELP, ID_L_PID, ID_L_PKEY, ID_L_FS, ID_L_DIAL
};

#define ROW_Y(r)  (17 + (r) * 21)
#define ROW_H     20
#define LX        12
#define CX        104
#define RLX       330
#define RCX       436
#define GROUP_H   (ROW_Y(6) + 2)
#define GMAIL_IMAP "imap.gmail.com"
#define PORT_NOTE "pMail needs TLS ports, usually 993 and 465."

typedef struct {
	int idx, first_run, editing;
	ce_acct orig;
	char sig[PM_SIG_MAX + 1];
	char note[120];
	int note_err;
} setup_st;

static setup_st *st;

static const char *const svc_names[] = { "Gmail", "Other" };
static const char *const via_names[] = { "Pollen", "On the device" };
static const char *const fs_names[] = { "Off", "Every connection", "Daily", "Weekly" };

static HWND
item(HWND d, int id)
{
	return GetDlgItem(d, id);
}

static void
set_text(HWND d, int id, const char *s)
{
	WCHAR w[320];

	app_wide(w, 320, s, -1);
	SetWindowTextW(item(d, id), w);
}

static void
get_text(HWND d, int id, char *s, int max)
{
	WCHAR w[320];

	w[0] = 0;
	GetWindowTextW(item(d, id), w, 320);
	app_narrow(s, max, w);
	memset(w, 0, sizeof w);
}

static int
combo_sel(HWND d, int id)
{
	int i = (int)SendMessageW(item(d, id), CB_GETCURSEL, 0, 0);

	return i < 0 ? 0 : i;
}

static HWND
make(HWND d, const WCHAR *cls, const char *text, DWORD style, int id, int x, int y, int w, int h)
{
	WCHAR t[120];
	HWND c;

	app_wide(t, 120, text != NULL ? text : "", -1);
	c = CreateWindowExW(0, cls, t, WS_CHILD | WS_VISIBLE | style, x, y, w, h, d, (HMENU)id,
		app_inst, NULL);
	if (c != NULL) {
		SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
	}
	return c;
}

static void
label(HWND d, int id, const char *s, int x, int r)
{
	make(d, L"STATIC", s, SS_LEFT, id, x, ROW_Y(r) + 3, (x == LX ? CX : RCX) - x - 4, 16);
}

static void
edit(HWND d, int id, int x, int r, int w, int max, DWORD more)
{
	HWND c = make(d, L"EDIT", "", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | more, id, x, ROW_Y(r), w,
		ROW_H);

	SendMessageW(c, EM_LIMITTEXT, (WPARAM)max, 0);
}

static void
combo(HWND d, int id, int x, int r, int w, const char *const *names, int n, int sel)
{
	HWND c = make(d, L"COMBOBOX", "", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, id, x, ROW_Y(r), w,
		ROW_H + 96);
	WCHAR t[40];
	int i;

	for (i = 0; i < n; i++) {
		app_wide(t, 40, names[i], -1);
		SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)t);
	}
	SendMessageW(c, CB_SETCURSEL, (WPARAM)sel, 0);
}

#ifdef PM_CE_WM
static void
combo_fill(HWND d, int id, const char *const *names, int n, int sel)
{
	WCHAR t[40];
	int i;

	for (i = 0; i < n; i++) {
		app_wide(t, 40, names[i], -1);
		SendMessageW(item(d, id), CB_ADDSTRING, 0, (LPARAM)t);
	}
	SendMessageW(item(d, id), CB_SETCURSEL, (WPARAM)sel, 0);
}
#endif

static int
is_gmail(const char *host)
{
	char h[PM_TLS_HOST_MAX];
	int i;

	for (i = 0; host[i] != 0 && i < PM_TLS_HOST_MAX - 1; i++) {
		h[i] = (char)(host[i] >= 'A' && host[i] <= 'Z' ? host[i] + 32 : host[i]);
	}
	h[i] = 0;
	return h[0] == 0 || strcmp(h, GMAIL_IMAP) == 0 || strcmp(h, "imap.googlemail.com") == 0;
}

static int
starttls(HWND d, int id)
{
	char s[8];

	get_text(d, id, s, sizeof s);
	return strcmp(s, "143") == 0 || strcmp(s, "587") == 0;
}

/* The one-clause note: a check that failed, else a warning or what a choice costs. */
static void
note(HWND d)
{
	const char *s;
	char id[4];
	int gmail;

	if (st->note[0] != 0) {
		set_text(d, ID_NOTE, st->note);
		return;
	}
	gmail = combo_sel(d, ID_SVC) == 0;
	get_text(d, ID_PID, id, sizeof id);
	if (starttls(d, ID_IPORT) || starttls(d, ID_SPORT)) {
		s = PORT_NOTE;
	} else if (combo_sel(d, ID_VIA) == 1) {
		s = "";
	} else if (id[0] == 0) {
#ifdef PM_CE_ARM
		s = gmail ? "The link to Pollen isn't encrypted and your app password passes through Pollen."
			: "The link to Pollen isn't encrypted and your password passes through Pollen.";
	} else if (combo_sel(d, ID_FS) == PM_FS_OFF) {
		s = "A stolen pairing key could decrypt traffic to Pollen recorded before.";
#else
		s = gmail ? "The IR link isn't encrypted and your app password passes through Pollen."
			: "The IR link isn't encrypted and your password passes through Pollen.";
	} else if (combo_sel(d, ID_FS) == PM_FS_OFF) {
		s = "A stolen pairing key could decrypt IR traffic recorded before.";
#endif
	} else {
		s = "Each full handshake takes a few seconds.";
	}
	set_text(d, ID_NOTE, s);
}

/* What the service and TLS choices leave to fill in. */
static void
states(HWND d)
{
	int other = combo_sel(d, ID_SVC) == 1;
	int pollen = combo_sel(d, ID_VIA) == 0;
	int i;
	static const int srv[] = { ID_IMAP, ID_IPORT, ID_SMTP, ID_SPORT };
	static const int pol[] = { ID_HELP, ID_HPORT, ID_PID, ID_PKEY, ID_FS };

	for (i = 0; i < 4; i++) {
		EnableWindow(item(d, srv[i]), other);
	}
	for (i = 0; i < 5; i++) {
		EnableWindow(item(d, pol[i]), pollen);
	}
	set_text(d, ID_L_PASS, other ? "Password" : "App password");
	set_text(d, ID_INTRO, other
		? "pMail only uses TLS from the start, usually ports 993 and 465, not 143 or 587."
		: "Gmail needs 2-Step Verification and an app password, made at "
		  "myaccount.google.com/apppasswords.");
	note(d);
}

static void
svc_changed(HWND d)
{
	char port[8];

	if (combo_sel(d, ID_SVC) == 0) {
		set_text(d, ID_IMAP, GMAIL_IMAP);
		set_text(d, ID_SMTP, ACCT_SMTP_HOST);
		sprintf(port, "%u", (unsigned)ACCT_IMAP_PORT);
		set_text(d, ID_IPORT, port);
		sprintf(port, "%u", (unsigned)ACCT_SMTP_PORT);
		set_text(d, ID_SPORT, port);
	} else {
		char h[PM_TLS_HOST_MAX];

		get_text(d, ID_IMAP, h, sizeof h);
		if (is_gmail(h)) {
			set_text(d, ID_IMAP, "");
			set_text(d, ID_SMTP, "");
		}
	}
	states(d);
}

/* The dial entries: "Don't dial" first, then Remote Networking's, with sel picked. */
static void
dial_fill(HWND d, const char *sel)
{
	char list[600], *p, *q;
	WCHAR w[ACCT_DIAL_MAX + 2];
	HWND c = item(d, ID_DIAL);
	int n, at = 0, i = 1;

	SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"Don't dial");
	n = pm_ce_ras_entries(list, sizeof list);
	for (p = list; n > 0 && *p != 0; p = q) {
		q = strchr(p, ',');
		if (q != NULL) {
			*q++ = 0;
		} else {
			q = p + strlen(p);
		}
		if (*p == 0) {
			continue;
		}
		app_wide(w, ACCT_DIAL_MAX + 2, p, -1);
		SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)w);
		if (strcmp(p, sel) == 0) {
			at = i;
		}
		i++;
	}
	if (sel[0] != 0 && at == 0) {
		/* Kept though Remote Networking no longer lists it. */
		app_wide(w, ACCT_DIAL_MAX + 2, sel, -1);
		SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)w);
		at = i;
	}
	SendMessageW(c, CB_SETCURSEL, (WPARAM)at, 0);
}

static void
init(HWND d)
{
	ce_acct *a = &st->orig;
	char port[8];
	RECT cr;
	int r;

	SetWindowTextW(d, st->first_run ? L"Welcome to pMail" : L"Account");
#ifdef PM_CE_WM
	wm_dialog(d, NULL);
	GetClientRect(d, &cr);
	{
		/* One column under each other, labels on the left, scrolled when it's taller than the screen. */
		int lw = WM_S(84), fx = WM_S(88), fw = cr.right - fx - WM_S(4), rh = WM_S(20), y = WM_S(4);
		HWND c;

#define WM_LABEL(id, t) make(d, L"STATIC", t, SS_LEFT, id, WM_S(4), y + WM_S(3), lw - WM_S(4), WM_S(16))
#define WM_EDIT(id, max, more) c = make(d, L"EDIT", "", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | (more), id, \
	fx, y, fw, rh); SendMessageW(c, EM_LIMITTEXT, (WPARAM)(max), 0); y += rh + WM_S(3)
		WM_LABEL(ID_L_SVC, "Mail service");
		c = make(d, L"COMBOBOX", "", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, ID_SVC, fx, y, fw, rh + WM_S(96));
		y += rh + WM_S(3);
		WM_LABEL(ID_L_ADDR, "Address");
		WM_EDIT(ID_ADDR, PM_IMAP_USER_MAX, 0);
		WM_LABEL(ID_L_NAME, "Name");
		WM_EDIT(ID_NAME, PM_NAME_MAX, 0);
		make(d, L"BUTTON", "Signature...", WS_TABSTOP | BS_PUSHBUTTON, ID_SIG, fx, y, fw, rh);
		y += rh + WM_S(3);
		WM_LABEL(ID_L_PASS, "App password");
		WM_EDIT(ID_PASS, PM_IMAP_USER_MAX, ES_PASSWORD);
		WM_LABEL(ID_L_IMAP, "IMAP host");
		WM_EDIT(ID_IMAP, PM_TLS_HOST_MAX - 1, 0);
		WM_EDIT(ID_IPORT, 5, ES_NUMBER);
		WM_LABEL(ID_L_SMTP, "SMTP host");
		WM_EDIT(ID_SMTP, PM_TLS_HOST_MAX - 1, 0);
		WM_EDIT(ID_SPORT, 5, ES_NUMBER);
		WM_LABEL(ID_L_VIA, "TLS");
		make(d, L"COMBOBOX", "", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, ID_VIA, fx, y, fw, rh + WM_S(96));
		y += rh + WM_S(3);
		WM_LABEL(ID_L_HELP, "Pollen host");
		WM_EDIT(ID_HELP, PM_TLS_HOST_MAX - 1, 0);
		WM_EDIT(ID_HPORT, 5, ES_NUMBER);
		WM_LABEL(ID_L_PID, "Pairing identity");
		WM_EDIT(ID_PID, PM_PAIR_ID_MAX, ES_LOWERCASE);
		WM_LABEL(ID_L_PKEY, "Pairing key");
		WM_EDIT(ID_PKEY, 40, 0);
		WM_LABEL(ID_L_FS, "Forward secrecy");
		make(d, L"COMBOBOX", "", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, ID_FS, fx, y, fw, rh + WM_S(96));
		y += rh + WM_S(3);
		WM_LABEL(ID_L_DIAL, "Dial");
		make(d, L"COMBOBOX", "", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, ID_DIAL, fx, y, fw, rh + WM_S(96));
		y += rh + WM_S(3);
		make(d, L"STATIC", "", SS_LEFT | SS_NOPREFIX, ID_INTRO, WM_S(4), y, cr.right - WM_S(8), WM_S(32));
		y += WM_S(32);
		make(d, L"STATIC", "", SS_LEFT | SS_NOPREFIX, ID_NOTE, WM_S(4), y, cr.right - WM_S(8), WM_S(32));
		y += WM_S(34);
#undef WM_LABEL
#undef WM_EDIT
		combo_fill(d, ID_SVC, svc_names, 2, is_gmail(a->imap_host) ? 0 : 1);
		combo_fill(d, ID_VIA, via_names, 2, a->via == PM_VIA_DIRECT ? 1 : 0);
		combo_fill(d, ID_FS, fs_names, 4, a->fs);
		dial_fill(d, a->dial);
		wm_scroll_set(d, y);
		(void)r;
	}
#else
	MoveWindow(d, app_area.left, app_area.top, app_area.right - app_area.left,
		app_area.bottom - app_area.top, FALSE);
	GetClientRect(d, &cr);

	r = 0;
	label(d, ID_L_SVC, "Mail service", LX, r);
	combo(d, ID_SVC, CX, r++, 110, svc_names, 2, is_gmail(a->imap_host) ? 0 : 1);
	label(d, ID_L_ADDR, "Address", LX, r);
	edit(d, ID_ADDR, CX, r++, 204, PM_IMAP_USER_MAX, 0);
	label(d, ID_L_NAME, "Name", LX, r);
	edit(d, ID_NAME, CX, r, 116, PM_NAME_MAX, 0);
	make(d, L"BUTTON", "Signature...", WS_TABSTOP | BS_PUSHBUTTON, ID_SIG, CX + 120, ROW_Y(r++), 84, ROW_H);
	label(d, ID_L_PASS, "App password", LX, r);
	edit(d, ID_PASS, CX, r++, 204, PM_IMAP_USER_MAX, ES_PASSWORD);
	label(d, ID_L_IMAP, "IMAP host", LX, r);
	edit(d, ID_IMAP, CX, r, 150, PM_TLS_HOST_MAX - 1, 0);
	edit(d, ID_IPORT, CX + 154, r++, 50, 5, ES_NUMBER);
	label(d, ID_L_SMTP, "SMTP host", LX, r);
	edit(d, ID_SMTP, CX, r, 150, PM_TLS_HOST_MAX - 1, 0);
	edit(d, ID_SPORT, CX + 154, r++, 50, 5, ES_NUMBER);

	r = 0;
	label(d, ID_L_VIA, "TLS", RLX, r);
	combo(d, ID_VIA, RCX, r++, 130, via_names, 2, a->via == PM_VIA_DIRECT ? 1 : 0);
	label(d, ID_L_HELP, "Pollen host", RLX, r);
	edit(d, ID_HELP, RCX, r, 130, PM_TLS_HOST_MAX - 1, 0);
	edit(d, ID_HPORT, RCX + 134, r++, 52, 5, ES_NUMBER);
	label(d, ID_L_PID, "Pairing identity", RLX, r);
	edit(d, ID_PID, RCX, r++, 186, PM_PAIR_ID_MAX, ES_LOWERCASE);
	label(d, ID_L_PKEY, "Pairing key", RLX, r);
	edit(d, ID_PKEY, RCX, r++, 186, 40, 0);
	label(d, ID_L_FS, "Forward secrecy", RLX, r);
	combo(d, ID_FS, RCX, r++, 140, fs_names, 4, a->fs);
	label(d, ID_L_DIAL, "Dial", RLX, r);
	make(d, L"COMBOBOX", "", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, ID_DIAL, RCX, ROW_Y(r), 186,
		ROW_H + 96);
	dial_fill(d, a->dial);

	/* The group boxes last, under the fields, and clipped so they don't paint over them. */
	make(d, L"BUTTON", "Mail account", BS_GROUPBOX | WS_CLIPSIBLINGS, ID_G_MAIL, 4, 0, RLX - 12, GROUP_H);
	make(d, L"BUTTON", "Connection", BS_GROUPBOX | WS_CLIPSIBLINGS, ID_G_CONN, RLX - 4, 0, cr.right - RLX,
		GROUP_H);
	/* The two text lines go under the group boxes, not over them. */
	make(d, L"STATIC", "", SS_LEFT | SS_NOPREFIX, ID_INTRO, 8, GROUP_H + 3, cr.right - 16, 16);
	make(d, L"STATIC", "", SS_LEFT | SS_NOPREFIX, ID_NOTE, 8, GROUP_H + 19, cr.right - 16, 16);
#endif

	set_text(d, ID_ADDR, a->address);
	set_text(d, ID_NAME, a->name);
	set_text(d, ID_IMAP, a->imap_host);
	set_text(d, ID_SMTP, a->smtp_host);
	sprintf(port, "%u", a->imap_port);
	set_text(d, ID_IPORT, port);
	sprintf(port, "%u", a->smtp_port);
	set_text(d, ID_SPORT, port);
	set_text(d, ID_HELP, a->helper_host[0] != 0 ? a->helper_host : PM_HELPER_HOST);
	sprintf(port, "%u", a->helper_port != 0 ? a->helper_port : (unsigned)PM_HELPER_PORT);
	set_text(d, ID_HPORT, port);
	set_text(d, ID_PID, a->pair_id);
	states(d);
	SetFocus(item(d, ID_ADDR));
}

static unsigned
port_val(const char *s)
{
	unsigned long v = 0;

	while (*s >= '0' && *s <= '9') {
		v = v * 10 + (unsigned long)(*s - '0');
		s++;
	}
	return v > 65535UL ? 0 : (unsigned)v;
}

/* A failed check: the note says so and the focus goes to the field. */
static int
fix(HWND d, const char *s, int id)
{
	strncpy(st->note, s, sizeof st->note - 1);
	st->note[sizeof st->note - 1] = 0;
	note(d);
	SetFocus(item(d, id));
	if (id == ID_ADDR || id == ID_PASS || id == ID_PKEY || id == ID_PID || id == ID_IMAP
		|| id == ID_SMTP)
	{
		SendMessageW(item(d, id), EM_SETSEL, 0, -1);
	}
	applog(s);
	return 0;
}

/* The form into a; 0 with the note set when something's missing. */
static int
gather(HWND d, ce_acct *a)
{
	char s[PM_IMAP_USER_MAX + 1], key[48];
	unsigned char k[PM_PSK_KEY_LEN];
	int other, i;

	*a = st->orig;
	other = combo_sel(d, ID_SVC) == 1;
	get_text(d, ID_ADDR, a->address, sizeof a->address);
	get_text(d, ID_NAME, a->name, sizeof a->name);
	strcpy(a->sig, st->sig);
	get_text(d, ID_PASS, s, sizeof s);
	if (s[0] != 0) {
		strcpy(a->password, s);
	}
	memset(s, 0, sizeof s);
	if (a->address[0] == 0 || strchr(a->address, '@') == NULL) {
		return fix(d, "Enter the address", ID_ADDR);
	}
	if (a->password[0] == 0) {
		return fix(d, other ? "Enter the password" : "Enter the app password", ID_PASS);
	}
	if (other) {
		get_text(d, ID_IMAP, a->imap_host, sizeof a->imap_host);
		get_text(d, ID_SMTP, a->smtp_host, sizeof a->smtp_host);
		get_text(d, ID_IPORT, s, 8);
		a->imap_port = port_val(s);
		get_text(d, ID_SPORT, s, 8);
		a->smtp_port = port_val(s);
		if (a->imap_host[0] == 0 || is_gmail(a->imap_host)) {
			return fix(d, "Enter the IMAP host", ID_IMAP);
		}
		if (a->smtp_host[0] == 0) {
			return fix(d, "Enter the SMTP host", ID_SMTP);
		}
	} else {
		strcpy(a->imap_host, GMAIL_IMAP);
		strcpy(a->smtp_host, ACCT_SMTP_HOST);
		a->imap_port = ACCT_IMAP_PORT;
		a->smtp_port = ACCT_SMTP_PORT;
	}
	if (a->imap_port == 0) {
		a->imap_port = ACCT_IMAP_PORT;
	}
	if (a->smtp_port == 0) {
		a->smtp_port = ACCT_SMTP_PORT;
	}
	a->via = combo_sel(d, ID_VIA) == 1 ? PM_VIA_DIRECT : PM_VIA_HELPER;
	get_text(d, ID_HELP, a->helper_host, sizeof a->helper_host);
	if (strcmp(a->helper_host, PM_HELPER_HOST) == 0) {
		a->helper_host[0] = 0;
	}
	get_text(d, ID_HPORT, s, 8);
	a->helper_port = port_val(s);
	if (a->helper_port == PM_HELPER_PORT) {
		a->helper_port = 0;
	}
	a->fs = combo_sel(d, ID_FS);
	get_text(d, ID_PID, a->pair_id, sizeof a->pair_id);
	get_text(d, ID_PKEY, key, sizeof key);
	if (a->via == PM_VIA_HELPER) {
		for (i = 0; a->pair_id[i] != 0; i++) {
			char c = a->pair_id[i];

			if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
				return fix(d, "The pairing identity is a-z, 0-9 and -, as Pollen shows it", ID_PID);
			}
		}
		if (a->pair_id[0] == 0 && key[0] != 0) {
			return fix(d, "Enter the pairing identity Pollen shows", ID_PID);
		}
		if (a->pair_id[0] != 0 && key[0] == 0
			&& !(st->editing && st->orig.pair_id[0] != 0 && acct_ready(&st->orig)))
		{
			return fix(d, "Enter the pairing key Pollen shows", ID_PKEY);
		}
		if (key[0] != 0) {
			if (pm_b32_key(key, strlen(key), k) != PM_OK) {
				memset(key, 0, sizeof key);
				return fix(d, "Pairing key isn't right, check it on Pollen", ID_PKEY);
			}
			memcpy(a->pair_key, k, sizeof k);
			memset(k, 0, sizeof k);
		}
	}
	memset(key, 0, sizeof key);
	if (a->pair_id[0] == 0) {
		memset(a->pair_key, 0, sizeof a->pair_key);
	}
	if (strcmp(a->pair_id, st->orig.pair_id) != 0
		|| memcmp(a->pair_key, st->orig.pair_key, sizeof a->pair_key) != 0)
	{
		a->last_dhe = 0;   /* a new pairing starts with a full handshake */
	}
	i = combo_sel(d, ID_DIAL);
	a->dial[0] = 0;
	if (i > 0) {
		WCHAR w[64];

		if (SendMessageW(item(d, ID_DIAL), CB_GETLBTEXTLEN, (WPARAM)i, 0) < 63) {
			SendMessageW(item(d, ID_DIAL), CB_GETLBTEXT, (WPARAM)i, (LPARAM)w);
			app_narrow(a->dial, sizeof a->dial, w);
		}
	}
	return 1;
}

static int
same_conn(const ce_acct *a, const ce_acct *b)
{
	return strcmp(a->address, b->address) == 0 && strcmp(a->password, b->password) == 0
		&& a->via == b->via && a->imap_port == b->imap_port
		&& a->helper_port == b->helper_port && strcmp(a->imap_host, b->imap_host) == 0
		&& strcmp(a->helper_host, b->helper_host) == 0 && strcmp(a->dial, b->dial) == 0
		&& (a->via == PM_VIA_DIRECT || (strcmp(a->pair_id, b->pair_id) == 0
		&& memcmp(a->pair_key, b->pair_key, sizeof a->pair_key) == 0));
}

/* Log in or Save: the login tried when the connection is new or changed, then saved. */
static void
save(HWND d)
{
	ce_acct *a;
	char server[PM_IMAP_TEXT], s[200 + PM_IMAP_TEXT];
	int err, i;

	st->note[0] = 0;
	a = (ce_acct *)LocalAlloc(LMEM_FIXED, sizeof *a);
	if (a == NULL) {
		return;
	}
	if (!gather(d, a)) {
		acct_wipe(a);
		LocalFree(a);
		return;
	}
	note(d);
	i = acct_find(a->address);
	if (i >= 0 && i != st->idx) {
		applog("Setup: address already has an account");
		MessageBoxW(d, L"There's already an account with this address.", L"Account",
			MB_OK | MB_ICONEXCLAMATION);
		SetFocus(item(d, ID_ADDR));
		SendMessageW(item(d, ID_ADDR), EM_SETSEL, 0, -1);
		acct_wipe(a);
		LocalFree(a);
		return;
	}
	if (!st->editing || !same_conn(a, &st->orig)) {
		if (st->editing && acct_paired(&st->orig) && (strcmp(a->pair_id, st->orig.pair_id) != 0
			|| memcmp(a->pair_key, st->orig.pair_key, sizeof a->pair_key) != 0))
		{
			/* Tickets of the old pairing go before the login test keeps new ones. */
			char name[40];

			acct_tickets_name(st->orig.address, name);
			pm_eng_pair_wipe(name);
		}
		EnableWindow(d, FALSE);
		prog_begin(st->editing ? "Checking the login" : "Logging in");
		err = mail_test_login(a, server, sizeof server);
		if (err != PM_OK && err != PM_ERR_CANCEL) {
			if (server[0] != 0) {
				sprintf(s, "%s\nThe server says: %.110s", pm_err_text(err), server);
			} else {
				strcpy(s, pm_err_text(err));
			}
			prog_fail(s);
		}
		EnableWindow(d, TRUE);
		prog_end();
		SetFocus(item(d, ID_PASS));
		if (err != PM_OK) {
			sprintf(s, "Setup: login failed: %s (%d)", pm_err_text(err), err);
			applog(s);
			acct_wipe(a);
			LocalFree(a);
			return;
		}
		applog("Setup: login ok");
	}
	err = acct_save(st->idx, a);
	sprintf(s, "Setup: account %d saved: %d", st->idx + 1, err);
	applog(s);
	acct_wipe(a);
	LocalFree(a);
	if (err != PM_OK) {
		strcpy(st->note, "The account can't be saved, the storage may be full");
		note(d);
		st->note[0] = 0;
		return;
	}
	EndDialog(d, IDOK);
}

/* ---- the signature ---- */

#define IDC_SIGTEXT 10

/* Each line end is two characters in the edit: the limit is PM_SIG_MAX of LF text. */
static void
sig_limit(HWND e)
{
	WCHAR w[2 * PM_SIG_MAX + 2];
	int n, i, lines = 0;

	n = GetWindowTextW(e, w, 2 * PM_SIG_MAX + 2);
	for (i = 0; i < n; i++) {
		lines += w[i] == L'\n';
	}
	SendMessageW(e, EM_LIMITTEXT, (WPARAM)(PM_SIG_MAX + lines), 0);
}

static WNDPROC sig_old;

/* Enter is a new line in the signature; Ctrl+Enter is OK, as Send is in compose. */
static LRESULT CALLBACK
sig_edit_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg == WM_KEYDOWN && wp == VK_RETURN && GetKeyState(VK_CONTROL) < 0) {
		PostMessageW(GetParent(w), WM_COMMAND, IDOK, 0);
		return 0;
	}
	if (msg == WM_CHAR && wp == 10) {
		return 0;   /* Ctrl+Enter's character */
	}
	return CallWindowProcW(sig_old, w, msg, wp, lp);
}

static void
sig_init(HWND d)
{
	WCHAR w[2 * PM_SIG_MAX + 2];
	RECT cr;
	HWND e;
	int i, n = 0, wd = 420, ht = 160;

	SetWindowTextW(d, L"Signature");
	MoveWindow(d, app_area.left + (app_area.right - app_area.left - wd) / 2,
		app_area.top + (app_area.bottom - app_area.top - ht) / 2, wd, ht, FALSE);
	GetClientRect(d, &cr);
	e = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP | WS_VSCROLL
		| ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL, 4, 4, cr.right - 8, cr.bottom - 8, d,
		(HMENU)IDC_SIGTEXT, app_inst, NULL);
	SendMessageW(e, WM_SETFONT, (WPARAM)app_ui, 0);
	sig_old = (WNDPROC)SetWindowLongW(e, GWL_WNDPROC, (LONG)sig_edit_proc);
	for (i = 0; st->sig[i] != 0 && n < 2 * PM_SIG_MAX; i++) {
		if (st->sig[i] == '\n') {
			w[n++] = L'\r';
		}
		w[n++] = (WCHAR)(unsigned char)st->sig[i];
	}
	w[n] = 0;
	SetWindowTextW(e, w);
	sig_limit(e);
#ifdef PM_CE_WM
	wm_dialog(d, NULL);
	wm_flow(d);
#endif
	SetFocus(e);
}

static void
sig_take(HWND d)
{
	WCHAR w[2 * PM_SIG_MAX + 2];
	int i, n, k = 0;

	n = GetWindowTextW(GetDlgItem(d, IDC_SIGTEXT), w, 2 * PM_SIG_MAX + 2);
	for (i = 0; i < n && k < PM_SIG_MAX; i++) {
		if (w[i] != L'\r') {
			st->sig[k++] = w[i] < 256 ? (char)w[i] : '?';
		}
	}
	st->sig[k] = 0;
}

static BOOL CALLBACK
sig_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
	(void)lp;
	switch (msg) {
	case WM_INITDIALOG:
		sig_init(d);
		return FALSE;
	case WM_COMMAND:
		if (LOWORD(wp) == IDC_SIGTEXT && HIWORD(wp) == EN_CHANGE) {
			sig_limit((HWND)lp);
			return TRUE;
		}
		if (LOWORD(wp) == IDOK) {
			sig_take(d);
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

/* An empty dialog template run with proc; titled, with OK in the caption. */
static int
dialog(HWND owner, DLGPROC proc)
{
	/* A DLGTEMPLATE with no controls, no menu, class or title (set by proc); DWORD aligned. */
	DWORD tmpl[8];
	DLGTEMPLATE *t = (DLGTEMPLATE *)tmpl;

	memset(tmpl, 0, sizeof tmpl);
	t->style = WS_POPUP | WS_VISIBLE | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
#ifndef PM_CE_WM
	t->dwExtendedStyle = WS_EX_CAPTIONOKBTN;
#endif
	t->cx = 150;
	t->cy = 100;
	return DialogBoxIndirectParamW(app_inst, t, owner, proc, 0);
}

static BOOL CALLBACK
setup_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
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
#ifdef PM_CE_WM
		/* The field with the focus scrolled into view. */
		if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == CBN_SETFOCUS || HIWORD(wp) == BN_SETFOCUS) {
			wm_scroll_to(d, (HWND)lp);
		}
#endif
		switch (LOWORD(wp)) {
		case IDOK:
			save(d);
			return TRUE;
		case IDCANCEL:
			EndDialog(d, IDCANCEL);
			return TRUE;
		case ID_SIG:
			if (dialog(d, sig_proc) == IDOK) {
				applog("Setup: signature changed");
			}
			SetFocus(item(d, ID_SIG));
			return TRUE;
		case ID_SVC:
			if (HIWORD(wp) == CBN_SELCHANGE) {
				st->note[0] = 0;
				svc_changed(d);
			}
			return TRUE;
		case ID_VIA:
		case ID_FS:
			if (HIWORD(wp) == CBN_SELCHANGE) {
				st->note[0] = 0;
				states(d);
			}
			return TRUE;
		case ID_PID:
		case ID_IPORT:
		case ID_SPORT:
			if (HIWORD(wp) == EN_CHANGE) {
				st->note[0] = 0;
				note(d);
			}
			return TRUE;
		}
		break;
	}
	return FALSE;
}

int
setup_run(HWND owner, int i, int first_run)
{
	/* A DLGTEMPLATE with no controls, no menu, class or title (set in init); DWORD aligned. */
	static DWORD tmpl[8];
	DLGTEMPLATE *t = (DLGTEMPLATE *)tmpl;
	int r;
	char s[60];

	st = (setup_st *)LocalAlloc(LPTR, sizeof *st);
	if (st == NULL) {
		return IDCANCEL;
	}
	st->idx = i;
	st->first_run = first_run;
	st->editing = i < acct_count();
	if (!st->editing || acct_load(i, &st->orig) != PM_OK) {
		st->editing = 0;
		acct_defaults(&st->orig);
	}
	strcpy(st->sig, st->orig.sig);
	memset(tmpl, 0, sizeof tmpl);
	t->style = WS_POPUP | WS_VISIBLE | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
#ifndef PM_CE_WM
	t->dwExtendedStyle = WS_EX_CAPTIONOKBTN;
#endif
	t->cx = 300;
	t->cy = 100;
	sprintf(s, "Setup: %s account %d", st->editing ? "editing" : "new", i + 1);
	applog(s);
	r = DialogBoxIndirectParamW(app_inst, t, owner, setup_proc, 0);
	acct_wipe(&st->orig);
	LocalFree(st);
	st = NULL;
	return r;
}

/* ---- the account list ---- */

enum { IDC_ALIST = 10, IDC_NEW, IDC_EDIT, IDC_DELETE };

static int list_sel;

static void
list_fill(HWND d)
{
	HWND l = GetDlgItem(d, IDC_ALIST);
	WCHAR w[PM_IMAP_USER_MAX + 1];
	ce_acct *a;
	int i, n = acct_count();

	SendMessageW(l, LB_RESETCONTENT, 0, 0);
	a = (ce_acct *)LocalAlloc(LMEM_FIXED, sizeof *a);
	for (i = 0; a != NULL && i < n; i++) {
		if (acct_load(i, a) == PM_OK) {
			app_wide(w, PM_IMAP_USER_MAX + 1, a->address, -1);
		} else {
			wcscpy(w, L"(can't be read)");
		}
		acct_wipe(a);
		SendMessageW(l, LB_ADDSTRING, 0, (LPARAM)w);
	}
	if (a != NULL) {
		LocalFree(a);
	}
	if (list_sel >= n) {
		list_sel = n - 1;
	}
	if (list_sel < 0) {
		list_sel = 0;
	}
	SendMessageW(l, LB_SETCURSEL, (WPARAM)list_sel, 0);
	EnableWindow(GetDlgItem(d, IDC_EDIT), n > 0);
	EnableWindow(GetDlgItem(d, IDC_DELETE), n > 0);
}

static void
list_init(HWND d)
{
	RECT cr;
	HWND c;
	int wd = 440, ht = 170, bx, i;
	static const WCHAR *const names[] = { L"&New...", L"&Edit...", L"&Delete" };

	SetWindowTextW(d, L"Accounts");
#ifdef PM_CE_WM
	/* Full screen: the list, then the three buttons in a row under it. */
	wm_dialog(d, NULL);
	GetClientRect(d, &cr);
	{
		int m = WM_S(4), bh = WM_S(22), bw = (cr.right - 4 * m) / 3;

		c = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_TABSTOP
			| LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, m, m, cr.right - 2 * m, cr.bottom - bh - 3 * m, d,
			(HMENU)IDC_ALIST, app_inst, NULL);
		SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
		for (i = 0; i < 3; i++) {
			c = CreateWindowExW(0, L"BUTTON", names[i], WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
				m + i * (bw + m), cr.bottom - bh - m, bw, bh, d, (HMENU)(IDC_NEW + i), app_inst, NULL);
			SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
		}
		(void)wd;
		(void)ht;
		(void)bx;
		list_fill(d);
		SetFocus(GetDlgItem(d, IDC_ALIST));
		return;
	}
#endif
	MoveWindow(d, app_area.left + (app_area.right - app_area.left - wd) / 2,
		app_area.top + (app_area.bottom - app_area.top - ht) / 2, wd, ht, FALSE);
	GetClientRect(d, &cr);
	bx = cr.right - 92;
	c = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_TABSTOP
		| LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 4, 4, bx - 10, cr.bottom - 8, d, (HMENU)IDC_ALIST,
		app_inst, NULL);
	SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
	for (i = 0; i < 3; i++) {
		c = CreateWindowExW(0, L"BUTTON", names[i], WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			bx, 4 + i * 26, 88, 22, d, (HMENU)(IDC_NEW + i), app_inst, NULL);
		SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
	}
	list_fill(d);
	SetFocus(GetDlgItem(d, IDC_ALIST));
}

static void
list_edit(HWND d, int i)
{
	char s[40];

	sprintf(s, "Accounts: %s %d", i < acct_count() ? "edit" : "new", i + 1);
	applog(s);
	if (setup_run(d, i, 0) == IDOK) {
		list_sel = i;
	}
	list_fill(d);
	SetFocus(GetDlgItem(d, IDC_ALIST));
}

/* Delete asks first, then takes the account and the mail kept for it, as the Palm does. */
static void
list_delete(HWND d, int i)
{
	char s[PM_IMAP_USER_MAX + 80];
	WCHAR w[PM_IMAP_USER_MAX + 80];
	ce_acct *a;
	int err;

	a = (ce_acct *)LocalAlloc(LMEM_FIXED, sizeof *a);
	if (a == NULL) {
		return;
	}
	if (acct_load(i, a) != PM_OK) {
		a->address[0] = 0;
	}
	sprintf(s, "Delete %s and the mail kept for it on this device?",
		a->address[0] != 0 ? a->address : "this account");
	app_wide(w, PM_IMAP_USER_MAX + 80, s, -1);
	if (MessageBoxW(d, w, L"Delete", MB_YESNO | MB_ICONQUESTION) == IDYES) {
		if (a->address[0] != 0) {
			acct_cache_delete(a->address);
		} else {
			applog("Accounts: address unreadable, its mail kept");
		}
		err = acct_delete(i);
		sprintf(s, "Accounts: deleted %d: %d", i + 1, err);
		applog(s);
		list_sel = i;
	} else {
		applog("Accounts: delete not confirmed");
	}
	acct_wipe(a);
	LocalFree(a);
	list_fill(d);
	SetFocus(GetDlgItem(d, IDC_ALIST));
}

static BOOL CALLBACK
list_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
	int i;

	(void)lp;
	switch (msg) {
	case WM_INITDIALOG:
		list_init(d);
		return FALSE;
	case WM_COMMAND:
		i = (int)SendMessageW(GetDlgItem(d, IDC_ALIST), LB_GETCURSEL, 0, 0);
		if (i >= 0) {
			list_sel = i;
		}
		switch (LOWORD(wp)) {
		case IDOK:
		case IDCANCEL:
			EndDialog(d, IDOK);
			return TRUE;
		case IDC_NEW:
			list_edit(d, acct_count());
			return TRUE;
		case IDC_EDIT:
			if (i >= 0) {
				list_edit(d, i);
			}
			return TRUE;
		case IDC_DELETE:
			if (i >= 0) {
				list_delete(d, i);
			}
			return TRUE;
		case IDC_ALIST:
			if (HIWORD(wp) == LBN_DBLCLK && i >= 0) {
				list_edit(d, i);
			}
			return TRUE;
		}
		break;
	}
	return FALSE;
}

void
setup_list(HWND owner, int i)
{
	list_sel = i;
	applog("Showing accounts");
	dialog(owner, list_proc);
}
