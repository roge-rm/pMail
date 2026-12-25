/*
 * The app lock on CE (app.h), as palm/lock.c: the "pMail Lock" store, the
 * unlock dialog at start and once locked, and the passphrase dialogs
 * Preferences opens. The record is the Palm's byte for byte. A write puts
 * the new record in as record 1, then record 0, then drops record 1, so a
 * cut leaves a whole one; a read takes record 1 when it's there whole.
 *
 * Once nothing is pending, plain records where sealed ones belong are
 * refused: an account without its secrets sealed reads as having no
 * password or key, and with Encrypt the cache on the cache treats plain
 * records as missing (pm_lock_stores.strict).
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "plat_ce.h"
#include "pm_cache.h"
#include "pm_err.h"
#include "pm_plat.h"

#define STORE       "pMail Lock"
#define OLD_SEALED  (32 + PM_LOCK_OVERHEAD)
#define REC_FLAGS   PM_LOCK_REC_LEN          /* a byte of F_ flags */
#define REC_IDLE    (PM_LOCK_REC_LEN + 1)    /* minutes idle before it locks, 0 for never */
#define REC_OLD     (PM_LOCK_REC_LEN + 2)    /* the old key sealed, with F_CHANGE */
#define REC_MAX     (REC_OLD + OLD_SEALED + PM_LOCK_MAC_LEN)
#define F_CHANGE    1      /* a change is finishing, the old key follows */
#define F_CACHE     2      /* Encrypt the cache */
#define F_CONVERT   4      /* the caches may not all be as F_CACHE says yet */
#define F_SECRETS   8      /* the accounts and tickets may not all be sealed (or plain) yet */

/* Encrypt the cache when a passphrase is first set, as on the Palm. */
#define LOCK_CACHE_DEFAULT 1
#define PASS_MAX    100
#define SHORT_PASS  12
#define NOT_SEALED  "Not all passwords and pairing keys could be sealed, storage may be full. " \
	"pMail tries again at the next unlock."
/* The clock ran this many seconds past the tick count between two checks: the device slept. */
#define SLEEP_S     60
/* PBKDF2 for a new passphrase: an unlock takes about 2 s on the SH3 in Frond (the Dana about 1.5 s). */
#define LOCK_ITER   3000UL

enum { M_LOCK, M_SET, M_CHANGE, M_REMOVE };
enum { R_NONE, R_DONE, R_CANCEL, R_QUIT, R_AGAIN };
enum { ID_PASS1 = 200, ID_L1 = 300, ID_NOTE = 400, ID_QUIT = 500, ID_AGAIN };

#define ROW_Y(r)  (8 + (r) * 26)
#define ROW_H     20
#define LX        8
#define EX        128
#define EW        272
#define DLG_CW    (EX + EW + 10)

static int have;          /* a lock record exists */
static int rec_ok;        /* and it could be read */
static int unlocked, due, wiping, have_old, slept;
static int sealing = 1;   /* off while Remove writes the secrets back plain */
static unsigned char rec[PM_LOCK_REC_LEN];   /* the lock record's first part, as stored */
static pm_lock_key key, old;
static unsigned char flags;   /* F_CACHE, F_CONVERT and F_SECRETS as stored */
static unsigned char idle_min;
static DWORD last_input, tick_was;
static unsigned long wall_was;
static char conv_note[80];    /* the last conversion, for the log */
static const char *mac_note;  /* what the unlock found of the record's MAC */

/* The dialog being shown. */
typedef struct {
	int mode, nfld;
	int msg;      /* the note row has a message, not the usual note */
} lock_ui;

static lock_ui *ui;

static void stores_update(void);

static const char *const titles[] = { "pMail", "Set passphrase", "Change passphrase",
	"Remove passphrase" };

/* ---- the lock store ---- */

/* A whole record's length. */
static int
rec_whole(unsigned long n)
{
	return n == REC_OLD + PM_LOCK_MAC_LEN || n == REC_OLD + OLD_SEALED + PM_LOCK_MAC_LEN;
}

/* The record into buf (REC_MAX bytes); its length, 0 if there's none. */
static unsigned long
db_read(unsigned char *buf)
{
	unsigned long n = 0;
	long h, count;
	int at = 0;

	if (!pm_ce_store_exists(STORE)) {
		return 0;
	}
	h = pm_plat_store_open(STORE);
	if (h < 0) {
		return 0;
	}
	count = pm_plat_store_count(h);
	if (count > 1 && pm_plat_store_get(h, 1, NULL, 0, &n) == PM_OK && rec_whole(n)) {
		at = 1;
	}
	n = 0;
	if (count < 1 || pm_plat_store_get(h, (unsigned long)at, buf, REC_MAX, &n) != PM_OK) {
		n = 0;
	}
	pm_plat_store_close(h);
	return n > REC_MAX ? REC_MAX : n;
}

/* A lock store with no record, as a set cut short can leave. */
static int
db_empty(void)
{
	long h, n;

	if (!pm_ce_store_exists(STORE)) {
		return 0;
	}
	h = pm_plat_store_open(STORE);
	if (h < 0) {
		return 0;
	}
	n = pm_plat_store_count(h);
	pm_plat_store_close(h);
	return n == 0;
}

/*
 * Writes the lock record, with the old key sealed under the new one when
 * with_old, and the MAC under the key. Only while unlocked: without the
 * key there's no MAC.
 */
static int
db_write(int with_old)
{
	unsigned char buf[REC_MAX];
	unsigned long len, n;
	long h, count;
	int err;

	if (!pm_lock_key_ok(&key)) {
		return PM_ERR_LOCKED;
	}
	memcpy(buf, rec, PM_LOCK_REC_LEN);
	buf[REC_FLAGS] = (unsigned char)((flags & ~F_CHANGE) | (with_old ? F_CHANGE : 0));
	buf[REC_IDLE] = idle_min;
	len = REC_OLD;
	if (with_old) {
		if (pm_eng_seal(&key, PM_LOCK_KIND_KEY, 0, old.key, 32, buf + len) != PM_OK) {
			memset(buf, 0, sizeof buf);
			return PM_ERR_RANDOM;
		}
		len += OLD_SEALED;
	}
	pm_eng_mac(&key, buf, len, buf + len);
	len += PM_LOCK_MAC_LEN;
	h = pm_plat_store_open(STORE);
	err = h < 0 ? (int)h : PM_OK;
	if (h >= 0) {
		/* The record db_read takes is never the one written first, so a failed write leaves it. */
		count = pm_plat_store_count(h);
		if (count < 1) {
			err = pm_plat_store_put(h, 0, buf, len, NULL, 0);
		} else if (count > 1 && pm_plat_store_get(h, 1, NULL, 0, &n) == PM_OK && rec_whole(n)) {
			err = pm_plat_store_put(h, 0, buf, len, NULL, 0);
			if (err == PM_OK) {
				pm_plat_store_cut(h, 1);
			}
		} else {
			err = pm_plat_store_put(h, 1, buf, len, NULL, 0);
			if (err == PM_OK && pm_plat_store_put(h, 0, buf, len, NULL, 0) == PM_OK) {
				pm_plat_store_cut(h, 1);
			}
		}
		pm_plat_store_close(h);
	}
	memset(buf, 0, sizeof buf);
	return err;
}

static void
db_delete(void)
{
	pm_ce_store_delete(STORE);
}

/* ---- keys and state ---- */

const pm_lock_key *
lock_key(void)
{
	return have && unlocked && sealing ? &key : NULL;
}

const pm_lock_key *
lock_open_key(int n)
{
	if (n == 0) {
		return have && unlocked ? &key : NULL;
	}
	return have_old ? &old : NULL;
}

int
lock_blocked(void)
{
	return have && !unlocked && !wiping;
}

int
lock_on(void)
{
	return have;
}

int
lock_plain_ok(void)
{
	return !have || !sealing || wiping || (flags & F_SECRETS) != 0;
}

int
lock_due(void)
{
	return due;
}

static void
wipe_keys(void)
{
	pm_lock_key_wipe(&key);
	pm_lock_key_wipe(&old);
	have_old = 0;
	unlocked = 0;
	stores_update();
}

static unsigned long
rec_iter(void)
{
	return ((unsigned long)rec[17] << 24) | ((unsigned long)rec[18] << 16)
		| ((unsigned long)rec[19] << 8) | rec[20];
}

void
lock_init(void)
{
	unsigned char buf[REC_MAX];
	unsigned long n, iter;
	char s[60];

	if (db_empty()) {
		db_delete();
	}
	n = db_read(buf);
	have = pm_ce_store_exists(STORE);
	rec_ok = n >= PM_LOCK_REC_LEN && buf[0] == PM_LOCK_VERSION;
	memcpy(rec, buf, PM_LOCK_REC_LEN);
	if (rec_ok) {
		iter = rec_iter();
		rec_ok = iter != 0 && iter <= PM_LOCK_ITER_MAX;
	}
	if (n >= REC_OLD) {
		flags = (unsigned char)(buf[REC_FLAGS] & (F_CACHE | F_CONVERT | F_SECRETS));
		idle_min = buf[REC_IDLE];
	}
	memset(buf, 0, sizeof buf);
	due = have;
	last_input = GetTickCount();
	stores_update();
	if (have) {
		sprintf(s, "Lock: %lu bytes, %s", n, rec_ok ? "readable" : "can't be read");
		applog(s);
	}
}

void
lock_stop(void)
{
	wipe_keys();
	pm_eng_stores(NULL, NULL, NULL, NULL, 0);
}

void
lock_log(void)
{
	if (mac_note != NULL) {
		applog(mac_note);
		mac_note = NULL;
	}
	if (conv_note[0] != 0) {
		applog(conv_note);
		conv_note[0] = 0;
	}
}

/* ---- sealing everything again ---- */

/* True while the caches are to be sealed: Encrypt the cache is on. */
static int
cache_sealing(void)
{
	return have && sealing && (flags & F_CACHE);
}

/*
 * Points the engine's stores at the keys: secrets sealed with lock_key(),
 * the cache with the key while Encrypt the cache is on, and plain cache
 * records refused once the caches are all sealed.
 */
static void
stores_update(void)
{
	pm_eng_stores(lock_key(), cache_sealing() ? &key : NULL, have ? &key : NULL,
		have_old ? &old : NULL, cache_sealing() && (flags & F_CONVERT) == 0);
}

/* Deletes a cache that can't be unsealed, with its label list. */
static void
cache_drop(const char *address)
{
	char cache[40], labels[40];

	acct_store_names(address, cache, labels);
	pm_ce_store_delete(cache);
	pm_ce_store_delete(labels);
}

/*
 * Brings each account's cache and label list to what pm_lock_stores says
 * (sealed with the key, or plain), in the progress dialog. One that can't
 * be unsealed is deleted. 0 if they aren't all done: no memory, the key
 * went, or storage full while sealing. Not while mail has a cache open.
 */
static int
convert_caches(void)
{
	ce_acct *a;
	unsigned char *buf;
	char cache[40], labels[40], s[80];
	int i, n, err, ok, seal;
	DWORD t0;

	if (mail_cache_open()) {
		return 0;
	}
	seal = cache_sealing();
	a = (ce_acct *)LocalAlloc(LMEM_FIXED, sizeof *a);
	buf = (unsigned char *)LocalAlloc(LMEM_FIXED, PM_CACHE_CONV_BUF);
	ok = a != NULL && buf != NULL;
	n = ok ? acct_count() : 0;
	prog_stage(seal ? "Sealing the cache" : "Unsealing the cache");
	t0 = GetTickCount();
	for (i = 0; i < n && ok; i++) {
		if (acct_load(i, a) != PM_OK) {
			continue;
		}
		acct_store_names(a->address, cache, labels);
		err = pm_eng_convert(pm_ce_store_exists(cache) ? cache : "", labels, (unsigned long)a->cache_kb * 1024UL,
			(unsigned long)a->body_kb * 1024UL, buf, pm_lock_key_ok(&key) && pm_ce_store_exists(labels));
		if (err == PM_OK && !pm_lock_key_ok(&key)) {
			err = PM_ERR_LOCKED;
		}
		if (err != PM_OK) {
			sprintf(s, "Cache %s: %s (%d)", seal ? "sealing" : "unsealing", pm_err_text(err), err);
			applog(s);
			if (err == PM_ERR_LOCKED || seal) {
				ok = 0;
			} else {
				cache_drop(a->address);
			}
		}
		acct_wipe(a);
	}
	sprintf(conv_note, "Cache %s in %lu ms%s", seal ? "sealed" : "unsealed",
		(unsigned long)(GetTickCount() - t0), ok ? "" : ", not all");
	lock_log();
	if (a != NULL) {
		LocalFree(a);
	}
	if (buf != NULL) {
		memset(buf, 0, PM_CACHE_CONV_BUF);
		LocalFree(buf);
	}
	return ok;
}

/*
 * After a set, change or unlock, with secrets_ok saying reseal_all got
 * through: converts the caches if they're due, then drops F_SECRETS,
 * F_CONVERT and the old key from the record once nothing needs them.
 */
static void
settle(int secrets_ok)
{
	unsigned char was = flags;

	stores_update();
	if (((flags & F_CONVERT) || (have_old && (flags & F_CACHE))) && convert_caches()) {
		flags &= (unsigned char)~F_CONVERT;
	}
	if (secrets_ok) {
		flags &= (unsigned char)~F_SECRETS;
	}
	if (secrets_ok && (flags & F_CONVERT) == 0 && have_old) {
		if (db_write(0) == PM_OK) {
			pm_lock_key_wipe(&old);
			have_old = 0;
		}
	} else if (flags != was) {
		db_write(have_old);
	}
	stores_update();
	if (!secrets_ok) {
		applog("Secrets not all sealed");
		prog_fail(NOT_SEALED);
	}
}

/*
 * Rewrites each account whose secrets aren't stored as lock_key() says
 * (sealed with the key, or plain), and each paired account's tickets, read
 * with tfrom (NULL: plain only) and written as lock_key() says. 0 if any
 * couldn't be written.
 */
static int
reseal_all(const pm_lock_key *tfrom)
{
	ce_acct *a;
	char store[40];
	int i, n, want, ok = 1;

	a = (ce_acct *)LocalAlloc(LMEM_FIXED, sizeof *a);
	if (a == NULL) {
		return 0;
	}
	want = lock_key() != NULL ? ACCT_KEYED : ACCT_PLAIN;
	stores_update();
	n = acct_count();
	for (i = 0; i < n; i++) {
		if (acct_load(i, a) != PM_OK || a->stored == ACCT_UNREAD) {
			continue;
		}
		if (a->stored != want && acct_save(i, a) != PM_OK) {
			ok = 0;
		}
		if (acct_paired(a)) {
			acct_tickets_name(a->address, store);
			if (pm_eng_reseal(a->pair_id, a->pair_key, store, tfrom) != PM_OK) {
				ok = 0;
			}
		}
		acct_wipe(a);
	}
	LocalFree(a);
	return ok;
}

/* Seals what an earlier set or change left undone, if anything. 0 if it still isn't all done. */
static int
secrets_due(void)
{
	if ((flags & F_SECRETS) == 0 && !have_old) {
		return 1;
	}
	prog_stage("Sealing the passwords");
	return reseal_all(have_old ? &old : &key);
}

/* True if an account's cache has a sealed meta record (its record 0). */
static int
sealed_cache(void)
{
	ce_acct *a;
	unsigned char b[64];
	char cache[40], labels[40];
	unsigned long len;
	long h;
	int i, n, found = 0;

	a = (ce_acct *)LocalAlloc(LMEM_FIXED, sizeof *a);
	if (a == NULL) {
		return 1;
	}
	n = acct_count();
	for (i = 0; i < n && !found; i++) {
		if (acct_load(i, a) != PM_OK) {
			continue;
		}
		acct_store_names(a->address, cache, labels);
		acct_wipe(a);
		if (!pm_ce_store_exists(cache)) {
			continue;
		}
		h = pm_plat_store_open(cache);
		if (h < 0) {
			continue;
		}
		if (pm_plat_store_count(h) > 0 && pm_plat_store_get(h, 0, b, sizeof b, &len) == PM_OK) {
			found = pm_lock_rec_sealed(b, len);
		}
		pm_plat_store_close(h);
	}
	LocalFree(a);
	return found;
}

/*
 * Just unlocked: checks the record's MAC, finishes a change cut short (the
 * old key is in the record) and seals anything left plain by a set cut
 * short. A record whose MAC doesn't check gets the strictest settings: no
 * change or conversion pending, and the cache sealed if any cache is. It's
 * written again with a MAC.
 */
static void
finish(void)
{
	unsigned char buf[REC_MAX];
	unsigned long n, len, body;
	int bad;

	len = db_read(buf);
	body = len >= PM_LOCK_MAC_LEN ? len - PM_LOCK_MAC_LEN : 0;
	bad = !rec_whole(len) || !pm_eng_mac_ok(&key, buf, body, buf + body);
	if (bad) {
		flags = (unsigned char)(flags & F_CACHE);
		if (sealed_cache()) {
			flags |= F_CACHE;
		}
		mac_note = "Lock settings didn't check, kept strict";
	} else {
		flags = (unsigned char)(buf[REC_FLAGS] & (F_CACHE | F_CONVERT | F_SECRETS));
		idle_min = buf[REC_IDLE];
		if (body == REC_OLD + OLD_SEALED && (buf[REC_FLAGS] & F_CHANGE)
			&& pm_eng_unseal(&key, PM_LOCK_KIND_KEY, 0, buf + REC_OLD, OLD_SEALED, old.key, &n) == PM_OK)
		{
			have_old = 1;
		}
	}
	memset(buf, 0, sizeof buf);
	if (bad) {
		db_write(have_old);
	}
	last_input = GetTickCount();
	prog_stage("Sealing the passwords");
	settle(reseal_all(have_old ? &old : &key));
}

/* ---- the dialogs ---- */

static HWND
make(HWND d, const WCHAR *cls, const char *text, DWORD style, int id, int x, int y, int w, int h)
{
	WCHAR t[120];
	HWND c;

	app_wide(t, 120, text, -1);
	c = CreateWindowExW(0, cls, t, WS_CHILD | WS_VISIBLE | style, x, y, w, h, d, (HMENU)id, app_inst, NULL);
	if (c != NULL) {
		SendMessageW(c, WM_SETFONT, (WPARAM)app_ui, 0);
	}
	return c;
}

static const char *
label(int i)
{
	switch (ui->mode) {
	case M_CHANGE:
		return i == 0 ? "Old passphrase" : i == 1 ? "New passphrase" : "Again";
	case M_SET:
		return i == 0 ? "Passphrase" : "Again";
	default:
		return "Passphrase";
	}
}

/* The note row under the fields: a message in bold, or the usual note (s NULL). */
static void
say_note(HWND d, const char *s)
{
	HWND n = GetDlgItem(d, ID_NOTE);

	ui->msg = s != NULL;
	if (s == NULL) {
		s = ui->mode == M_SET || ui->mode == M_CHANGE ? "Use 4 or more words" : "";
	}
	SendMessageW(n, WM_SETFONT, (WPARAM)(ui->msg && app_bold != NULL ? app_bold : app_ui), 0);
	{
		WCHAR w[120];

		app_wide(w, 120, s, -1);
		SetWindowTextW(n, w);
	}
}

static void
focus(HWND d, int i)
{
	HWND e = GetDlgItem(d, ID_PASS1 + i);

	SetFocus(e);
	SendMessageW(e, EM_SETSEL, 0, -1);
}

/* What's typed in field i as Latin-1 (others as '?'), the wide copy wiped. */
static void
take(HWND d, int i, char *out)
{
	WCHAR w[PASS_MAX + 2];

	w[0] = 0;
	GetWindowTextW(GetDlgItem(d, ID_PASS1 + i), w, PASS_MAX + 1);
	app_narrow(out, PASS_MAX + 1, w);
	memset(w, 0, sizeof w);
}

/* A field's text goes; the focus goes there. */
static void
clear_field(HWND d, int i)
{
	SetWindowTextW(GetDlgItem(d, ID_PASS1 + i), L"");
	focus(d, i);
}

static void
init(HWND d)
{
	RECT wr, cr;
	WCHAR t[40];
	int i, ch, cw, w, h;

	app_wide(t, 40, titles[ui->mode], -1);
	SetWindowTextW(d, t);
	for (i = 0; i < ui->nfld; i++) {
		make(d, L"STATIC", label(i), SS_LEFT, ID_L1 + i, LX, ROW_Y(i) + 3, EX - LX - 4, 16);
		SendMessageW(make(d, L"EDIT", "", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD,
			ID_PASS1 + i, EX, ROW_Y(i), EW, ROW_H), EM_LIMITTEXT, PASS_MAX, 0);
	}
	make(d, L"STATIC", "", SS_LEFT | SS_NOPREFIX, ID_NOTE, EX, ROW_Y(ui->nfld) + 1, EW, 16);
	ch = ROW_Y(ui->nfld) + 20;
	if (ui->mode == M_LOCK) {
		make(d, L"BUTTON", "Quit", WS_TABSTOP | BS_PUSHBUTTON, ID_QUIT, EX, ch, 92, 22);
		make(d, L"BUTTON", "Start again", WS_TABSTOP | BS_PUSHBUTTON, ID_AGAIN, EX + 98, ch, 92, 22);
		ch += 28;
	}
	say_note(d, NULL);
	/* Sized to the controls: the frame and caption are what the window has over its client area. */
	MoveWindow(d, 0, 0, 300, 200, FALSE);
	GetWindowRect(d, &wr);
	GetClientRect(d, &cr);
	cw = DLG_CW;
	w = cw + (wr.right - wr.left) - cr.right;
	h = ch + (wr.bottom - wr.top) - cr.bottom;
	MoveWindow(d, app_area.left + (app_area.right - app_area.left - w) / 2,
		app_area.top + (app_area.bottom - app_area.top - h) / 2, w, h, FALSE);
#ifdef PM_CE_WM
	wm_dialog(d, NULL);
	wm_flow(d);
#endif
	focus(d, 0);
}

/* Checks the passphrase in the progress dialog, logging how long it took. */
static int
check(const char *pass, pm_lock_key *k)
{
	char s[100];
	DWORD t0;
	int err;

	prog_stage("Checking the passphrase");
	t0 = GetTickCount();
	err = pm_eng_unlock(rec, pass, strlen(pass), k);
	sprintf(s, "Passphrase checked in %lu ms, %lu iterations: %s", (unsigned long)(GetTickCount() - t0),
		rec_iter(), err == PM_OK ? "right" : pm_err_text(err));
	applog(s);
	return err;
}

/* The unlock dialog's OK. */
static void
do_unlock(HWND d)
{
	char pass[PASS_MAX + 1];
	int err;

	if (!rec_ok) {
		say_note(d, "The lock can't be read, use Start again");
		return;
	}
	take(d, 0, pass);
	if (pass[0] == 0) {
		return;
	}
	prog_begin("Passphrase");
	err = check(pass, &key);
	memset(pass, 0, sizeof pass);
	if (err == PM_OK) {
		unlocked = 1;
		due = 0;
		slept = 0;
		finish();
	}
	prog_end();
	clear_field(d, 0);
	if (err == PM_OK) {
		EndDialog(d, R_DONE);
	} else if (err != PM_ERR_CANCEL) {
		say_note(d, pm_err_text(err));
	}
}

/* A Yes or No question in a message box. */
static int
confirm(HWND d, const char *title, const char *text)
{
	WCHAR t[40], w[300];

	app_wide(t, 40, title, -1);
	app_wide(w, 300, text, -1);
	return MessageBoxW(d, w, t, MB_YESNO | MB_ICONQUESTION) == IDYES;
}

/*
 * Start again: the passwords, pairing keys, tickets, cached mail, queues,
 * label lists, drafts and the log go; the account addresses and settings
 * and the pairing identity stay.
 */
static void
do_start_again(HWND d)
{
	ce_acct *a;
	int i, n;

	if (!confirm(d, "Start again",
		"Delete the passwords, pairing keys, cached mail and drafts on this device? "
		"The account addresses and settings stay, and each account needs its password again."))
	{
		return;
	}
	a = (ce_acct *)LocalAlloc(LMEM_FIXED, sizeof *a);
	if (a == NULL) {
		say_note(d, "Not enough memory");
		return;
	}
	wiping = 1;
	/* An open message goes unsaved, as the drafts do. */
	compose_drop();
	/* Mail's cache is closed so it can go; mail opens again after. */
	mail_hold();
	n = acct_count();
	for (i = 0; i < n; i++) {
		if (acct_load(i, a) == PM_OK) {
			a->password[0] = 0;
			memset(a->pair_key, 0, sizeof a->pair_key);
			acct_save(i, a);
			acct_cache_delete(a->address);
		}
		acct_wipe(a);
	}
	LocalFree(a);
	applog_open();
	applog("Started again");
	db_delete();
	have = 0;
	flags = 0;
	idle_min = 0;
	wiping = 0;
	wipe_keys();
	due = 0;
	EndDialog(d, R_AGAIN);
}

/* Checks the new passphrase as typed in fields i and i + 1 (pass holds all three). */
static int
new_ok(HWND d, int i, char pass[3][PASS_MAX + 1])
{
	if (pass[i][0] == 0) {
		say_note(d, "Enter a passphrase");
		focus(d, i);
		return 0;
	}
	if (strcmp(pass[i], pass[i + 1]) != 0) {
		clear_field(d, i + 1);
		say_note(d, "The two don't match, type it again");
		return 0;
	}
	if (strlen(pass[i]) < SHORT_PASS
		&& !confirm(d, "Short passphrase", "Short passphrases are easy to guess. Use it anyway?"))
	{
		focus(d, i);
		return 0;
	}
	return 1;
}

/* Set and Change: a new lock record and key, then everything sealed with it. */
static void
do_set(HWND d)
{
	char pass[3][PASS_MAX + 1];
	unsigned char nrec[PM_LOCK_REC_LEN], prev[PM_LOCK_REC_LEN];
	pm_lock_key k0, k1;
	int np, i, err;

	memset(&k0, 0, sizeof k0);
	memset(&k1, 0, sizeof k1);
	for (i = 0; i < ui->nfld; i++) {
		take(d, i, pass[i]);
	}
	np = ui->mode == M_CHANGE ? 1 : 0;
	err = PM_OK;
	if (ui->mode == M_CHANGE && pass[0][0] == 0) {
		say_note(d, "Enter the old passphrase");
		focus(d, 0);
		goto done;
	}
	if (!new_ok(d, np, pass)) {
		goto done;
	}
	if (!pm_eng_rand()) {
		say_note(d, pm_err_text(PM_ERR_RANDOM));
		goto done;
	}
	prog_begin("Passphrase");
	if (ui->mode == M_CHANGE && have_old) {
		/* The old key of a change cut short would be lost: that change is finished first. */
		settle(secrets_due());
		if (have_old) {
			prog_end();
			say_note(d, "Last change not finished, storage may be full");
			goto done;
		}
	}
	if (ui->mode == M_CHANGE) {
		err = check(pass[0], &k0);
		if (err != PM_OK) {
			prog_end();
			if (err != PM_ERR_CANCEL) {
				clear_field(d, 0);
				say_note(d, pm_err_text(err));
			}
			goto done;
		}
	}
	prog_stage("Setting the passphrase");
	err = pm_eng_create(nrec, LOCK_ITER, pass[np], strlen(pass[np]), &k1);
	if (err != PM_OK) {
		prog_end();
		if (err != PM_ERR_CANCEL) {
			say_note(d, pm_err_text(err));
		}
		goto done;
	}
	memcpy(prev, rec, sizeof rec);
	memcpy(rec, nrec, sizeof rec);
	if (ui->mode == M_CHANGE) {
		/* The old key goes in the record first, so a cut can still finish. */
		old = k0;
		have_old = 1;
	}
	key = k1;
	if (!have) {
		/* Everything is plain until reseal_all and the conversion are done. */
		flags = (unsigned char)((LOCK_CACHE_DEFAULT ? F_CACHE : 0) | F_SECRETS);
		idle_min = 0;
	}
	if (flags & F_CACHE) {
		flags |= F_CONVERT;
	}
	if (db_write(have_old) != PM_OK) {
		if (!have) {
			flags = 0;
		}
		memcpy(rec, prev, sizeof rec);
		if (have_old) {
			key = old;
			pm_lock_key_wipe(&old);
			have_old = 0;
		} else {
			pm_lock_key_wipe(&key);
		}
		prog_end();
		say_note(d, "The passphrase can't be saved, storage may be full");
		goto done;
	}
	if (!have) {
		/* The lines so far may have subjects and addresses: the log starts again. */
		applog_open();
	}
	applog(ui->mode == M_CHANGE ? "Passphrase changed" : "Passphrase set");
	have = 1;
	rec_ok = 1;
	unlocked = 1;
	sealing = 1;
	prog_stage("Sealing the passwords");
	settle(reseal_all(have_old ? &old : NULL));
	prog_end();
	ui->msg = 0;
	for (i = 0; i < ui->nfld; i++) {
		SetWindowTextW(GetDlgItem(d, ID_PASS1 + i), L"");
	}
	EndDialog(d, R_DONE);
done:
	memset(pass, 0, sizeof pass);
	pm_lock_key_wipe(&k0);
	pm_lock_key_wipe(&k1);
}

/*
 * Remove: the caches are unsealed, then the secrets, then the lock record
 * goes. F_CONVERT and F_SECRETS are written first, so one cut short at any
 * point is sealed again at the next unlock. Secrets that can't all be
 * unsealed are sealed again at once.
 */
static void
do_remove(HWND d)
{
	char pass[PASS_MAX + 1];
	pm_lock_key k0;
	unsigned char was;
	int err;

	take(d, 0, pass);
	if (pass[0] == 0) {
		return;
	}
	prog_begin("Passphrase");
	err = check(pass, &k0);
	memset(pass, 0, sizeof pass);
	pm_lock_key_wipe(&k0);
	was = flags;
	if (err == PM_OK) {
		flags |= F_CONVERT | F_SECRETS;
		if (db_write(have_old) != PM_OK) {
			flags = was;
			err = PM_ERR_STORE;
		}
	}
	if (err == PM_OK) {
		sealing = 0;
		stores_update();
		if (!convert_caches()) {
			err = PM_ERR_STORE;
		} else {
			prog_stage("Unsealing the passwords");
			if (reseal_all(&key)) {
				db_delete();
				have = 0;
				flags = 0;
				idle_min = 0;
				applog("Passphrase removed");
			} else {
				err = PM_ERR_STORE;
			}
		}
		sealing = 1;
		if (!have) {
			wipe_keys();
		} else if (pm_lock_key_ok(&key)) {
			/* Not removed: whatever went plain is sealed again now. */
			applog("Remove not finished, sealing again");
			prog_stage("Sealing the passwords");
			settle(reseal_all(have_old ? &old : &key));
		}
		stores_update();
	}
	prog_end();
	if (err == PM_OK) {
		SetWindowTextW(GetDlgItem(d, ID_PASS1), L"");
		EndDialog(d, R_DONE);
	} else if (err != PM_ERR_CANCEL) {
		clear_field(d, 0);
		say_note(d, pm_err_text(err));
	}
}

static BOOL CALLBACK
lock_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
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
		if (HIWORD(wp) == EN_SETFOCUS) {
			wm_scroll_to(d, (HWND)lp);
		}
#endif
		switch (LOWORD(wp)) {
		case IDOK:
			switch (ui->mode) {
			case M_LOCK: do_unlock(d); break;
			case M_REMOVE: do_remove(d); break;
			default: do_set(d); break;
			}
			return TRUE;
		case IDCANCEL:
			/* The unlock dialog has no way back but the passphrase, Quit or Start again. */
			if (ui->mode != M_LOCK) {
				EndDialog(d, R_CANCEL);
			}
			return TRUE;
		case ID_QUIT:
			EndDialog(d, R_QUIT);
			return TRUE;
		case ID_AGAIN:
			do_start_again(d);
			return TRUE;
		default:
			if (HIWORD(wp) == EN_CHANGE && ui->msg) {
				say_note(d, NULL);
			}
			break;
		}
		break;
	}
	return FALSE;
}

/* The dialog for mode over owner in its own loop. */
static int
run(HWND owner, int mode, int nfld)
{
	/* A DLGTEMPLATE with no controls, no menu, class or title (set in init); DWORD aligned. */
	DWORD tmpl[8];
	DLGTEMPLATE *t = (DLGTEMPLATE *)tmpl;
	int r;

	ui = (lock_ui *)LocalAlloc(LPTR, sizeof *ui);
	if (ui == NULL) {
		return R_CANCEL;
	}
	ui->mode = mode;
	ui->nfld = nfld;
	memset(tmpl, 0, sizeof tmpl);
	/* The unlock dialog has no X: Quit is a button. */
	t->style = WS_POPUP | WS_VISIBLE | WS_CAPTION | DS_MODALFRAME | (mode == M_LOCK ? 0 : WS_SYSMENU);
#ifndef PM_CE_WM
	t->dwExtendedStyle = WS_EX_CAPTIONOKBTN;
#endif
	t->cx = 150;
	t->cy = 100;
	r = DialogBoxIndirectParamW(app_inst, t, owner, lock_proc, 0);
	LocalFree(ui);
	ui = NULL;
	lock_input();
	return r;
}

int
lock_run(HWND owner)
{
	int r;

	applog("Showing the lock");
	r = run(owner, M_LOCK, 1);
	if (r == R_DONE) {
		applog("Unlocked");
		lock_log();
		return LOCK_OK;
	}
	if (r == R_AGAIN) {
		return LOCK_AGAIN;
	}
	applog("Quit from the lock");
	return LOCK_QUIT;
}

void
lock_now(void)
{
	slept = 0;
	if (!have) {
		return;
	}
	if (!due) {
		wipe_keys();
		due = 1;
	}
}

int
lock_pass_run(HWND owner, int remove)
{
	int mode;

	if (remove && !have) {
		return 0;
	}
	mode = remove ? M_REMOVE : have ? M_CHANGE : M_SET;
	return run(owner, mode, mode == M_CHANGE ? 3 : mode == M_SET ? 2 : 1) == R_DONE;
}

int
lock_cache_on(void)
{
	return have && (flags & F_CACHE) != 0;
}

int
lock_cache_set(int on)
{
	unsigned char was;
	int ok;

	if (!have || !unlocked) {
		return 0;
	}
	was = flags;
	flags = (unsigned char)((flags & ~F_CACHE) | (on ? F_CACHE : 0) | F_CONVERT);
	if (db_write(have_old) != PM_OK) {
		flags = was;
		return 0;
	}
	applog(on ? "Encrypt the cache on" : "Encrypt the cache off");
	prog_begin("Cache");
	settle(secrets_due());
	ok = (flags & F_CONVERT) == 0;
	prog_end();
	return ok;
}

int
lock_convert_pending(void)
{
	return have && unlocked && (flags & F_CONVERT) != 0;
}

void
lock_cache_finish(void)
{
	if (lock_convert_pending()) {
		prog_begin("Cache");
		settle(secrets_due());
		prog_end();
	}
}

unsigned
lock_idle(void)
{
	return have ? idle_min : 0;
}

void
lock_idle_set(unsigned min)
{
	unsigned char was;
	char s[40];

	if (!have || !unlocked || min == idle_min) {
		return;
	}
	was = idle_min;
	idle_min = (unsigned char)min;
	if (db_write(have_old) != PM_OK) {
		idle_min = was;
	}
	sprintf(s, "Lock after %u min", (unsigned)idle_min);
	applog(s);
	last_input = GetTickCount();
}

void
lock_input(void)
{
	last_input = GetTickCount();
}

int
lock_check(void)
{
	DWORD t = GetTickCount();
	unsigned long wall = pm_plat_time(), ms;

	/* GetTickCount stops while CE is off and the clock doesn't: a jump between two checks is a sleep. */
	if (tick_was != 0 && wall > wall_was && wall - wall_was > (t - tick_was) / 1000 + SLEEP_S
		&& have && !due && unlocked)
	{
		slept = 1;
	}
	tick_was = t;
	wall_was = wall;
	if (!have || due || !unlocked) {
		return 0;
	}
	if (slept) {
		return LOCK_SLEPT;
	}
	ms = (unsigned long)idle_min * (prefs_fast() ? 1000UL : 60000UL);
	if (idle_min != 0 && (unsigned long)(t - last_input) >= ms) {
		return LOCK_IDLE;
	}
	return 0;
}
