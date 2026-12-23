/* The app lock, see lock.h. */
#include <PalmOS.h>
#include "pMailRsc.h"
#include "layout.h"
#include "plat_palm.h"
#include "lock.h"
#include "account.h"
#include "compose.h"
#include "applog.h"
#include "mailview.h"
#include "setup.h"
#include "progress.h"
#include "px.h"
#include "pm_cache.h"
#include "pm_err.h"
#include "pm_folders.h"
#include "pm_pair.h"
#include "pm_plat.h"

#define OLD_SEALED  (32 + PM_LOCK_OVERHEAD)
#define REC_FLAGS   PM_LOCK_REC_LEN          /* a byte of F_ flags */
#define REC_IDLE    (PM_LOCK_REC_LEN + 1)    /* minutes idle before it locks, 0 for never */
#define REC_OLD     (PM_LOCK_REC_LEN + 2)    /* the old key sealed, with F_CHANGE */
#define REC_MAX     (REC_OLD + OLD_SEALED + PM_LOCK_MAC_LEN)
/* The MAC over all before it ends the record; records from before it are REC_OLD or REC_OLD + OLD_SEALED long. */
#define F_CHANGE    1      /* a change is finishing, the old key follows */
#define F_CACHE     2      /* Encrypt the cache */
#define F_CONVERT   4      /* the caches may not all be as F_CACHE says yet */
#define F_SECRETS   8      /* the accounts and tickets may not all be sealed (or plain) yet */

/* Encrypt the cache when a passphrase is first set. */
#define LOCK_CACHE_DEFAULT  true
#define PASS_MAX    100
#define SHORT_PASS  12
#define NOT_SEALED  "Not all passwords and pairing keys could be sealed, storage may be full. " \
	"pMail tries again at the next unlock."

#define ROW_TOP   20
#define ROW_H     14
#define LABEL_GAP 6      /* between a label and its field */

#define AS_VIRTUAL_KEY    0x2000
#define ICODE_DOWN_ARROW  0x0D
#define ICODE_UP_ARROW    0x4B
#define ICODE_RETURN      0x40
#define ICODE_ESC         0x48
#define ICODE_TAB         0x06
#define ICODE_BACKSPACE   0x03

enum { K_NONE, K_CHAR, K_NEXT, K_PREV, K_ENTER, K_ESC, K_BKSP };
enum { M_LOCK, M_SET, M_CHANGE, M_REMOVE };
enum { R_NONE, R_DONE, R_CANCEL, R_QUIT };

static Boolean have;       /* a lock record exists */
static Boolean rec_ok;     /* and it could be read */
static Boolean unlocked, due, quitting, wiping, have_old;
static Boolean sealing = true;   /* off while Remove writes the secrets back plain */
static Boolean registered;
static UInt8 rec[PM_LOCK_REC_LEN];   /* the lock record's first part, as stored */
static pm_lock_key key, old;
static Boolean rnd_ok;
static UInt32 heap_before, heap_form;   /* free heap before the lock form and with it open */
static Boolean heap_logged;
static Boolean restarting;   /* Start again with mail open: pMail closes and starts again */
static UInt8 flags;          /* F_CACHE, F_CONVERT and F_SECRETS as stored */
static UInt8 idle_min;
static UInt32 last_input;    /* ticks at the last key or pen event */
static char conv_note[96];   /* the last conversion, for the log once it's open */
static const char *mac_note; /* what the unlock found of the record's MAC, the same way */

/* The form being shown: typed passphrases (the fields show stars). */
typedef struct {
	char pass[3][PASS_MAX + 1];
	UInt8 mode, nfld, cur, result;
	const char *msg;    /* on the note row; NULL for the usual note */
} lock_ui;

static lock_ui *ui;

static void stores_update(void);

static const char *const titles[] = { "pMail", "Set passphrase", "Change passphrase",
	"Remove passphrase" };

/* The lock database */

static DmOpenRef
db_open(Boolean make)
{
	LocalID id;

	id = DmFindDatabase(0, LOCK_DB_NAME);
	if (id == 0 && make
		&& DmCreateDatabase(0, LOCK_DB_NAME, 'RMRF', LOCK_DB_TYPE, false) == errNone)
	{
		id = DmFindDatabase(0, LOCK_DB_NAME);
	}
	return id != 0 ? DmOpenDatabase(0, id, make ? dmModeReadWrite : dmModeReadOnly) : NULL;
}

/* Record 0 into buf (REC_MAX bytes); its length, 0 if there's none. */
static UInt16
db_read(UInt8 *buf)
{
	DmOpenRef db;
	MemHandle h;
	UInt32 n;

	db = db_open(false);
	if (db == NULL) {
		return 0;
	}
	n = 0;
	h = DmNumRecords(db) > 0 ? DmQueryRecord(db, 0) : NULL;
	if (h != NULL) {
		n = MemHandleSize(h);
		if (n > REC_MAX) {
			n = REC_MAX;
		}
		MemMove(buf, MemHandleLock(h), (Int32)n);
		MemHandleUnlock(h);
	}
	DmCloseDatabase(db);
	return (UInt16)n;
}

/* Zeros record i, then removes it. */
static void
db_drop(DmOpenRef db, UInt16 i)
{
	MemHandle h;

	h = DmGetRecord(db, i);
	if (h != NULL) {
		DmSet(MemHandleLock(h), 0, MemHandleSize(h), 0);
		MemHandleUnlock(h);
		DmReleaseRecord(db, i, true);
	}
	DmRemoveRecord(db, i);
}

/*
 * Writes the lock record, with the old key sealed under the new one when
 * with_old, and the MAC under the key. The new record goes in at 0 before
 * the last is removed, so a crash leaves one or the other. Only while
 * unlocked: without the key there's no MAC.
 */
static Err
db_write(Boolean with_old)
{
	UInt8 buf[REC_MAX];
	DmOpenRef db;
	MemHandle h;
	UInt16 len, at;
	Err err;

	if (!px_key_ok(&key)) {
		return dmErrReadOnly;
	}
	MemMove(buf, rec, PM_LOCK_REC_LEN);
	buf[REC_FLAGS] = (UInt8)((flags & ~F_CHANGE) | (with_old ? F_CHANGE : 0));
	buf[REC_IDLE] = idle_min;
	len = REC_OLD;
	if (with_old) {
		if (!lock_rnd() || px_seal(&key, PM_LOCK_KIND_KEY, 0, old.key, 32, buf + len) != PM_OK)
		{
			MemSet(buf, sizeof buf, 0);
			return dmErrMemError;
		}
		len += OLD_SEALED;
	}
	px_mac(&key, buf, len, buf + len);
	len += PM_LOCK_MAC_LEN;
	db = db_open(true);
	if (db == NULL) {
		err = DmGetLastErr();
		MemSet(buf, sizeof buf, 0);
		return err != errNone ? err : dmErrCantFind;
	}
	at = 0;
	h = DmNewRecord(db, &at, len);
	if (h == NULL) {
		err = DmGetLastErr();
		if (err == errNone) {
			err = memErrNotEnoughSpace;
		}
	} else {
		err = DmWrite(MemHandleLock(h), 0, buf, len);
		MemHandleUnlock(h);
		DmReleaseRecord(db, at, true);
		if (err != errNone) {
			DmRemoveRecord(db, at);
		} else {
			while (DmNumRecords(db) > 1) {
				db_drop(db, 1);
			}
		}
	}
	DmCloseDatabase(db);
	MemSet(buf, sizeof buf, 0);
	return err;
}

/* Deleted in one step: a lock database with no record counts as no lock. */
static void
db_delete(void)
{
	LocalID id;

	id = DmFindDatabase(0, LOCK_DB_NAME);
	if (id != 0) {
		DmDeleteDatabase(0, id);
	}
}

/* A lock database with no record, as a set cut short can leave. */
static Boolean
db_empty(void)
{
	DmOpenRef db;
	UInt16 n;

	db = db_open(false);
	if (db == NULL) {
		return false;
	}
	n = DmNumRecords(db);
	DmCloseDatabase(db);
	return n == 0;
}

/* Keys and state */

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

Boolean
lock_blocked(void)
{
	return have && !unlocked && !wiping;
}

Boolean
lock_on(void)
{
	return have;
}

Boolean
lock_plain_ok(void)
{
	return !have || !sealing || wiping || (flags & F_SECRETS) != 0;
}

Boolean
lock_due(void)
{
	return due && !quitting;
}

Boolean
lock_rnd(void)
{
	if (!rnd_ok) {
		rnd_ok = px_rand();
	}
	return rnd_ok;
}

static void
wipe_keys(void)
{
	px_key_wipe(&key);
	px_key_wipe(&old);
	have_old = false;
	unlocked = false;
	stores_update();
}

/* What's typed into the form, and its stars. */
static void
wipe_typed(void)
{
	FormPtr f;
	FieldPtr fp;
	UInt16 i, idx;

	if (ui == NULL) {
		return;
	}
	MemSet(ui->pass, sizeof ui->pass, 0);
	f = FrmGetActiveForm();
	for (i = 0; f != NULL && i < 3; i ++) {
		idx = px_obj_index(f, (UInt16)(FldPass1 + i));
		if (idx != frmInvalidObjectId) {
			fp = (FieldPtr)FrmGetObjectPtr(f, idx);
			FldDelete(fp, 0, FldGetTextLength(fp));
		}
	}
}

/* The screen goes blank before the Dana sleeps, so mail doesn't show on waking. */
static void
blank(void)
{
	WinHandle was;
	RectangleType r;
	FontID font;

	was = WinSetDrawWindow(WinGetDisplayWindow());
	r.topLeft.x = 0;
	r.topLeft.y = 0;
	WinGetDisplayExtent(&r.extent.x, &r.extent.y);
	WinEraseRectangle(&r, 0);
	font = FntSetFont(boldFont);
	WinDrawChars("pMail is locked", 15, 8, 2);
	FntSetFont(font);
	WinSetDrawWindow(was);
}

/* Locks now (the key and secrets in memory go); the form shows at the next event. */
static void
lock_now(Boolean sleeping)
{
	if (!have || quitting) {
		return;
	}
	if (!due) {
		wipe_keys();
		mail_forget();
		setup_forget();
		due = true;
	}
	if (ui != NULL && ui->mode != M_LOCK) {
		ui->result = R_CANCEL;
	}
	wipe_typed();
	if (sleeping) {
		blank();
	}
}

static Err
on_sleep(SysNotifyParamType *np)
{
	(void)np;
	mail_sleep();
	lock_now(true);
	return errNone;
}

/* In case the sleep wasn't announced. */
static Err
on_wake(SysNotifyParamType *np)
{
	(void)np;
	lock_now(false);
	return errNone;
}

void
lock_init(void)
{
	UInt8 buf[REC_MAX];
	UInt16 n, card;
	LocalID id;

	if (db_empty()) {
		db_delete();
	}
	n = db_read(buf);
	have = DmFindDatabase(0, LOCK_DB_NAME) != 0;
	rec_ok = n >= PM_LOCK_REC_LEN && buf[0] == PM_LOCK_VERSION;
	if (rec_ok) {
		/* The iteration count, big-endian at byte 17. */
		UInt32 iter = ((UInt32)buf[17] << 24) | ((UInt32)buf[18] << 16)
			| ((UInt32)buf[19] << 8) | (UInt32)buf[20];

		rec_ok = iter != 0 && iter <= PM_LOCK_ITER_MAX;
	}
	MemMove(rec, buf, PM_LOCK_REC_LEN);
	if (n >= REC_OLD) {
		flags = (UInt8)(buf[REC_FLAGS] & (F_CACHE | F_CONVERT | F_SECRETS));
		idle_min = buf[REC_IDLE];
	}
	MemSet(buf, sizeof buf, 0);
	due = have;
	last_input = TimGetTicks();
	stores_update();
	if (SysCurAppDatabase(&card, &id) == errNone) {
		registered = SysNotifyRegister(card, id, sysNotifySleepNotifyEvent, on_sleep,
			sysNotifyNormalPriority, NULL) == errNone;
		SysNotifyRegister(card, id, sysNotifyLateWakeupEvent, on_wake,
			sysNotifyNormalPriority, NULL);
	}
}

void
lock_stop(void)
{
	UInt16 card;
	LocalID id;

	if (SysCurAppDatabase(&card, &id) == errNone) {
		SysNotifyUnregister(card, id, sysNotifySleepNotifyEvent, sysNotifyNormalPriority);
		SysNotifyUnregister(card, id, sysNotifyLateWakeupEvent, sysNotifyNormalPriority);
	}
	wipe_keys();
	rnd_ok = false;
	px_stores(NULL, NULL, NULL, NULL, 0);
}

void
lock_log(void)
{
	char s[90];

	if (mac_note != NULL) {
		applog(mac_note);
		mac_note = NULL;
	}
	if (conv_note[0] != 0) {
		applog(conv_note);
		conv_note[0] = 0;
	}
	if (heap_logged || heap_before == 0) {
		return;
	}
	heap_logged = true;
	StrPrintF(s, "Heap with the lock form: %lu free before it, %lu with it open",
		(unsigned long)heap_before, (unsigned long)heap_form);
	applog(s);
}

/* Sealing everything again */

/* True while the caches are to be sealed: Encrypt the cache is on. */
static Boolean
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
	px_stores(lock_key(), cache_sealing() ? &key : NULL, have ? &key : NULL,
		have_old ? &old : NULL, cache_sealing() && (flags & F_CONVERT) == 0);
}

/* Deletes a cache that can't be unsealed, with its label list. */
static void
cache_drop(const char *address)
{
	char name[32];
	LocalID id;

	account_cache_name(address, name);
	id = DmFindDatabase(0, name);
	if (id != 0) {
		DmDeleteDatabase(0, id);
	}
	account_labels_name(address, name);
	id = DmFindDatabase(0, name);
	if (id != 0) {
		DmDeleteDatabase(0, id);
	}
}

/*
 * Brings each account's cache and label list to what pm_lock_stores says
 * (sealed with the key, or plain), in the progress dialog. One that
 * can't be unsealed is deleted. False if they aren't all done: no memory,
 * the key went (a sleep), or storage full while sealing. Not while mail
 * has a cache open.
 */
static Boolean
convert_caches(void)
{
	pm_account *a;
	UInt8 *buf;
	char name[32], labels[32], s[80];
	UInt16 i, n;
	UInt32 t0, heap, maxb;
	int err;
	Boolean ok, seal;

	if (mail_active()) {
		return false;
	}
	seal = cache_sealing();
	a = (pm_account *)pm_palm_new(sizeof *a);
	buf = (UInt8 *)pm_palm_new(PM_CACHE_CONV_BUF);
	ok = a != NULL && buf != NULL;
	MemHeapFreeBytes(0, &heap, &maxb);
	n = ok ? account_count() : 0;
	prog_stage(seal ? "Sealing the cache" : "Unsealing the cache");
	t0 = TimGetTicks();
	for (i = 0; i < n && ok; i ++) {
		if (account_load(i, a) != errNone) {
			continue;
		}
		account_cache_name(a->address, name);
		if (DmFindDatabase(0, name) == 0) {
			name[0] = 0;
		}
		account_labels_name(a->address, labels);
		err = px_convert(name, labels, account_cache_budget(a), account_body_cap(a), buf,
			px_key_ok(&key) && DmFindDatabase(0, labels) != 0);
		if (err == PM_OK && !px_key_ok(&key)) {
			err = PM_ERR_LOCKED;
		}
		if (err != PM_OK) {
			StrPrintF(s, "Cache %s: %s (%ld)", seal ? "sealing" : "unsealing",
				pm_err_text(err), (long)err);
			applog(s);
			if (err == PM_ERR_LOCKED || seal) {
				ok = false;
			} else {
				cache_drop(a->address);
			}
		}
		account_wipe(a);
	}
	StrPrintF(conv_note, "Cache %s in %lu ms%s, heap %lu free with its buffers",
		seal ? "sealed" : "unsealed",
		(unsigned long)((TimGetTicks() - t0) * 1000UL / SysTicksPerSecond()),
		ok ? "" : ", not all", (unsigned long)heap);
	if (a != NULL) {
		MemPtrFree(a);
	}
	if (buf != NULL) {
		MemPtrFree(buf);
	}
	return ok;
}

/*
 * After a set, change or unlock, with secrets_ok saying reseal_all got
 * through: converts the caches if they're due, then drops F_SECRETS,
 * F_CONVERT and the old key from the record once nothing needs them.
 * The old key stays while anything may still be sealed with it, so the
 * next unlock tries again, and the user is told.
 */
static void
settle(Boolean secrets_ok)
{
	UInt8 was;

	was = flags;
	stores_update();
	if (((flags & F_CONVERT) || (have_old && (flags & F_CACHE))) && convert_caches()) {
		flags &= (UInt8)~F_CONVERT;
	}
	if (secrets_ok) {
		flags &= (UInt8)~F_SECRETS;
	}
	if (secrets_ok && (flags & F_CONVERT) == 0 && have_old) {
		if (db_write(false) == errNone) {
			px_key_wipe(&old);
			have_old = false;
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
 * (sealed with the key, or plain), and each paired account's tickets,
 * read with tfrom (NULL: plain only) and written as lock_key() says.
 * False if any couldn't be written (no memory, storage full).
 */
static Boolean
reseal_all(const pm_lock_key *tfrom)
{
	pm_account *a;
	char store[32];
	UInt16 i, n;
	UInt8 want;
	Boolean ok;

	a = (pm_account *)pm_palm_new(sizeof *a);
	if (a == NULL) {
		return false;
	}
	ok = true;
	want = lock_key() != NULL ? ACCOUNT_KEYED : ACCOUNT_PLAIN;
	stores_update();
	n = account_count();
	for (i = 0; i < n; i ++) {
		if (account_load(i, a) != errNone || a->stored == ACCOUNT_UNREAD) {
			continue;
		}
		if (a->stored != want && account_save(i, a) != errNone) {
			ok = false;
		}
		if (account_paired(a)) {
			account_tickets_name(a->address, store);
			if (px_reseal(a->pair_id, a->pair_key, store, tfrom) != PM_OK) {
				ok = false;
			}
		}
		account_wipe(a);
	}
	MemPtrFree(a);
	return ok;
}

/* Seals what an earlier set or change left undone, if anything. False if it still isn't all done. */
static Boolean
secrets_due(void)
{
	if ((flags & F_SECRETS) == 0 && !have_old) {
		return true;
	}
	prog_stage("Sealing the passwords");
	return reseal_all(have_old ? &old : &key);
}

/* True if an account's cache has a sealed meta record (its record 0). */
static Boolean
sealed_cache(void)
{
	pm_account *a;
	DmOpenRef db;
	MemHandle h;
	LocalID id;
	char name[32];
	UInt16 i, n;
	Boolean found;

	a = (pm_account *)pm_palm_new(sizeof *a);
	if (a == NULL) {
		return true;
	}
	found = false;
	n = account_count();
	for (i = 0; i < n && !found; i ++) {
		if (account_load(i, a) != errNone) {
			continue;
		}
		account_cache_name(a->address, name);
		account_wipe(a);
		id = DmFindDatabase(0, name);
		db = id != 0 ? DmOpenDatabase(0, id, dmModeReadOnly) : NULL;
		if (db == NULL) {
			continue;
		}
		h = DmNumRecords(db) > 0 ? DmQueryRecord(db, 0) : NULL;
		if (h != NULL) {
			found = px_rec_sealed((const UInt8 *)MemHandleLock(h), MemHandleSize(h));
			MemHandleUnlock(h);
		}
		DmCloseDatabase(db);
	}
	MemPtrFree(a);
	return found;
}

/*
 * Just unlocked: checks the record's MAC, finishes a change cut short
 * (the old key is in the record) and seals anything left plain by a set
 * cut short. A record whose MAC doesn't check (edited in a backup, say)
 * gets the strictest settings: no change or conversion pending, and the
 * cache sealed if any cache is. One without a MAC is treated the same.
 * Either way it's written again with a MAC.
 */
static void
finish(void)
{
	UInt8 buf[REC_MAX];
	UInt32 n;
	UInt16 len, body;
	Boolean legacy, bad;

	len = db_read(buf);
	legacy = len == REC_OLD || len == REC_OLD + OLD_SEALED;
	body = (UInt16)(len - PM_LOCK_MAC_LEN);
	/* A record without a MAC can't be told from one with it cut off, so it's kept strict too. */
	bad = legacy || (body != REC_OLD && body != REC_OLD + OLD_SEALED)
		|| !px_mac_ok(&key, buf, body, buf + body);
	if (bad) {
		flags = (UInt8)(flags & F_CACHE);
		if (sealed_cache()) {
			flags |= F_CACHE;
		}
		mac_note = "Lock settings didn't check, kept strict";
	} else {
		flags = (UInt8)(buf[REC_FLAGS] & (F_CACHE | F_CONVERT | F_SECRETS));
		idle_min = buf[REC_IDLE];
		if (body == REC_OLD + OLD_SEALED && (buf[REC_FLAGS] & F_CHANGE)
			&& px_unseal(&key, PM_LOCK_KIND_KEY, 0, buf + REC_OLD, OLD_SEALED,
				old.key, &n) == PM_OK)
		{
			have_old = true;
		}
	}
	MemSet(buf, sizeof buf, 0);
	if (bad) {
		db_write(have_old);
	}
	last_input = TimGetTicks();
	lock_rnd();
	prog_stage("Sealing the passwords");
	settle(reseal_all(have_old ? &old : &key));
}

/* Forms */

static void
fill_screen(FormPtr f)
{
	lay_fill(f);
}

/* Where the fields start; the labels end LABEL_GAP before it. */
static Coord
field_x(FormPtr f)
{
	RectangleType r;

	FrmGetObjectBounds(f, FrmGetObjectIndex(f, FldPass1), &r);
	return r.topLeft.x;
}

static FieldPtr
field(FormPtr f, UInt16 i)
{
	return (FieldPtr)FrmGetObjectPtr(f, FrmGetObjectIndex(f, (UInt16)(FldPass1 + i)));
}

static void
focus(FormPtr f, UInt8 i)
{
	ui->cur = i;
	FrmSetFocus(f, FrmGetObjectIndex(f, (UInt16)(FldPass1 + i)));
}

static const char *
label(UInt8 i)
{
	switch (ui->mode) {
	case M_CHANGE:
		return i == 0 ? "Old passphrase:" : i == 1 ? "New passphrase:" : "Again:";
	case M_SET:
		return i == 0 ? "Passphrase:" : "Again:";
	default:
		return "Passphrase:";
	}
}

/* The note row under the fields: a message in bold, or the usual note. */
static void
draw_note(void)
{
	RectangleType r;
	const char *s;
	FontID font;
	Coord x, y;

	y = (Coord)(ROW_TOP + ui->nfld * ROW_H + 2);
	r.topLeft.x = 0;
	r.topLeft.y = y;
	r.extent.x = LAY_W;
	r.extent.y = 12;
	WinEraseRectangle(&r, 0);
	s = ui->msg;
	font = FntSetFont(s != NULL ? boldFont : stdFont);
	if (s == NULL && (ui->mode == M_SET || ui->mode == M_CHANGE)) {
		s = "Use 4 or more words";
	}
	if (s != NULL) {
		x = LAY_WIDE ? field_x(FrmGetActiveForm()) : 4;
		WinDrawTruncChars(s, (Int16)StrLen(s), x, y, (Coord)(LAY_W - 2 - x));
	}
	FntSetFont(font);
}

static void
say_note(const char *s)
{
	ui->msg = s;
	draw_note();
}

static void
draw(FormPtr f)
{
	FontID font;
	const char *s;
	UInt8 i;

	WinEraseWindow();
	FrmDrawForm(f);
	font = FntSetFont(boldFont);
	for (i = 0; i < ui->nfld; i ++) {
		s = label(i);
		WinDrawChars(s, (Int16)StrLen(s),
			(Coord)(field_x(f) - LABEL_GAP - FntCharsWidth(s, (Int16)StrLen(s))),
			(Coord)(ROW_TOP + i * ROW_H));
	}
	FntSetFont(font);
	draw_note();
	focus(f, ui->cur);
}

/* A Yes or No question in a modal dialog; Enter is Yes, Escape No. */
static Boolean
conf_event(EventPtr e)
{
	WChar c;
	UInt16 code;

	if (e->eType != keyDownEvent) {
		return false;
	}
	c = e->data.keyDown.chr;
	code = e->data.keyDown.keyCode;
	if (c == chrLineFeed || c == chrCarriageReturn
		|| (c == AS_VIRTUAL_KEY && (code & 0xFF) == ICODE_RETURN))
	{
		CtlHitControl((ControlType *)FrmGetObjectPtr(FrmGetActiveForm(),
			FrmGetObjectIndex(FrmGetActiveForm(), BtnConfYes)));
	} else if (c == chrEscape || (c == AS_VIRTUAL_KEY && (code & 0xFF) == ICODE_ESC)) {
		CtlHitControl((ControlType *)FrmGetObjectPtr(FrmGetActiveForm(),
			FrmGetObjectIndex(FrmGetActiveForm(), BtnConfNo)));
	} else if (e->data.keyDown.modifiers & commandKeyMask) {
		return false;
	}
	return true;
}

/* The dialog grows upwards and downwards to fit text past its two lines. */
static void
grow(FormPtr d, FieldPtr fp, const char *text)
{
	RectangleType r;
	UInt16 lines, i, idx;
	Coord extra;
	FontID font;

	FldGetBounds(fp, &r);
	font = FntSetFont(stdFont);
	lines = FldCalcFieldHeight(text, (UInt16)r.extent.x);
	extra = (Coord)(lines > 2 ? (lines - 2) * FntLineHeight() : 0);
	FntSetFont(font);
	if (extra == 0) {
		return;
	}
	r.extent.y = (Coord)(r.extent.y + extra);
	FldSetBounds(fp, &r);
	for (i = 0; i < 2; i ++) {
		idx = FrmGetObjectIndex(d, i == 0 ? BtnConfYes : BtnConfNo);
		FrmGetObjectBounds(d, idx, &r);
		r.topLeft.y = (Coord)(r.topLeft.y + extra);
		FrmSetObjectBounds(d, idx, &r);
	}
	px_win_bounds(FrmGetWindowHandle(d), &r);
	r.topLeft.y = (Coord)(r.topLeft.y - extra / 2);
	r.extent.y = (Coord)(r.extent.y + extra);
	WinSetBounds(FrmGetWindowHandle(d), &r);
}

static Boolean
confirm(const char *title, const char *text)
{
	FormPtr back, d;
	FieldPtr fp;
	UInt16 b;

	back = FrmGetActiveForm();
	d = FrmInitForm(ConfirmForm);
	FrmSetTitle(d, (char *)title);
	fp = (FieldPtr)FrmGetObjectPtr(d, FrmGetObjectIndex(d, FldConfText));
	grow(d, fp, text);
	FldSetTextPtr(fp, (char *)text);
	FldRecalculateField(fp, false);
	FrmSetEventHandler(d, conf_event);
	lay_dialog(d);
	b = FrmDoDialog(d);
	FldSetTextPtr(fp, NULL);
	FrmEraseForm(d);
	FrmDeleteForm(d);
	FrmSetActiveForm(back);
	return b == BtnConfYes;
}

/* A field's text goes; the focus goes there. */
static void
clear_field(FormPtr f, UInt8 i)
{
	FieldPtr fp;

	MemSet(ui->pass[i], sizeof ui->pass[i], 0);
	fp = field(f, i);
	FldDelete(fp, 0, FldGetTextLength(fp));
	focus(f, i);
}

/* Checks the passphrase in the progress dialog. */
static int
check(const char *pass, pm_lock_key *k)
{
	int err;

	prog_stage("Checking the passphrase");
	err = px_unlock(rec, pass, StrLen(pass), k);
	return err;
}

/* The lock form's OK. */
static void
do_unlock(FormPtr f)
{
	int err;

	if (!rec_ok) {
		say_note("The lock can't be read, use Start again");
		return;
	}
	if (ui->pass[0][0] == 0) {
		return;
	}
	prog_begin("Passphrase");
	err = check(ui->pass[0], &key);
	if (err == PM_OK) {
		unlocked = true;
		due = false;
		finish();
	}
	prog_end();
	clear_field(f, 0);
	if (err == PM_OK) {
		ui->result = R_DONE;
	} else if (err != PM_ERR_CANCEL) {
		say_note(pm_err_text(err));
	}
}

/*
 * Start again: the passwords, pairing keys, tickets, cached mail, queues,
 * label lists, drafts and the log go; the account addresses and settings
 * and the pairing identity stay.
 */
static void
do_start_again(void)
{
	pm_account *a;
	LocalID id;
	UInt16 i, n;

	if (!confirm("Start again",
		"Delete the passwords, pairing keys, cached mail and drafts on this device? "
		"The account addresses and settings stay, and each account needs its "
		"password again."))
	{
		return;
	}
	a = (pm_account *)pm_palm_new(sizeof *a);
	if (a == NULL) {
		say_note("Not enough memory");
		return;
	}
	wiping = true;
	/* Mail's cache is closed so it can go now; pMail starts again after. */
	mail_drop_cache();
	n = account_count();
	for (i = 0; i < n; i ++) {
		if (account_load(i, a) == errNone) {
			a->password[0] = 0;
			MemSet(a->pair_key, sizeof a->pair_key, 0);
			account_save(i, a);
			account_cache_delete(a->address);
		}
		account_wipe(a);
	}
	MemPtrFree(a);
	id = DmFindDatabase(0, COMPOSE_DB_NAME);
	if (id != 0) {
		DmDeleteDatabase(0, id);
	}
	applog_open();
	applog("Started again");
	db_delete();
	have = false;
	flags = 0;
	idle_min = 0;
	wiping = false;
	wipe_keys();
	stores_update();
	due = false;
	ui->result = R_DONE;
	if (mail_active()) {
		/* pMail closes and starts again, with nothing of the old mail in memory. */
		UInt16 card;

		restarting = true;
		if (SysCurAppDatabase(&card, &id) == errNone) {
			SysUIAppSwitch(card, id, sysAppLaunchCmdNormalLaunch, NULL);
		}
	}
}

/* Checks the new passphrase as typed in fields i and i + 1. */
static Boolean
new_ok(FormPtr f, UInt8 i)
{
	if (ui->pass[i][0] == 0) {
		say_note("Enter a passphrase");
		focus(f, i);
		return false;
	}
	if (StrCompare(ui->pass[i], ui->pass[i + 1]) != 0) {
		say_note("The two don't match, type it again");
		clear_field(f, (UInt8)(i + 1));
		return false;
	}
	if (StrLen(ui->pass[i]) < SHORT_PASS
		&& !confirm("Short passphrase", "Short passphrases are easy to guess. Use it anyway?"))
	{
		focus(f, i);
		return false;
	}
	return true;
}

/* Set and Change: a new lock record and key, then everything sealed with it. */
static void
do_set(FormPtr f)
{
	UInt8 nrec[PM_LOCK_REC_LEN], prev[PM_LOCK_REC_LEN];
	pm_lock_key k0, k1;
	UInt8 np;
	int err;

	np = (UInt8)(ui->mode == M_CHANGE ? 1 : 0);
	if (ui->mode == M_CHANGE && ui->pass[0][0] == 0) {
		say_note("Enter the old passphrase");
		focus(f, 0);
		return;
	}
	if (!new_ok(f, np)) {
		return;
	}
	if (!lock_rnd()) {
		say_note(pm_err_text(PM_ERR_RANDOM));
		return;
	}
	prog_begin("Passphrase");
	if (ui->mode == M_CHANGE && have_old) {
		/* The old key of a change cut short would be lost: that change is finished first. */
		settle(secrets_due());
		if (have_old) {
			prog_end();
			say_note("Last change not finished, storage may be full");
			return;
		}
	}
	err = PM_OK;
	if (ui->mode == M_CHANGE) {
		err = check(ui->pass[0], &k0);
		if (err != PM_OK) {
			prog_end();
			if (err != PM_ERR_CANCEL) {
				say_note(pm_err_text(err));
				clear_field(f, 0);
			}
			return;
		}
	}
	prog_stage("Setting the passphrase");
	err = px_create(nrec, PM_LOCK_ITER, ui->pass[np], StrLen(ui->pass[np]), &k1);
	if (err != PM_OK) {
		px_key_wipe(&k0);
		prog_end();
		if (err != PM_ERR_CANCEL) {
			say_note(pm_err_text(err));
		}
		return;
	}
	MemMove(prev, rec, sizeof rec);
	MemMove(rec, nrec, sizeof rec);
	if (ui->mode == M_CHANGE) {
		/* The old key goes in the record first, so a crash can still finish. */
		old = k0;
		have_old = true;
	}
	key = k1;
	if (!have) {
		/* Everything is plain until reseal_all and the conversion are done. */
		flags = (UInt8)((LOCK_CACHE_DEFAULT ? F_CACHE : 0) | F_SECRETS);
		idle_min = 0;
	}
	if (flags & F_CACHE) {
		flags |= F_CONVERT;
	}
	if (db_write(have_old) != errNone) {
		if (!have) {
			flags = 0;
		}
		MemMove(rec, prev, sizeof rec);
		if (have_old) {
			key = old;
			px_key_wipe(&old);
			have_old = false;
		} else {
			px_key_wipe(&key);
		}
		px_key_wipe(&k0);
		px_key_wipe(&k1);
		prog_end();
		say_note("The passphrase can't be saved, storage may be full");
		return;
	}
	have = true;
	rec_ok = true;
	unlocked = true;
	sealing = true;
	prog_stage("Sealing the passwords");
	settle(reseal_all(have_old ? &old : NULL));
	px_key_wipe(&k0);
	px_key_wipe(&k1);
	prog_end();
	ui->result = R_DONE;
}

/*
 * Remove: the caches are unsealed, then the secrets, then the lock record
 * goes. F_CONVERT and F_SECRETS are written first, so one cut short at
 * any point is sealed again at the next unlock. The caches go first as
 * they're the likely failure (a 32 KB buffer); then nothing secret is
 * plain yet. Secrets that can't all be unsealed are sealed again at once.
 */
static void
do_remove(FormPtr f)
{
	pm_lock_key k0;
	UInt8 was;
	int err;

	if (ui->pass[0][0] == 0) {
		return;
	}
	prog_begin("Passphrase");
	err = check(ui->pass[0], &k0);
	px_key_wipe(&k0);
	was = flags;
	if (err == PM_OK) {
		flags |= F_CONVERT | F_SECRETS;
		if (db_write(have_old) != errNone) {
			flags = was;
			err = PM_ERR_STORE;
		}
	}
	if (err == PM_OK) {
		sealing = false;
		stores_update();
		if (!convert_caches()) {
			err = PM_ERR_STORE;
		} else {
			prog_stage("Unsealing the passwords");
			if (reseal_all(&key)) {
				db_delete();
				have = false;
				flags = 0;
				idle_min = 0;
			} else {
				err = PM_ERR_STORE;
			}
		}
		sealing = true;
		if (!have) {
			wipe_keys();
		} else if (px_key_ok(&key)) {
			/* Not removed: whatever went plain is sealed again now. */
			applog("Remove not finished, sealing again");
			prog_stage("Sealing the passwords");
			settle(reseal_all(have_old ? &old : &key));
		}
		stores_update();
	}
	prog_end();
	if (err == PM_OK) {
		ui->result = R_DONE;
	} else if (err != PM_ERR_CANCEL) {
		say_note(pm_err_text(err));
		clear_field(f, 0);
	}
}

static void
press_ok(FormPtr f)
{
	switch (ui->mode) {
	case M_LOCK: do_unlock(f); break;
	case M_REMOVE: do_remove(f); break;
	default: do_set(f); break;
	}
}

static int
key_of(EventPtr e, char *ch)
{
	WChar c;
	UInt16 code;

	c = e->data.keyDown.chr;
	code = e->data.keyDown.keyCode;
	if (c == AS_VIRTUAL_KEY) {
		switch (code & 0xFF) {
		case ICODE_UP_ARROW: return K_PREV;
		case ICODE_DOWN_ARROW: return K_NEXT;
		case ICODE_RETURN: return K_ENTER;
		case ICODE_ESC: return K_ESC;
		case ICODE_BACKSPACE: return K_BKSP;
		case ICODE_TAB:
			return (e->data.keyDown.modifiers & shiftKeyMask) ? K_PREV : K_NEXT;
		default: return K_NONE;
		}
	}
	switch (c) {
	case chrUpArrow:
	case vchrPrevField:
		return K_PREV;
	case chrDownArrow:
	case vchrNextField:
		return K_NEXT;
	case chrLineFeed:
	case chrCarriageReturn:
		return K_ENTER;
	case chrEscape:
		return K_ESC;
	case chrBackspace:
		return K_BKSP;
	case chrHorizontalTabulation:
		return (e->data.keyDown.modifiers & shiftKeyMask) ? K_PREV : K_NEXT;
	default:
		break;
	}
	if (c >= 0x20 && c < 0x7F && !(e->data.keyDown.modifiers & commandKeyMask)) {
		*ch = (char)c;
		return K_CHAR;
	}
	return K_NONE;
}

/* A typed key: into the field with the focus as a star, or a move or button. */
static void
key_event(FormPtr f, EventPtr e)
{
	FieldPtr fp;
	char *p, ch;
	UInt16 len, n;
	int k;

	if (lay_kbd_key(e)) {
		lay_secret_kbd(field(f, ui->cur), ui->pass[ui->cur], PASS_MAX, e);
		return;
	}
	ch = 0;
	k = key_of(e, &ch);
	switch (k) {
	case K_CHAR:
	case K_BKSP:
		p = ui->pass[ui->cur];
		len = (UInt16)StrLen(p);
		fp = field(f, ui->cur);
		n = FldGetTextLength(fp);
		FldSetSelection(fp, n, n);
		FldSetInsertionPoint(fp, n);
		if (k == K_CHAR && len < PASS_MAX) {
			p[len] = ch;
			p[len + 1] = 0;
			FldInsert(fp, "*", 1);
		} else if (k == K_BKSP && len > 0) {
			p[len - 1] = 0;
			if (n > 0) {
				FldDelete(fp, (UInt16)(n - 1), n);
			}
		}
		if (ui->msg != NULL) {
			say_note(NULL);
		}
		break;
	case K_NEXT:
		focus(f, (UInt8)((ui->cur + 1) % ui->nfld));
		break;
	case K_PREV:
		focus(f, (UInt8)((ui->cur + ui->nfld - 1) % ui->nfld));
		break;
	case K_ENTER:
		press_ok(f);
		break;
	case K_ESC:
		/* The lock form has no way back but the passphrase. */
		if (ui->mode != M_LOCK) {
			ui->result = R_CANCEL;
		}
		break;
	default:
		break;
	}
}

static Boolean
form_event(EventPtr e)
{
	FormPtr f;
	UInt16 id;

	f = FrmGetActiveForm();
	switch (e->eType) {
	case ctlSelectEvent:
		id = e->data.ctlSelect.controlID;
		if (id == BtnLockOk || id == BtnPassOk) {
			press_ok(f);
		} else if (id == BtnLockAgain) {
			do_start_again();
		} else if (id == BtnPassCancel) {
			ui->result = R_CANCEL;
		}
		return true;
	case fldEnterEvent:
		id = e->data.fldEnter.fieldID;
		if (id >= FldPass1 && id < FldPass1 + ui->nfld) {
			ui->cur = (UInt8)(id - FldPass1);
		}
		return false;
	case frmUpdateEvent:
		draw(f);
		return true;
	default:
		return false;
	}
}

static Boolean
is_nav(eventsEnum t)
{
	return t == frmLoadEvent || t == frmOpenEvent || t == frmGotoEvent
		|| t == frmCloseEvent || t == frmSaveEvent;
}

/*
 * Shows form id over the active form in its own event loop until it's
 * done. Form changes asked for meanwhile wait until after.
 */
static UInt8
run(UInt16 id, UInt8 mode, UInt8 nfld)
{
	EventType e, held[4];
	FormPtr back, f;
	UInt32 maxb;
	UInt16 nheld, i;
	UInt8 result;

	if (mode == M_LOCK) {
		MemHeapFreeBytes(0, &heap_before, &maxb);
	}
	ui = (lock_ui *)pm_palm_new(sizeof *ui);
	if (ui == NULL) {
		return R_CANCEL;
	}
	MemSet(ui, sizeof *ui, 0);
	ui->mode = mode;
	ui->nfld = nfld;
	back = FrmGetActiveForm();
	f = FrmInitForm(id);
	FrmSetActiveForm(f);
	FrmSetEventHandler(f, form_event);
	FrmSetTitle(f, (char *)titles[mode]);
	fill_screen(f);
	for (i = nfld; i < 3; i ++) {
		UInt16 idx = px_obj_index(f, (UInt16)(FldPass1 + i));

		if (idx != frmInvalidObjectId) {
			FrmHideObject(f, idx);
		}
	}
	draw(f);
	if (mode == M_LOCK) {
		MemHeapFreeBytes(0, &heap_form, &maxb);
	}
	nheld = 0;
	while (ui->result == R_NONE) {
		EvtGetEvent(&e, evtWaitForever);
		pm_palm_stir((UInt32)e.eType);
		if (e.eType == appStopEvent) {
			ui->result = R_QUIT;
			break;
		}
		if (is_nav(e.eType)) {
			if (nheld < 4) {
				held[nheld ++] = e;
			}
			continue;
		}
		if (e.eType == frmUpdateEvent && e.data.frmUpdate.formID != id) {
			continue;
		}
		/* The silkscreen keyboard types into the passphrase, not the field. */
		if (lay_kbd_key(&e)) {
			key_event(f, &e);
			continue;
		}
		if (SysHandleEvent(&e)) {
			continue;
		}
		if (lay_changed(&e)) {
			continue;
		}
		if (e.eType == keyDownEvent) {
			key_event(f, &e);
			continue;
		}
		FrmDispatchEvent(&e);
	}
	result = ui->result;
	wipe_typed();
	MemSet(ui, sizeof *ui, 0);
	MemPtrFree(ui);
	ui = NULL;
	FrmEraseForm(f);
	FrmDeleteForm(f);
	if (back != NULL) {
		FrmSetActiveForm(back);
	}
	if (result == R_QUIT) {
		/* Leaving: the app's own loop sees it too. */
		quitting = true;
		EvtAddEventToQueue(&e);
	} else {
		for (i = 0; i < nheld; i ++) {
			EvtAddEventToQueue(&held[i]);
		}
	}
	return result;
}

Boolean
lock_run(void)
{
	UInt8 r;

	if (mail_active()) {
		applog("Locked");
		/* The connection and its keys go; nothing is sent. */
		mail_locked();
	}
	r = run(LockForm, M_LOCK, 1);
	if (r == R_QUIT) {
		return false;
	}
	if (r != R_DONE) {
		/* No memory for the form: pMail can't go on, so it closes. */
		EventType e;

		MemSet(&e, sizeof e, 0);
		e.eType = appStopEvent;
		EvtAddEventToQueue(&e);
		quitting = true;
		return false;
	}
	if (restarting) {
		/* Start again with mail open: pMail is closing to start afresh. */
		return true;
	}
	if (mail_active()) {
		mail_unlocked();
		applog("Unlocked");
		lock_log();
	}
	if (!setup_unlocked() && FrmGetActiveForm() != NULL) {
		FrmUpdateForm(FrmGetActiveFormID(), frmRedrawUpdateCode);
	}
	return true;
}

Boolean
lock_settings(Boolean remove)
{
	UInt8 mode;

	if (remove && !have) {
		return false;
	}
	mode = remove ? M_REMOVE : have ? M_CHANGE : M_SET;
	return run(PassForm, mode, (UInt8)(mode == M_CHANGE ? 3 : mode == M_SET ? 2 : 1)) == R_DONE;
}

Boolean
lock_cache_on(void)
{
	return have && (flags & F_CACHE) != 0;
}

Boolean
lock_cache_set(Boolean on)
{
	UInt8 was;
	Boolean ok;

	if (!have || !unlocked) {
		return false;
	}
	was = flags;
	flags = (UInt8)((flags & ~F_CACHE) | (on ? F_CACHE : 0) | F_CONVERT);
	if (db_write(have_old) != errNone) {
		flags = was;
		return false;
	}
	lock_rnd();
	prog_begin("Cache");
	settle(secrets_due());
	ok = (flags & F_CONVERT) == 0;
	prog_end();
	return ok;
}

void
lock_cache_finish(void)
{
	if (have && unlocked && (flags & F_CONVERT)) {
		lock_rnd();
		prog_begin("Cache");
		settle(secrets_due());
		prog_end();
	}
}

UInt8
lock_idle(void)
{
	return have ? idle_min : 0;
}

void
lock_idle_set(UInt8 min)
{
	UInt8 was;

	if (!have || !unlocked || min == idle_min) {
		return;
	}
	was = idle_min;
	idle_min = min;
	if (db_write(have_old) != errNone) {
		idle_min = was;
	}
	last_input = TimGetTicks();
}

/* Ticks the idle lock waits for: minutes, or seconds under the debug record's override. */
static UInt32
idle_ticks(void)
{
	return (UInt32)idle_min * (pm_palm_debug_lock_secs != 0 ? pm_palm_debug_lock_secs : 60)
		* SysTicksPerSecond();
}

void
lock_input(void)
{
	last_input = TimGetTicks();
}

Int32
lock_idle_wait(Int32 wait)
{
	UInt32 gone, idle;
	Int32 left;

	if (!have || due || idle_min == 0) {
		return wait;
	}
	idle = idle_ticks();
	gone = TimGetTicks() - last_input;
	left = gone >= idle ? 1 : (Int32)(idle - gone);
	return wait < 0 || left < wait ? left : wait;
}

void
lock_idle_check(void)
{
	if (have && !due && unlocked && idle_min != 0
		&& TimGetTicks() - last_input >= idle_ticks())
	{
		applog("Locked after idle");
		lock_now(false);
	}
}
