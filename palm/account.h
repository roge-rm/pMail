/*
 * Accounts: the "pMail Accounts" database (type 'acct', creator 'RMRF'),
 * one record per account in the order they're listed.
 *
 * Record layout, big-endian:
 *   0  UInt8   version, ACCOUNT_VERSION
 *   1  UInt8   via: PM_VIA_DIRECT (TLS on the device) or PM_VIA_HELPER
 *   2  UInt16  IMAP port (993 for Gmail)
 *   4  UInt16  helper port (Pollen's 4443)
 *   6  UInt16  flags, 0 for now
 *   8  strings, each ending in a NUL, in this order: address (the IMAP
 *      user name), app password, IMAP host, helper host
 * Strings past these are skipped, so later versions can add more (SMTP
 * host, settings) at the end. An empty IMAP or helper host means the
 * default, imap.gmail.com and 192.168.250.1.
 *
 * The password is never shown or logged; wipe a loaded account with
 * account_wipe when done with it.
 */
#ifndef ACCOUNT_H
#define ACCOUNT_H

#include <PalmOS.h>
#include "pm_conn.h"
#include "pm_imap.h"

#define ACCOUNT_DB_NAME  "pMail Accounts"
#define ACCOUNT_DB_TYPE  'acct'
#define ACCOUNT_VERSION  1
#define ACCOUNT_FIXED    8   /* bytes before the strings */

#define ACCOUNT_IMAP_HOST  "imap.gmail.com"
#define ACCOUNT_IMAP_PORT  993

typedef struct {
	UInt8 via;
	UInt16 imap_port;
	UInt16 helper_port;
	UInt16 flags;
	char address[PM_IMAP_USER_MAX + 1];
	char password[PM_IMAP_USER_MAX + 1];
	char imap_host[PM_TLS_HOST_MAX];
	char helper_host[PM_TLS_HOST_MAX];
} pm_account;

/* Number of accounts, 0 if there's no database. */
UInt16 account_count(void);

/* Load account index. errNone, or dmErrIndexOutOfRange, dmErrCorruptDatabase etc. */
Err account_load(UInt16 index, pm_account *a);

/* Connection settings for the account. */
void account_conn_cfg(const pm_account *a, pm_conn_cfg *cfg);

void account_wipe(pm_account *a);

#endif
