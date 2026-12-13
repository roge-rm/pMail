/* Accounts from the "pMail Accounts" database; layout in account.h. */
#include <PalmOS.h>
#include "plat_palm.h"
#include "account.h"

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

Err
account_load(UInt16 index, pm_account *a)
{
	DmOpenRef db;
	MemHandle h;
	const UInt8 *p;
	UInt32 size, pos;
	Err err;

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
#ifdef PM_NO_DIRECT_TLS
	/* No TLS on the device in this build: a direct account goes through Pollen. */
	a->via = PM_VIA_HELPER;
#else
	if (a->via != PM_VIA_DIRECT) {
		a->via = PM_VIA_HELPER;
	}
#endif
	if (a->body_kb < 1 || a->body_kb > 28) {
		a->body_kb = ACCOUNT_BODY_KB;
	}
	if (a->cache_kb < 50) {
		a->cache_kb = ACCOUNT_CACHE_KB;
	}
	if (!pm_pair_id_ok(a->pair_id)) {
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
account_conn_cfg(const pm_account *a, pm_conn_cfg *cfg)
{
	pm_conn_cfg_default(cfg);
	cfg->via = a->via;
	if (a->helper_host[0] != 0) {
		StrCopy(cfg->helper_host, a->helper_host);
	}
	if (a->helper_port != 0) {
		cfg->helper_port = a->helper_port;
	}
	if (account_paired(a)) {
		cfg->helper_port = PM_HELPER_PSK_PORT;
		StrCopy(cfg->pair.id, a->pair_id);
		MemMove(cfg->pair.key, a->pair_key, PM_PSK_KEY_LEN);
		cfg->pair.fs = a->fs;
		cfg->pair.last_dhe = a->last_dhe;
		account_tickets_name(a->address, cfg->pair.store);
	}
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

Err
account_save(UInt16 index, const pm_account *a)
{
	DmOpenRef db;
	LocalID id;
	MemHandle h;
	UInt8 *rec;
	UInt32 size, pos;
	UInt16 n;
	Err err;
	const char *str[4];
	int i;

	str[0] = a->address;
	str[1] = a->password;
	str[2] = a->imap_host;
	str[3] = a->helper_host;
	size = ACCOUNT_FIXED + 4 + 2 + StrLen(a->smtp_host) + 1
		+ StrLen(a->pair_id) + 1 + PM_PSK_KEY_LEN + 6;
	for (i = 0; i < 4; i ++) {
		size += StrLen(str[i]) + 1;
	}
	rec = (UInt8 *)pm_palm_new(size);
	if (rec == NULL) {
		return memErrNotEnoughSpace;
	}
	rec[0] = ACCOUNT_VERSION;
	rec[1] = a->via;
	put16(rec + 2, a->imap_port);
	put16(rec + 4, a->helper_port);
	put16(rec + 6, a->flags);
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
	MemMove(rec + pos, a->pair_key, PM_PSK_KEY_LEN);
	pos += PM_PSK_KEY_LEN;
	rec[pos] = a->fs;
	rec[pos + 1] = 0;
	put16(rec + pos + 2, (UInt16)(a->last_dhe >> 16));
	put16(rec + pos + 4, (UInt16)a->last_dhe);

	err = errNone;
	id = DmFindDatabase(0, ACCOUNT_DB_NAME);
	if (id == 0) {
		err = DmCreateDatabase(0, ACCOUNT_DB_NAME, 'RMRF', ACCOUNT_DB_TYPE, false);
		if (err == errNone) {
			id = DmFindDatabase(0, ACCOUNT_DB_NAME);
		}
	}
	db = id != 0 ? DmOpenDatabase(0, id, dmModeReadWrite) : NULL;
	if (db == NULL) {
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
	if (account_load(index, a) == errNone && StrCaselessCompare(a->address, address) == 0) {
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
	pm_pair_wipe(name);
	id = DmFindDatabase(0, name);
	if (id != 0) {
		DmDeleteDatabase(0, id);
	}
}
