/*
 * Writing mail on Windows CE (app.h), as palm/compose.c does on the Palm:
 * a window over the main one with its own command bar (File, Edit, Send
 * and Save Draft, ? and X), To, Cc and Subject in one-line edits under
 * their labels, the body in a multiline edit filling the rest and a status
 * bar. The texts live in the edits; a send or a draft reads them out as
 * Latin-1 with LF line ends, which is what core/ takes.
 *
 * Drafts are the Palm's: the "pMail Drafts" store, one record each:
 * version 2, a pad byte, then the account's address, To, Cc, Subject,
 * body, In-Reply-To and References, each ending in a NUL. The newest is
 * the last. A failed send keeps a draft, as on the Palm; there's no outbox.
 */
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "plat_ce.h"
#include "pm_plat.h"
#include "pm_reply.h"

#define BODY_MAX       32000UL    /* the body, in characters with LF line ends */
#define FIELD_MAX      250        /* To, Cc and Subject, as typed */
#define DRAFTS         "pMail Drafts"
#define DRAFT_VERSION  2          /* 1 had no In-Reply-To and References; still read */
#define LABEL_W        58
#define IDC_CBAR       1
#define IDC_CSTATUS    2
#define IDC_FIELD      10         /* + F_* */

enum { F_TO, F_CC, F_SUBJ, F_BODY, F_COUNT };
enum { C_SEND = 601, C_SAVE, C_CLOSE, C_UNDO, C_CUT, C_COPY, C_PASTE, C_SELALL };

static const WCHAR *const labels[3] = { L"To:", L"Cc:", L"Subject:" };

static HWND cw, cbar, cstatus, ed[F_COUNT];
static WNDPROC old_ed[F_COUNT];
static int is_open, sending, registered;
static long draft_idx = -1;        /* the draft this came from or was saved as, -1 if none */
static int body_first;             /* the caret starts at the top of the body */
static int last_k;                 /* the field that last had the focus */
static const char *what = "New message";
static char irt[PM_ENV_ID];        /* In-Reply-To of a reply, "" if none */
static char refs[PM_ENV_REFS];
static char note[120];
static char errtext[400];

/* ---- text in and out of the edits ---- */

/* s (LF or CRLF ends) into field k; its limit at least lim characters of LF text. */
static void
set_field(int k, const char *s, unsigned long lim)
{
	unsigned long len = strlen(s), i, n = 0, lines = 0;
	WCHAR *w = (WCHAR *)LocalAlloc(LMEM_FIXED, (2 * len + 1) * sizeof(WCHAR));

	if (w != NULL) {
		for (i = 0; i < len; i++) {
			if (s[i] == '\r') {
				continue;
			}
			if (s[i] == '\n') {
				w[n++] = L'\r';
				lines++;
			}
			w[n++] = (WCHAR)(unsigned char)s[i];
		}
		w[n] = 0;
		SetWindowTextW(ed[k], w);
		LocalFree(w);
	}
	/* Each line end is two characters in the edit. */
	if (len > lim) {
		lim = len;
	}
	SendMessageW(ed[k], EM_LIMITTEXT, (WPARAM)(lim + lines), 0);
	SendMessageW(ed[k], EM_SETMODIFY, FALSE, 0);
}

/* Field k as Latin-1 with LF line ends (others as '?'), in LocalAlloc'd memory; NULL if there's none. */
static char *
get_field(int k)
{
	int len = GetWindowTextLengthW(ed[k]), i, n = 0;
	WCHAR *w = (WCHAR *)LocalAlloc(LMEM_FIXED, (len + 1) * sizeof(WCHAR));
	char *s = (char *)LocalAlloc(LMEM_FIXED, len + 1);

	if (w == NULL || s == NULL) {
		if (w != NULL) {
			LocalFree(w);
		}
		if (s != NULL) {
			LocalFree(s);
		}
		return NULL;
	}
	len = GetWindowTextW(ed[k], w, len + 1);
	for (i = 0; i < len; i++) {
		if (w[i] != L'\r') {
			s[n++] = w[i] < 256 ? (char)w[i] : '?';
		}
	}
	s[n] = 0;
	LocalFree(w);
	return s;
}

static void
free_fields(char *t[F_COUNT])
{
	int k;

	for (k = 0; k < F_COUNT; k++) {
		if (t[k] != NULL) {
			LocalFree(t[k]);
			t[k] = NULL;
		}
	}
}

/* All four fields, or 0 with none kept when there's no memory. */
static int
get_fields(char *t[F_COUNT])
{
	int k;

	for (k = 0; k < F_COUNT; k++) {
		t[k] = get_field(k);
	}
	for (k = 0; k < F_COUNT; k++) {
		if (t[k] == NULL) {
			free_fields(t);
			return 0;
		}
	}
	return 1;
}

static int
any_text(void)
{
	int k;

	for (k = 0; k < F_COUNT; k++) {
		if (GetWindowTextLengthW(ed[k]) > 0) {
			return 1;
		}
	}
	return 0;
}

static int
any_dirty(void)
{
	int k;

	for (k = 0; k < F_COUNT; k++) {
		if (SendMessageW(ed[k], EM_GETMODIFY, 0, 0)) {
			return 1;
		}
	}
	return 0;
}

/* ---- drafts ---- */

static int
same_address(const char *a, const char *b)
{
	for (; *a != 0 && *b != 0; a++, b++) {
		char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
		char y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;

		if (x != y) {
			return 0;
		}
	}
	return *a == *b;
}

/* The record's strings: address, the four texts, In-Reply-To and References. 0 if it's not a draft. */
static int
draft_parse(const char *p, unsigned long size, const char *s[1 + F_COUNT + 2])
{
	unsigned long pos = 2, i;
	int k, n;

	if (size < 2 || (p[0] != 1 && p[0] != DRAFT_VERSION)) {
		return 0;
	}
	n = p[0] == 1 ? 1 + F_COUNT : 1 + F_COUNT + 2;
	s[1 + F_COUNT] = s[2 + F_COUNT] = "";
	for (k = 0; k < n; k++) {
		s[k] = p + pos;
		for (i = pos; i < size && p[i] != 0; i++) {
		}
		if (i >= size) {
			return 0;
		}
		pos = i + 1;
	}
	return 1;
}

/* Record i of store h in LocalAlloc'd memory (*size its length), NULL if it can't be read. */
static char *
draft_get(long h, unsigned long i, unsigned long *size)
{
	char *p;

	if (pm_plat_store_get(h, i, NULL, 0, size) != PM_OK) {
		return NULL;
	}
	p = (char *)LocalAlloc(LMEM_FIXED, *size + 1);
	if (p != NULL && pm_plat_store_get(h, i, p, *size, size) != PM_OK) {
		LocalFree(p);
		p = NULL;
	}
	return p;
}

int
compose_drafts(const char *address)
{
	const char *s[1 + F_COUNT + 2];
	unsigned long size;
	long h, n, i;
	int count = 0;
	char *p;

	h = pm_plat_store_open(DRAFTS);
	if (h < 0) {
		return 0;
	}
	n = pm_plat_store_count(h);
	for (i = 0; i < n; i++) {
		p = draft_get(h, (unsigned long)i, &size);
		if (p != NULL) {
			if (draft_parse(p, size, s) && same_address(s[0], address)) {
				count++;
			}
			LocalFree(p);
		}
	}
	pm_plat_store_close(h);
	return count;
}

/* Takes draft idx out, the ones after it moving down so the newest stays last. */
static void
draft_delete(long idx)
{
	long h;

	if (idx < 0) {
		return;
	}
	h = pm_plat_store_open(DRAFTS);
	if (h < 0) {
		return;
	}
	pm_ce_store_remove(h, (unsigned long)idx);
	pm_plat_store_close(h);
}

void
compose_drafts_delete(const char *address)
{
	const char *s[1 + F_COUNT + 2];
	unsigned long size;
	long h, i;
	int mine;
	char *p;

	h = pm_plat_store_open(DRAFTS);
	if (h < 0) {
		return;
	}
	i = pm_plat_store_count(h);
	pm_plat_store_close(h);
	while (--i >= 0) {
		h = pm_plat_store_open(DRAFTS);
		if (h < 0) {
			return;
		}
		p = draft_get(h, (unsigned long)i, &size);
		pm_plat_store_close(h);
		mine = p != NULL && draft_parse(p, size, s) && same_address(s[0], address);
		if (p != NULL) {
			LocalFree(p);
		}
		if (mine) {
			draft_delete(i);
		}
	}
}

/* Writes the texts as the draft (a new record, or replacing draft_idx). PM_OK or the store's error. */
static int
draft_write(char *t[F_COUNT], unsigned long *need)
{
	const char *addr = mail_acct()->address;
	unsigned long size = 2 + strlen(addr) + 1 + strlen(irt) + 1 + strlen(refs) + 1, pos;
	long h, n;
	char *rec;
	int k, err;

	for (k = 0; k < F_COUNT; k++) {
		size += strlen(t[k]) + 1;
	}
	*need = size;
	if (size > PM_STORE_REC_MAX) {
		return PM_ERR_STORE;
	}
	rec = (char *)LocalAlloc(LMEM_FIXED, size);
	if (rec == NULL) {
		return PM_ERR_NOMEM;
	}
	rec[0] = DRAFT_VERSION;
	rec[1] = 0;
	pos = 2;
	strcpy(rec + pos, addr);
	pos += strlen(addr) + 1;
	for (k = 0; k < F_COUNT; k++) {
		strcpy(rec + pos, t[k]);
		pos += strlen(t[k]) + 1;
	}
	strcpy(rec + pos, irt);
	pos += strlen(irt) + 1;
	strcpy(rec + pos, refs);
	h = pm_plat_store_open(DRAFTS);
	if (h < 0) {
		LocalFree(rec);
		return (int)h;
	}
	n = pm_plat_store_count(h);
	if (draft_idx < 0 || draft_idx >= n) {
		draft_idx = n;
	}
	err = pm_plat_store_put(h, (unsigned long)draft_idx, rec, size, NULL, 0);
	pm_plat_store_close(h);
	LocalFree(rec);
	if (err != PM_OK && draft_idx == n) {
		draft_idx = -1;
	}
	return err;
}

/* Saves the fields as the draft. When storage is full the cache gives way and it's tried once more. */
static int
save_fields(void)
{
	char *t[F_COUNT], s[60];
	unsigned long need = 0;
	int err, k;

	if (!get_fields(t)) {
		applog("Compose: draft not saved, no memory");
		return PM_ERR_NOMEM;
	}
	err = draft_write(t, &need);
	if (err == PM_ERR_STORE && need <= PM_STORE_REC_MAX && pm_eng_squeeze(need) == PM_OK) {
		err = draft_write(t, &need);
	}
	free_fields(t);
	if (err != PM_OK) {
		sprintf(s, "Compose: draft not saved (%d)", err);
		applog(s);
		return err;
	}
	for (k = 0; k < F_COUNT; k++) {
		SendMessageW(ed[k], EM_SETMODIFY, FALSE, 0);
	}
	return PM_OK;
}

/* ---- the window ---- */

static void
show_note(void)
{
	char s[PM_IMAP_USER_MAX + 8];
	WCHAR w[PM_IMAP_USER_MAX + 8];

	app_wide(w, PM_IMAP_USER_MAX + 8, note[0] != 0 ? note : draft_idx >= 0 ? "Draft" : what, -1);
	SendMessageW(cstatus, SB_SETTEXTW, 0, (LPARAM)w);
	sprintf(s, "From %.*s", PM_IMAP_USER_MAX, mail_acct()->address);
	app_wide(w, PM_IMAP_USER_MAX + 8, s, -1);
	SendMessageW(cstatus, SB_SETTEXTW, 1, (LPARAM)w);
}

static void
set_note(const char *s, int err)
{
	char line[16 + sizeof note];

	strncpy(note, s, sizeof note - 1);
	note[sizeof note - 1] = 0;
	if (err && note[0] != 0) {
		sprintf(line, "Compose note: %s", note);
		applog(line);
	}
	show_note();
}

static int
field_of(HWND w)
{
	int k;

	for (k = 0; k < F_COUNT; k++) {
		if (ed[k] == w) {
			return k;
		}
	}
	return -1;
}

static void
focus_to(int k)
{
	int len;

	if (k < 0 || k >= F_COUNT) {
		return;
	}
	SetFocus(ed[k]);
	/* A new body untouched (the signature, a quote) is written from the top. */
	if (k == F_BODY && draft_idx < 0 && !SendMessageW(ed[k], EM_GETMODIFY, 0, 0)) {
		len = 0;
	} else {
		len = GetWindowTextLengthW(ed[k]);
	}
	SendMessageW(ed[k], EM_SETSEL, (WPARAM)len, (LPARAM)len);
	SendMessageW(ed[k], EM_SCROLLCARET, 0, 0);
}

/* Closes compose and hands back to the main window with s in its status bar. */
static void
close_compose(const char *s, int err)
{
	char line[80];
	HWND w = cw;

	sprintf(line, "Compose: closed%s%.60s", s[0] != 0 ? ", " : "", s);
	applog(line);
	is_open = 0;
	cw = NULL;
	draft_idx = -1;
	ShowWindow(w, SW_HIDE);
	PostMessageW(w, WM_APP, 0, 0);   /* destroyed there: we may be inside the command bar's click */
	mail_compose_done(s, err);
}

/* Adds s to errtext, cut to fit. */
static void
err_add(const char *s)
{
	size_t n = strlen(errtext);

	while (*s != 0 && n < sizeof errtext - 1) {
		errtext[n++] = *s++;
	}
	errtext[n] = 0;
}

/* What went wrong: the error (or what the dial said), the address, the server's words. */
static void
error_text(int err)
{
	errtext[0] = 0;
	err_add("Not sent: ");
	err_add(!pm_eng_v.reached && mail_net_fail()[0] != 0 ? mail_net_fail() : pm_err_text(err));
	if (!pm_eng_v.reached && pm_eng_v.s_bad[0] != 0 && err != PM_ERR_NORCPT) {
		err_add(": ");
		err_add(pm_eng_v.s_bad);
	}
	if (pm_eng_v.reached && pm_eng_v.s_bad[0] != 0) {
		err_add(" (");
		err_add(pm_eng_v.s_bad);
		err_add(")");
	}
	if (pm_eng_v.reached && pm_eng_v.s_text[0] != 0) {
		err_add(". The server said: ");
		if (pm_eng_v.s_code[0] != 0) {
			err_add(pm_eng_v.s_code);
			err_add(" ");
		}
		err_add(pm_eng_v.s_text);
	}
}

/* The device's zone: minutes east of UTC, daylight saving included. */
static long
zone_minutes(void)
{
	TIME_ZONE_INFORMATION z;
	DWORD r;
	long bias;

	memset(&z, 0, sizeof z);
	r = GetTimeZoneInformation(&z);
	if (r == 0xFFFFFFFFUL) {
		return 0;
	}
	bias = z.Bias;
	if (r == TIME_ZONE_ID_DAYLIGHT) {
		bias += z.DaylightBias;
	} else if (r == TIME_ZONE_ID_STANDARD) {
		bias += z.StandardBias;
	}
	return -bias;
}

/* Send: check, connect, log in, send. Sent closes compose; else a draft is kept and it stays. */
static void
do_send(void)
{
	char *t[F_COUNT], s[100];
	WCHAR w[400];
	int err;

	if (!get_fields(t)) {
		mail_modal(1);
		MessageBoxW(cw, L"Not enough memory to send it", L"Not sent", MB_OK | MB_ICONEXCLAMATION);
		mail_modal(0);
		focus_to(F_BODY);
		return;
	}
	sending = 1;
	mail_busy("Sending");
	err = pm_eng_send(t[F_TO], t[F_CC], t[F_SUBJ], t[F_BODY], irt, refs, zone_minutes());
	if (err != PM_OK) {
		error_text(err);
		sprintf(s, "Compose: %s (%d)", pm_err_text(err), err);
		applog(s);
		if (pm_eng_v.reached && pm_eng_v.s_text[0] != 0) {
			sprintf(s, "Server: [%s] %.80s", pm_eng_v.s_code, pm_eng_v.s_text);
			applog(s);
		}
	}
	prog_end();
	sending = 0;
	free_fields(t);
	if (err == PM_OK) {
		draft_delete(draft_idx);
		draft_idx = -1;
		close_compose("Sent", 0);
		return;
	}
	/* Nothing typed is lost: a draft is kept, and the text stays on screen. */
	if ((any_dirty() || draft_idx < 0) && save_fields() != PM_OK) {
		err_add(". Storage is full, so no draft was kept: send it before you leave.");
	} else {
		applog("Compose: draft saved");
		err_add(". A draft is kept.");
	}
	set_note("Not sent", 1);
	app_wide(w, 400, errtext, -1);
	mail_modal(1);
	MessageBoxW(cw, w, L"Not sent", MB_OK | MB_ICONEXCLAMATION);
	mail_modal(0);
	if (is_open) {
		SetFocus(ed[last_k]);
	}
}

/* Ctrl+S or Save Draft: the draft is kept and compose goes on. */
static void
save_now(void)
{
	HWND f = GetFocus();

	if (save_fields() != PM_OK) {
		set_note("Storage full, the draft can't be saved. Send it or make room", 1);
	} else {
		applog("Compose: draft saved");
		set_note("Draft saved", 0);
	}
	if (field_of(f) >= 0) {
		SetFocus(f);
	}
}

/* Escape, X or Close: straight back with nothing to keep, else the question. */
static void
cancel(void)
{
	HWND f = GetFocus();
	int r;

	if (!any_text()) {
		draft_delete(draft_idx);
		close_compose("", 0);
	} else if (!any_dirty() && draft_idx >= 0) {
		close_compose("Draft kept", 0);
	} else if (!any_dirty()) {
		close_compose("", 0);   /* a reply or forward with nothing typed */
	} else {
		applog("Compose: asking to save");
		mail_modal(1);
		r = MessageBoxW(cw, L"Save this message as a draft?", L"Close", MB_YESNOCANCEL | MB_ICONQUESTION);
		mail_modal(0);
		if (r == IDYES) {
			if (save_fields() != PM_OK) {
				set_note("Storage full, the draft can't be saved. Send it or make room", 1);
				SetFocus(field_of(f) >= 0 ? f : ed[F_BODY]);
				return;
			}
			applog("Compose: draft saved");
			close_compose("Draft saved", 0);
		} else if (r == IDNO) {
			draft_delete(draft_idx);
			close_compose("Not sent, not kept", 0);
		} else {
			applog("Compose: writing on");
			SetFocus(field_of(f) >= 0 ? f : ed[F_BODY]);
		}
	}
}

static int
ctrl_down(void)
{
	return GetKeyState(VK_CONTROL) < 0;
}

static void
command(int id)
{
	HWND f = GetFocus();
	int k = field_of(f);

	if (prog_busy() || sending) {
		return;
	}
	if (k < 0) {
		f = ed[F_BODY];
	}
	switch (id) {
	case C_SEND:
		do_send();
		break;
	case C_SAVE:
		save_now();
		break;
	case C_CLOSE:
		cancel();
		break;
	case C_UNDO:
		SendMessageW(f, EM_UNDO, 0, 0);
		break;
	case C_CUT:
		SendMessageW(f, WM_CUT, 0, 0);
		break;
	case C_COPY:
		SendMessageW(f, WM_COPY, 0, 0);
		break;
	case C_PASTE:
		SendMessageW(f, WM_PASTE, 0, 0);
		break;
	case C_SELALL:
		SetFocus(f);
		SendMessageW(f, EM_SETSEL, 0, -1);
		break;
	default:
		break;
	}
}

/* A key in field k: 1 when compose took it. */
static int
on_key(int k, UINT msg, WPARAM wp)
{
	pm_ce_stir((unsigned long)wp);
	if (prog_busy() || sending) {
		return 1;
	}
	if (msg == WM_KEYDOWN) {
		if (ctrl_down() && wp == VK_RETURN) {
			do_send();
			return 1;
		}
		if (ctrl_down() && wp == 'S') {
			save_now();
			return 1;
		}
		if (ctrl_down() && wp == 'A') {
			SendMessageW(ed[k], EM_SETSEL, 0, -1);
			return 1;
		}
		switch (wp) {
		case VK_ESCAPE:
			cancel();
			return 1;
		case VK_TAB:
			focus_to(GetKeyState(VK_SHIFT) < 0 ? (k + F_COUNT - 1) % F_COUNT : (k + 1) % F_COUNT);
			return 1;
		case VK_RETURN:
			if (k != F_BODY) {
				focus_to(k + 1);
				return 1;
			}
			return 0;
		case VK_UP:
		case VK_DOWN:
			if (k != F_BODY) {
				focus_to(wp == VK_UP ? k - 1 : k + 1);
				return 1;
			}
			return 0;
		default:
			return 0;
		}
	}
	/* WM_CHAR: the control characters of the keys above go; Ctrl+C, V, X and Z stay the edit's. */
	if (wp == '\t' || wp == 27 || wp == 10 || wp == 0x13 || wp == 1 || (wp == '\r' && k != F_BODY)) {
		return 1;
	}
	if (wp >= ' ' && note[0] != 0 && strcmp(note, "Not sent") != 0) {
		set_note("", 0);   /* "Draft saved" goes once there's more */
	}
	return 0;
}

static LRESULT CALLBACK
ed_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	int k = field_of(w);

	if (k < 0) {
		return DefWindowProcW(w, msg, wp, lp);
	}
	if (msg == WM_SETFOCUS) {
		last_k = k;
	}
	if ((msg == WM_KEYDOWN || msg == WM_CHAR) && (lock_due() || on_key(k, msg, wp))) {
		return 0;
	}
	return CallWindowProcW(old_ed[k], w, msg, wp, lp);
}

#ifdef PM_CE_WM
/* Send on the left soft key, the rest under Menu on the right. */
static HWND
make_bar(HWND w)
{
	HMENU bar = CreateMenu(), more = CreatePopupMenu();

	AppendMenuW(more, MF_STRING, C_SAVE, L"Save Draft");
	AppendMenuW(more, MF_STRING, C_CLOSE, L"Cancel");
	AppendMenuW(more, MF_SEPARATOR, 0, NULL);
	AppendMenuW(more, MF_STRING, C_UNDO, L"Undo");
	AppendMenuW(more, MF_SEPARATOR, 0, NULL);
	AppendMenuW(more, MF_STRING, C_CUT, L"Cut");
	AppendMenuW(more, MF_STRING, C_COPY, L"Copy");
	AppendMenuW(more, MF_STRING, C_PASTE, L"Paste");
	AppendMenuW(more, MF_SEPARATOR, 0, NULL);
	AppendMenuW(more, MF_STRING, C_SELALL, L"Select All");
	AppendMenuW(bar, MF_STRING, C_SEND, L"Send");
	AppendMenuW(bar, MF_POPUP | MF_STRING, (UINT)more, L"Menu");
	return wm_bar(w, bar);
}
#else
static HWND
make_bar(HWND w)
{
	HMENU menu = CreateMenu(), file = CreatePopupMenu(), edit = CreatePopupMenu();
	TBBUTTON b[3];
	HWND bar;
	int tools;

	AppendMenuW(file, MF_STRING, C_SEND, L"&Send\tCtrl+Enter");
	AppendMenuW(file, MF_STRING, C_SAVE, L"Save &Draft\tCtrl+S");
	AppendMenuW(file, MF_SEPARATOR, 0, NULL);
	AppendMenuW(file, MF_STRING, C_CLOSE, L"&Close\tEsc");
	AppendMenuW(edit, MF_STRING, C_UNDO, L"&Undo\tCtrl+Z");
	AppendMenuW(edit, MF_SEPARATOR, 0, NULL);
	AppendMenuW(edit, MF_STRING, C_CUT, L"Cu&t\tCtrl+X");
	AppendMenuW(edit, MF_STRING, C_COPY, L"&Copy\tCtrl+C");
	AppendMenuW(edit, MF_STRING, C_PASTE, L"&Paste\tCtrl+V");
	AppendMenuW(edit, MF_SEPARATOR, 0, NULL);
	AppendMenuW(edit, MF_STRING, C_SELALL, L"Select &All\tCtrl+A");
	AppendMenuW(menu, MF_POPUP | MF_STRING, (UINT)file, L"&File");
	AppendMenuW(menu, MF_POPUP | MF_STRING, (UINT)edit, L"&Edit");
	bar = CommandBar_Create(app_inst, w, IDC_CBAR);
	CommandBar_InsertMenubarEx(bar, NULL, (LPTSTR)menu, 0);
	tools = CommandBar_AddBitmap(bar, app_inst, IDB_TOOLS, BMP_COUNT, 16, 16);
	memset(b, 0, sizeof b);
	b[0].fsStyle = TBSTYLE_SEP;
	b[1].iBitmap = tools + BMP_SEND;
	b[1].idCommand = C_SEND;
	b[1].fsState = TBSTATE_ENABLED;
	b[1].fsStyle = TBSTYLE_BUTTON;
	b[2].iBitmap = tools + BMP_SAVE;
	b[2].idCommand = C_SAVE;
	b[2].fsState = TBSTATE_ENABLED;
	b[2].fsStyle = TBSTYLE_BUTTON;
	CommandBar_AddButtons(bar, 3, b);
	CommandBar_AddAdornments(bar, CMDBAR_HELP, 0);
	return bar;
}
#endif

static HWND
child(const WCHAR *cls, const WCHAR *text, DWORD style, int id)
{
	HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, cw, (HMENU)id,
		app_inst, NULL);

	if (c != NULL) {
		SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
	}
	return c;
}

#ifdef PM_CE_WM
static HWND lab[F_SUBJ + 1];

/* The three rows of a label and an edit, the body under them to the status bar, for the
 * client size (smaller while the SIP is up). */
static void
compose_layout(void)
{
	TEXTMETRICW tm;
	RECT r, s;
	HDC dc;
	int row, k, top = 0, bottom, lw = WM_S(LABEL_W) * 7 / 8;

	GetClientRect(cw, &r);
	SendMessageW(cstatus, WM_SIZE, 0, 0);
	GetWindowRect(cstatus, &s);
	dc = GetDC(cw);
	SelectObject(dc, app_ui);
	GetTextMetricsW(dc, &tm);
	ReleaseDC(cw, dc);
	row = tm.tmHeight + tm.tmExternalLeading + WM_S(7);
	bottom = r.bottom - (s.bottom - s.top);
	for (k = 0; k < F_SUBJ + 1; k++) {
		MoveWindow(lab[k], WM_S(3), top + k * row + WM_S(3), lw - WM_S(3), row - WM_S(4), TRUE);
		MoveWindow(ed[k], lw, top + k * row, r.right - lw - 1, row - 1, TRUE);
	}
	top += 3 * row + 1;
	MoveWindow(ed[F_BODY], 0, top, r.right, bottom > top ? bottom - top : 0, TRUE);
	if (ed[F_BODY] == GetFocus()) {
		SendMessageW(ed[F_BODY], EM_SCROLLCARET, 0, 0);
	}
}

static void
make_controls(void)
{
	int parts[2], k;
	RECT r;

	cbar = make_bar(cw);
	wm_fit(cw, cbar);
	cstatus = CreateStatusWindowW(WS_CHILD | WS_VISIBLE, L"", cw, IDC_CSTATUS);
	GetClientRect(cw, &r);
	parts[0] = r.right * 3 / 5;
	parts[1] = -1;
	SendMessageW(cstatus, SB_SETPARTS, 2, (LPARAM)parts);
	for (k = 0; k < F_SUBJ + 1; k++) {
		lab[k] = child(L"STATIC", labels[k], SS_LEFT | SS_NOPREFIX, 0);
		ed[k] = child(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, IDC_FIELD + k);
	}
	ed[F_BODY] = child(L"EDIT", L"", WS_BORDER | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL
		| ES_WANTRETURN, IDC_FIELD + F_BODY);
	SendMessageW(ed[F_BODY], EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(4, 2));
	for (k = 0; k < F_COUNT; k++) {
		old_ed[k] = (WNDPROC)SetWindowLongW(ed[k], GWL_WNDPROC, (LONG)ed_proc);
	}
	compose_layout();
}
#else
/* The bar, three rows of a label and an edit, the body and the status bar. */
static void
make_controls(void)
{
	TEXTMETRICW tm;
	RECT r, s;
	HDC dc;
	int parts[2], top, row, k, bottom;
	HWND l;

	cbar = make_bar(cw);
	cstatus = CreateStatusWindowW(WS_CHILD | WS_VISIBLE, L"", cw, IDC_CSTATUS);
	GetClientRect(cw, &r);
	parts[0] = r.right * 3 / 5;
	parts[1] = -1;
	SendMessageW(cstatus, SB_SETPARTS, 2, (LPARAM)parts);
	GetWindowRect(cstatus, &s);
	dc = GetDC(cw);
	SelectObject(dc, app_ui);
	GetTextMetricsW(dc, &tm);
	ReleaseDC(cw, dc);
	row = tm.tmHeight + tm.tmExternalLeading + 7;
	top = CommandBar_Height(cbar) + 2;
	bottom = r.bottom - (s.bottom - s.top);
	for (k = 0; k < F_SUBJ + 1; k++) {
		l = child(L"STATIC", labels[k], SS_LEFT | SS_NOPREFIX, 0);
		MoveWindow(l, 4, top + k * row + 3, LABEL_W - 4, row - 4, FALSE);
		ed[k] = child(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, IDC_FIELD + k);
		MoveWindow(ed[k], LABEL_W, top + k * row, r.right - LABEL_W - 4, row - 1, FALSE);
	}
	top += 3 * row + 1;
	ed[F_BODY] = child(L"EDIT", L"", WS_BORDER | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL
		| ES_WANTRETURN, IDC_FIELD + F_BODY);
	MoveWindow(ed[F_BODY], 0, top, r.right, bottom - top, FALSE);
	SendMessageW(ed[F_BODY], EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(4, 2));
	for (k = 0; k < F_COUNT; k++) {
		old_ed[k] = (WNDPROC)SetWindowLongW(ed[k], GWL_WNDPROC, (LONG)ed_proc);
	}
}
#endif

static LRESULT CALLBACK
compose_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
#ifdef PM_CE_WM
	if (msg == WM_ACTIVATE || msg == WM_SETTINGCHANGE) {
		/* The shell resizes the window for the SIP, and WM_SIZE lays it out again. */
		wm_shell_msg(w, msg, wp, lp);
		if (msg == WM_ACTIVATE && LOWORD(wp) != WA_INACTIVE && !lock_due()) {
			compose_focus();
		}
		return 0;
	}
	if (msg == WM_SIZE) {
		if (cstatus != NULL && ed[F_BODY] != NULL) {
			compose_layout();
		}
		return 0;
	}
#endif
	switch (msg) {
	case WM_COMMAND:
		if (LOWORD(wp) >= C_SEND && LOWORD(wp) <= C_SELALL && !lock_due()) {
			command(LOWORD(wp));
		}
		return 0;
	case WM_SETFOCUS:
		if (!lock_due()) {
			compose_focus();
		}
		return 0;
	case WM_HELP:
		if (!prog_busy()) {
			mail_help(w);
			compose_focus();
		}
		return 0;
	case WM_CLOSE:
		/* The command bar's X. */
		if (!prog_busy() && !sending) {
			cancel();
		}
		return 0;
	case WM_APP:
		DestroyWindow(w);
		return 0;
	case WM_CTLCOLORSTATIC:
		/* The labels on the window's white, not the dialog grey. */
		SetBkColor((HDC)wp, GetSysColor(COLOR_WINDOW));
		return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
	}
	return DefWindowProcW(w, msg, wp, lp);
}

/* The window over the main one, with t's texts; the caret where the Palm puts it. */
static int
start(char *const t[F_COUNT])
{
	static const unsigned long lim[F_COUNT] = { FIELD_MAX, FIELD_MAX, FIELD_MAX, BODY_MAX };
	char s[80];
	RECT r;
	int k;

	if (!registered) {
		WNDCLASSW wc;

		memset(&wc, 0, sizeof wc);
		wc.lpfnWndProc = compose_proc;
		wc.hInstance = app_inst;
		wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
		wc.lpszClassName = L"pMailCompose";
		if (!RegisterClassW(&wc)) {
			return 0;
		}
		registered = 1;
	}
#ifdef PM_CE_WM
	/* Its own window over the main one, for its own soft keys. */
	(void)r;
	cstatus = NULL;
	memset(ed, 0, sizeof ed);
	cw = CreateWindowExW(0, L"pMailCompose", L"pMail", WS_POPUP | WS_CLIPCHILDREN, 0, 0, 10, 10,
		app_main, NULL, app_inst, NULL);
#else
	GetClientRect(app_main, &r);
	cw = CreateWindowExW(0, L"pMailCompose", L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, r.right, r.bottom,
		app_main, NULL, app_inst, NULL);
#endif
	if (cw == NULL) {
		return 0;
	}
	make_controls();
	for (k = 0; k < F_COUNT; k++) {
		set_field(k, t[k], lim[k]);
	}
	note[0] = 0;
	sending = 0;
	last_k = F_TO;
	is_open = 1;
	show_note();
	mail_cover(1);
	SetWindowPos(cw, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
	ShowWindow(cw, SW_SHOW);
	UpdateWindow(cw);
	if (body_first && draft_idx < 0) {
		SetFocus(ed[F_BODY]);
		SendMessageW(ed[F_BODY], EM_SETSEL, 0, 0);
		SendMessageW(ed[F_BODY], EM_SCROLLCARET, 0, 0);
	} else {
		focus_to(F_TO);
	}
	sprintf(s, "Compose: %s%s", draft_idx >= 0 ? "draft " : "", what);
	applog(s);
	return 1;
}

void
compose_new(void)
{
	char sig[PM_SIG_MAX + 8], empty[1];
	char *t[F_COUNT];

	if (is_open) {
		return;
	}
	empty[0] = 0;
	draft_idx = -1;
	irt[0] = refs[0] = 0;
	what = "New message";
	body_first = 0;
	/* The signature under where the text goes. */
	pm_sig_text(sig, sizeof sig, mail_acct()->sig);
	t[F_TO] = t[F_CC] = t[F_SUBJ] = empty;
	t[F_BODY] = sig;
	if (!start(t)) {
		mail_compose_done("Not enough memory to write a message", 1);
	}
}

void
compose_reply(int kind)
{
	pm_eng_reply_out *o;
	char *body, *t[F_COUNT], s[100];
	unsigned long len;

	if (is_open) {
		return;
	}
	if (pm_eng_v.online && !pm_eng_v.env_have) {
		/* The reply fields of a body cached before they were kept; else From and Subject. */
		mail_busy("Getting ready to reply");
		pm_eng_env();
		prog_end();
	}
	o = (pm_eng_reply_out *)LocalAlloc(LMEM_FIXED, sizeof *o);
	body = (char *)LocalAlloc(LMEM_FIXED, PM_REPLY_BODY_MAX + 1);
	if (o == NULL || body == NULL) {
		if (o != NULL) {
			LocalFree(o);
		}
		if (body != NULL) {
			LocalFree(body);
		}
		applog("Reply: no memory for the body");
		mail_compose_done("Not enough memory to write a reply", 1);
		return;
	}
	len = pm_eng_reply(kind, o, body, PM_REPLY_BODY_MAX + 1);
	what = kind == PM_ENG_RE_FWD ? "Forward" : kind == PM_ENG_RE_ALL ? "Reply all" : "Reply";
	sprintf(s, "%s uid %lu: %lu characters, reply fields %s", what, pm_eng_v.cur.uid, len,
		pm_eng_v.env_have ? "kept" : "none");
	applog(s);
	if (kind == PM_ENG_RE_ALL) {
		what = "Reply to all";
	}
	draft_idx = -1;
	strncpy(irt, kind == PM_ENG_RE_FWD ? "" : o->msgid, sizeof irt - 1);
	irt[sizeof irt - 1] = 0;
	strncpy(refs, o->refs, sizeof refs - 1);
	refs[sizeof refs - 1] = 0;
	body_first = o->to[0] != 0;
	t[F_TO] = o->to;
	t[F_CC] = o->cc;
	t[F_SUBJ] = o->subj;
	t[F_BODY] = body;
	if (!start(t)) {
		mail_compose_done("Not enough memory to write a reply", 1);
	}
	LocalFree(body);
	LocalFree(o);
}

void
compose_draft(void)
{
	const char *s[1 + F_COUNT + 2];
	const char *address = mail_acct()->address;
	char *p = NULL, *t[F_COUNT];
	unsigned long size;
	long h, i;
	int k;

	if (is_open) {
		return;
	}
	h = pm_plat_store_open(DRAFTS);
	if (h >= 0) {
		for (i = pm_plat_store_count(h) - 1; i >= 0; i--) {
			p = draft_get(h, (unsigned long)i, &size);
			if (p != NULL && draft_parse(p, size, s) && same_address(s[0], address)) {
				break;
			}
			if (p != NULL) {
				LocalFree(p);
				p = NULL;
			}
		}
		pm_plat_store_close(h);
	}
	if (p == NULL) {
		applog("No drafts");
		mail_compose_done("No drafts", 0);
		return;
	}
	draft_idx = i;
	strncpy(irt, s[1 + F_COUNT], sizeof irt - 1);
	irt[sizeof irt - 1] = 0;
	strncpy(refs, s[2 + F_COUNT], sizeof refs - 1);
	refs[sizeof refs - 1] = 0;
	what = "Draft";
	body_first = 0;
	for (k = 0; k < F_COUNT; k++) {
		t[k] = (char *)s[1 + k];
	}
	if (!start(t)) {
		draft_idx = -1;
		mail_compose_done("Not enough memory to open the draft", 1);
	}
	LocalFree(p);
}

int
compose_active(void)
{
	return is_open;
}

void
compose_focus(void)
{
	if (is_open && field_of(GetFocus()) < 0) {
		SetFocus(ed[last_k]);
	}
}

void
compose_stop(void)
{
	if (!is_open) {
		return;
	}
	if (!sending && any_text() && any_dirty()) {
		int err = save_fields();

		if (err == PM_OK) {
			applog("Compose: draft saved");
		} else {
			WCHAR w[120];

			sprintf(errtext, "Couldn't save the draft: %.60s", pm_err_text(err));
			applog(errtext);
			app_wide(w, 120, errtext, -1);
			MessageBoxW(cw, w, L"Draft", MB_OK | MB_ICONEXCLAMATION);
		}
	}
	compose_drop();
}

void
compose_drop(void)
{
	if (!is_open) {
		return;
	}
	is_open = 0;
	DestroyWindow(cw);
	cw = NULL;
	draft_idx = -1;
}
