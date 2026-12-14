/* Accounts from the "pMail Accounts" database; layout in account.h. */
#include <PalmOS.h>
#include "plat_palm.h"
#include "account.h"
#include "lock.h"
#include "px.h"

/* The sealed secrets: password padded to PW_LEN, then the pairing key. */
#define PW_LEN      (PM_IMAP_USER_MAX + 1)
#define SEAL_PLAIN  (PW_LEN + PM_PSK_KEY_LEN)
#define SEAL_LEN    (SEAL_PLAIN + PM_LOCK_OVERHEAD)

static UInt32 address_hash(const char *address);

/* A pairing identity: 1 to PM_PAIR_ID_MAX of a-z, 0-9 and '-'. */
static Boolean
pair_id_ok(const char *id)
{
	UInt16 n;
	char ch;

	for (n = 0; id[n] != 0; n ++) {
		ch = id[n];
		if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-')) {
			return false;
		}
	}
	return n >= 1 && n <= PM_PAIR_ID_MAX;
}

static DmOpenRef
open_db(void)
{
	LocalID id;

	id = DmFindDatabase(0, ACCOUNT_DB_NAME);
	if (id == 0) {
		return NULL;
	}
	return DmOpenDatabase(0, id, dmModeReadOnly);
}

UInt16
account_count(void)
{
	DmOpenRef db;
	UInt16 n;

	db = open_db();
	if (db == NULL) {
		return 0;
	}
	n = DmNumRecords(db);
	DmCloseDatabase(db);
	return n;
}

/*
 * Next NUL-terminated string at *pos into out (max bytes). False if the
 * record ends first or the string doesn't fit.
 */
static Boolean
take_str(const UInt8 *p, UInt32 size, UInt32 *pos, char *out, UInt32 max)
{
	UInt32 i, n;

	for (i = *pos; i < size && p[i] != 0; i ++) {
	}
	if (i >= size) {
		return false;
	}
	n = i - *pos;
	if (n + 1 > max) {
		return false;
	}
	MemMove(out, p + *pos, (Int32)n);
	out[n] = 0;
	*pos = i + 1;
	return true;
}

/*
 * The password and key from a sealed blob, with the lock's key or the
 * one before a change. ACCOUNT_KEYED, ACCOUNT_OLDKEY or ACCOUNT_UNREAD.
 */
static UInt8
open_secrets(pm_account *a, const UInt8 *in, UInt32 len)
{
	UInt8 plain[SEAL_PLAIN];
	const pm_lock_key *k;
	unsigned long n;
	UInt8 how;
	int i;

	how = ACCOUNT_UNREAD;
	for (i = 0; i < 2 && how == ACCOUNT_UNREAD; i ++) {
		k = lock_open_key(i);
		if (k != NULL && px_unseal(k, PM_LOCK_KIND_ACCOUNT, address_hash(a->address),
			in, len, plain, &n) == PM_OK && n == SEAL_PLAIN && plain[PW_LEN - 1] == 0)
		{
			MemMove(a->password, plain, PW_LEN);
			MemMove(a->pair_key, plain + PW_LEN, PM_PSK_KEY_LEN);
			how = i == 0 ? ACCOUNT_KEYED : ACCOUNT_OLDKEY;
		}
	}
	MemSet(plain, sizeof plain, 0);
	return how;
}

Err
account_load(UInt16 index, pm_account *a)
{
	DmOpenRef db;
	MemHandle h;
	const UInt8 *p;
	UInt32 size, pos;
	Err err;
	Boolean sealed;

	sealed = false;
	MemSet(a, sizeof *a, 0);
	a->body_kb = ACCOUNT_BODY_KB;
	a->cache_kb = ACCOUNT_CACHE_KB;
	a->fs = PM_FS_WEEKLY;
	db = open_db();
	if (db == NULL) {
		return dmErrCantFind;
	}
	h = DmQueryRecord(db, index);
	if (h == NULL) {
		err = DmGetLastErr();
		DmCloseDatabase(db);
		return err != errNone ? err : dmErrIndexOutOfRange;
	}
	p = (const UInt8 *)MemHandleLock(h);
	size = MemHandleSize(h);
	err = dmErrCorruptDatabase;
	if (size >= ACCOUNT_FIXED && p[0] >= 1 && p[0] <= ACCOUNT_VERSION) {
		a->via = p[1];
		a->imap_port = (UInt16)((p[2] << 8) | p[3]);
		a->helper_port = (UInt16)((p[4] << 8) | p[5]);
		a->flags = (UInt16)((p[6] << 8) | p[7]);
		pos = ACCOUNT_FIXED;
		if (take_str(p, size, &pos, a->address, sizeof a->address)
			&& take_str(p, size, &pos, a->password, sizeof a->password)
			&& take_str(p, size, &pos, a->imap_host, sizeof a->imap_host)
			&& take_str(p, size, &pos, a->helper_host, sizeof a->helper_host))
		{
			err = errNone;
			if (p[0] >= 2 && pos + 4 <= size) {
				a->body_kb = (UInt16)((p[pos] << 8) | p[pos + 1]);
				a->cache_kb = (UInt16)((p[pos + 2] << 8) | p[pos + 3]);
				pos += 4;
				if (p[0] >= 3 && pos + 2 <= size) {
					a->smtp_port = (UInt16)((p[pos] << 8) | p[pos + 1]);
					pos += 2;
					if (!take_str(p, size, &pos, a->smtp_host, sizeof a->smtp_host)) {
						a->smtp_host[0] = 0;
					} else if (p[0] >= 4
						&& take_str(p, size, &pos, a->pair_id, sizeof a->pair_id)
						&& pos + PM_PSK_KEY_LEN + 6 <= size)
					{
						MemMove(a->pair_key, p + pos, PM_PSK_KEY_LEN);
						pos += PM_PSK_KEY_LEN;
						a->fs = p[pos];
						a->last_dhe = ((UInt32)p[pos + 2] << 24) | ((UInt32)p[pos + 3] << 16)
							| ((UInt32)p[pos + 4] << 8) | p[pos + 5];
						pos += 6;
						if (p[0] >= 5 && (a->flags & ACCOUNT_SEALED)) {
							sealed = true;
							a->stored = ACCOUNT_UNREAD;
							if (pos + 2 <= size
								&& pos + 2 + ((p[pos] << 8) | p[pos + 1]) <= size)
							{
								a->stored = open_secrets(a, p + pos + 2,
									(UInt32)((p[pos] << 8) | p[pos + 1]));
								pos += 2 + ((p[pos] << 8) | p[pos + 1]);
							} else {
								pos = size;
							}
						}
						if (p[0] >= 6 && (!take_str(p, size, &pos, a->name, sizeof a->name)
							|| !take_str(p, size, &pos, a->sig, sizeof a->sig)))
						{
							a->name[0] = 0;
							a->sig[0] = 0;
						}
					} else {
						a->pair_id[0] = 0;
					}
				}
			}
		}
	}
	MemHandleUnlock(h);
	DmCloseDatabase(db);
	if (err != errNone) {
		account_wipe(a);
		return err;
	}
	if (!sealed && !lock_plain_ok()) {
		/* Plain with a passphrase set and nothing pending: not taken, it's asked for again. */
		MemSet(a->password, sizeof a->password, 0);
		MemSet(a->pair_key, sizeof a->pair_key, 0);
		a->stored = ACCOUNT_UNREAD;
	}
	if (a->imap_host[0] == 0) {
		StrCopy(a->imap_host, ACCOUNT_IMAP_HOST);
	}
	if (a->imap_port == 0) {
		a->imap_port = ACCOUNT_IMAP_PORT;
	}
	if (a->smtp_host[0] == 0) {
		StrCopy(a->smtp_host, ACCOUNT_SMTP_HOST);
	}
	if (a->smtp_port == 0) {
		a->smtp_port = ACCOUNT_SMTP_PORT;
	}
	/* TLS on the device only where the engine has it (the OS 5 build); otherwise through Pollen. */
	if (a->via != PM_VIA_DIRECT || !px_arm()) {
		a->via = PM_VIA_HELPER;
	}
	if (a->body_kb < 1 || a->body_kb > 28) {
		a->body_kb = ACCOUNT_BODY_KB;
	}
	if (a->cache_kb < 50) {
		a->cache_kb = ACCOUNT_CACHE_KB;
	}
	if (!pair_id_ok(a->pair_id)) {
		a->pair_id[0] = 0;
		MemSet(a->pair_key, sizeof a->pair_key, 0);
		a->last_dhe = 0;
	}
	if (a->fs > PM_FS_WEEKLY) {
		a->fs = PM_FS_WEEKLY;
	}
	return errNone;
}

void
account_eng(const pm_account *a, pm_eng_acct *e)
{
	MemSet(e, sizeof *e, 0);
	StrCopy(e->address, a->address);
	StrCopy(e->password, a->password);
	StrCopy(e->imap_host, a->imap_host);
	StrCopy(e->smtp_host, a->smtp_host);
	StrCopy(e->helper_host, a->helper_host[0] != 0 ? a->helper_host : PM_HELPER_HOST);
	e->imap_port = a->imap_port;
	e->smtp_port = a->smtp_port;
	e->helper_port = a->helper_port != 0 ? a->helper_port : PM_HELPER_PORT;
	e->via = a->via;
	StrCopy(e->name, a->name);
	StrCopy(e->sig, a->sig);
	if (account_paired(a)) {
		StrCopy(e->pair_id, a->pair_id);
		MemMove(e->pair_key, a->pair_key, PM_PSK_KEY_LEN);
		e->fs = a->fs;
		e->last_dhe = a->last_dhe;
	}
	account_cache_name(a->address, e->cache);
	account_queue_name(a->address, e->queue);
	account_labels_name(a->address, e->labels);
	account_tickets_name(a->address, e->tickets);
	e->ready = account_ready(a);
	e->body_cap = account_body_cap(a);
	e->cache_budget = account_cache_budget(a);
}

Boolean
account_ready(const pm_account *a)
{
	UInt8 any;
	int i;

	any = 0;
	for (i = 0; i < PM_PSK_KEY_LEN; i ++) {
		any |= a->pair_key[i];
	}
	return a->password[0] != 0 && (!account_paired(a) || any != 0);
}

void
account_wipe(pm_account *a)
{
	MemSet(a, sizeof *a, 0);
}

void
account_defaults(pm_account *a)
{
	MemSet(a, sizeof *a, 0);
	a->via = PM_VIA_HELPER;
	a->imap_port = ACCOUNT_IMAP_PORT;
	a->smtp_port = ACCOUNT_SMTP_PORT;
	StrCopy(a->smtp_host, ACCOUNT_SMTP_HOST);
	a->body_kb = ACCOUNT_BODY_KB;
	a->cache_kb = ACCOUNT_CACHE_KB;
	a->fs = PM_FS_WEEKLY;
}

static void
put16(UInt8 *p, UInt16 v)
{
	p[0] = (UInt8)(v >> 8);
	p[1] = (UInt8)v;
}

/* Zeros a record before it's removed, so its secrets don't stay in freed storage. */
static void
clear_rec(DmOpenRef db, UInt16 i)
{
	MemHandle h;

	h = DmGetRecord(db, i);
	if (h != NULL) {
		DmSet(MemHandleLock(h), 0, MemHandleSize(h), 0);
		MemHandleUnlock(h);
		DmReleaseRecord(db, i, true);
	}
}

Err
account_save(UInt16 index, const pm_account *a)
{
	DmOpenRef db;
	LocalID id;
	MemHandle h;
	UInt8 *rec;
	UInt32 size, pos;
	UInt16 n, flags;
	Err err;
	const char *str[4];
	const pm_lock_key *k;
	int i;

	if (lock_blocked()) {
		return dmErrReadOnly;
	}
	k = lock_key();
	str[0] = a->address;
	str[1] = k != NULL ? "" : a->password;
	str[2] = a->imap_host;
	str[3] = a->helper_host;
	size = ACCOUNT_FIXED + 4 + 2 + StrLen(a->smtp_host) + 1
		+ StrLen(a->pair_id) + 1 + PM_PSK_KEY_LEN + 6
		+ StrLen(a->name) + 1 + StrLen(a->sig) + 1;
	if (k != NULL) {
		size += 2 + SEAL_LEN;
	}
	for (i = 0; i < 4; i ++) {
		size += StrLen(str[i]) + 1;
	}
	rec = (UInt8 *)pm_palm_new(size);
	if (rec == NULL) {
		return memErrNotEnoughSpace;
	}
	flags = (UInt16)(a->flags & ~ACCOUNT_SEALED);
	if (k != NULL) {
		flags |= ACCOUNT_SEALED;
	}
	rec[0] = ACCOUNT_VERSION;
	rec[1] = a->via;
	put16(rec + 2, a->imap_port);
	put16(rec + 4, a->helper_port);
	put16(rec + 6, flags);
	pos = ACCOUNT_FIXED;
	for (i = 0; i < 4; i ++) {
		n = (UInt16)(StrLen(str[i]) + 1);
		MemMove(rec + pos, str[i], n);
		pos += n;
	}
	put16(rec + pos, a->body_kb);
	put16(rec + pos + 2, a->cache_kb);
	pos += 4;
	put16(rec + pos, a->smtp_port);
	pos += 2;
	MemMove(rec + pos, a->smtp_host, (Int32)(StrLen(a->smtp_host) + 1));
	pos += StrLen(a->smtp_host) + 1;
	MemMove(rec + pos, a->pair_id, (Int32)(StrLen(a->pair_id) + 1));
	pos += StrLen(a->pair_id) + 1;
	if (k == NULL) {
		MemMove(rec + pos, a->pair_key, PM_PSK_KEY_LEN);
	} else {
		MemSet(rec + pos, PM_PSK_KEY_LEN, 0);
	}
	pos += PM_PSK_KEY_LEN;
	rec[pos] = a->fs;
	rec[pos + 1] = 0;
	put16(rec + pos + 2, (UInt16)(a->last_dhe >> 16));
	put16(rec + pos + 4, (UInt16)a->last_dhe);
	pos += 6;

	err = errNone;
	if (k != NULL) {
		/* Sealed in place: the plain secrets go where the nonce ends. */
		UInt8 *b;

		put16(rec + pos, SEAL_LEN);
		b = rec + pos + 2;
		MemSet(b + 12, SEAL_PLAIN, 0);
		StrNCopy((char *)b + 12, a->password, PW_LEN - 1);
		MemMove(b + 12 + PW_LEN, a->pair_key, PM_PSK_KEY_LEN);
		if (!lock_rnd() || px_seal(k, PM_LOCK_KIND_ACCOUNT, address_hash(a->address),
			b + 12, SEAL_PLAIN, b) != PM_OK)
		{
			err = dmErrMemError;
		}
		pos += 2 + SEAL_LEN;
	}
	MemMove(rec + pos, a->name, (Int32)(StrLen(a->name) + 1));
	pos += StrLen(a->name) + 1;
	MemMove(rec + pos, a->sig, (Int32)(StrLen(a->sig) + 1));
	id = err == errNone ? DmFindDatabase(0, ACCOUNT_DB_NAME) : 0;
	if (id == 0 && err == errNone) {
		err = DmCreateDatabase(0, ACCOUNT_DB_NAME, 'RMRF', ACCOUNT_DB_TYPE, false);
		if (err == errNone) {
			id = DmFindDatabase(0, ACCOUNT_DB_NAME);
		}
	}
	db = id != 0 ? DmOpenDatabase(0, id, dmModeReadWrite) : NULL;
	if (err != errNone) {
		if (db != NULL) {
			DmCloseDatabase(db);
		}
	} else if (db == NULL) {
		if (err == errNone) {
			err = DmGetLastErr();
		}
		if (err == errNone) {
			err = dmErrCantFind;
		}
	} else {
		Boolean replace;

		/* Replacing: the new record goes in first, then the old one is removed. */
		replace = index < DmNumRecords(db);
		n = replace ? index : dmMaxRecordIndex;
		h = pm_palm_newrec(db, &n, size);
		if (h == NULL) {
			err = DmGetLastErr();
			if (err == errNone) {
				err = memErrNotEnoughSpace;
			}
		} else {
			err = DmWrite(MemHandleLock(h), 0, rec, size);
			MemHandleUnlock(h);
			DmReleaseRecord(db, n, true);
			if (err != errNone) {
				DmRemoveRecord(db, n);
			} else if (replace) {
				clear_rec(db, (UInt16)(n + 1));
				DmRemoveRecord(db, n + 1);
			}
		}
		DmCloseDatabase(db);
	}
	MemSet(rec, size, 0);   /* the password and key */
	MemPtrFree(rec);
	return err;
}

Err
account_delete(UInt16 index)
{
	DmOpenRef db;
	LocalID id;
	Err err;

	id = DmFindDatabase(0, ACCOUNT_DB_NAME);
	db = id != 0 ? DmOpenDatabase(0, id, dmModeReadWrite) : NULL;
	if (db == NULL) {
		return dmErrCantFind;
	}
	clear_rec(db, index);
	err = DmRemoveRecord(db, index);
	DmCloseDatabase(db);
	return err;
}

/* FNV-1a of the lower-case address. */
static UInt32
address_hash(const char *address)
{
	const char *p;
	UInt32 hash;

	hash = 2166136261UL;
	for (p = address; *p != 0; p ++) {
		hash = (hash ^ (UInt8)((*p >= 'A' && *p <= 'Z') ? *p + 32 : *p))
			* 16777619UL;
	}
	return hash;
}

void
account_cache_name(const char *address, char *name)
{
	StrPrintF(name, "pMail Cache %08lx", (unsigned long)address_hash(address));
}

void
account_queue_name(const char *address, char *name)
{
	StrPrintF(name, "pMail Queue %08lx", (unsigned long)address_hash(address));
}

void
account_labels_name(const char *address, char *name)
{
	StrPrintF(name, "pMail Labels %08lx", (unsigned long)address_hash(address));
}

void
account_tickets_name(const char *address, char *name)
{
	StrPrintF(name, "pMail Tickets %08lx", (unsigned long)address_hash(address));
}

void
account_note_dhe(UInt16 index, const char *address, UInt32 t)
{
	pm_account *a;

	a = (pm_account *)pm_palm_new(sizeof *a);
	if (a == NULL) {
		return;
	}
	if (account_load(index, a) == errNone && a->stored != ACCOUNT_UNREAD
		&& StrCaselessCompare(a->address, address) == 0)
	{
		a->last_dhe = t;
		account_save(index, a);
	}
	account_wipe(a);
	MemPtrFree(a);
}

void
account_cache_delete(const char *address)
{
	char name[32];
	LocalID id;

	account_cache_name(address, name);
	id = DmFindDatabase(0, name);
	if (id != 0) {
		DmDeleteDatabase(0, id);
	}
	account_queue_name(address, name);
	id = DmFindDatabase(0, name);
	if (id != 0) {
		DmDeleteDatabase(0, id);
	}
	account_labels_name(address, name);
	id = DmFindDatabase(0, name);
	if (id != 0) {
		DmDeleteDatabase(0, id);
	}
	account_tickets_name(address, name);
	px_pair_wipe(name);
	id = DmFindDatabase(0, name);
	if (id != 0) {
		DmDeleteDatabase(0, id);
	}
}
