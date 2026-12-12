/* Accounts from the "pMail Accounts" database; layout in account.h. */
#include <PalmOS.h>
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
	if (size >= ACCOUNT_FIXED && p[0] == ACCOUNT_VERSION) {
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
	if (a->via != PM_VIA_DIRECT) {
		a->via = PM_VIA_HELPER;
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
}

void
account_wipe(pm_account *a)
{
	MemSet(a, sizeof *a, 0);
}
