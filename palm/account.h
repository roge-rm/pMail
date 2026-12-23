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
 *   then, version 2 and later:
 *      UInt16  body cap in KB (2, 4, 8, 16)
 *      UInt16  cache size in KB (100, 300, 1000)
 *   then, version 3 and later:
 *      UInt16  SMTP port (465 for Gmail)
 *      SMTP host, ending in a NUL
 *   then, version 4 and later, the pairing with Pollen:
 *      identity, ending in a NUL ("" for no pairing)
 *      16 bytes, the key as decoded (zeros with no pairing)
 *      UInt8   forward secrecy, PM_FS_* (Weekly by default)
 *      UInt8   0
 *      UInt32  time of the last full handshake, seconds since 1970, 0 never
 *   then, version 5 and later, with ACCOUNT_SEALED in the flags (a
 *   passphrase is set; the password above is "" and the key zeros):
 *      UInt16  length of what follows
 *      the password padded with NULs to PM_IMAP_USER_MAX + 1 bytes and the
 *      16-byte key, sealed with pm_lock_seal (kind PM_LOCK_KIND_ACCOUNT,
 *      id the address hash, so a record can't be passed off as another's)
 *   then, version 6 and later, after the sealed part if there is one:
 *      the From name and the signature, each ending in a NUL ("" for
 *      none; neither is sealed)
 * Anything past what a version knows is skipped, so later versions can add
 * more at the end. A version 1 record has the defaults, 4 and 300, and
 * version 1 and 2 records smtp.gmail.com:465. An empty IMAP, SMTP or
 * helper host means the default, imap.gmail.com, smtp.gmail.com and
 * 192.168.250.1, and a port of 0 the default port. Older versions have
 * no pairing and go through Pollen in plain TCP. A paired account goes to
 * Pollen's port 4444 whatever the helper port says.
 *
 * The session tickets for a paired account are in a store of their own,
 * "pMail Tickets" and the cache's 8 hex digits (layout in pm_pair.h).
 *
 * The password and key are never shown or logged; wipe a loaded account with
 * account_wipe when done with it.
 */
#ifndef ACCOUNT_H
#define ACCOUNT_H

#include <PalmOS.h>
#include "pm_conn.h"
#include "pm_eng.h"
#include "pm_imap.h"
#include "px.h"

#define ACCOUNT_DB_NAME  "pMail Accounts"
#define ACCOUNT_DB_TYPE  'acct'
#define ACCOUNT_VERSION  6
#define ACCOUNT_SEALED   0x0001   /* flags: the secrets are sealed */
#define ACCOUNT_FIXED    8   /* bytes before the strings */

#define ACCOUNT_IMAP_HOST  "imap.gmail.com"
#define ACCOUNT_IMAP_PORT  993
#define ACCOUNT_SMTP_HOST  "smtp.gmail.com"
#define ACCOUNT_SMTP_PORT  465

#define ACCOUNT_BODY_KB   4
#define ACCOUNT_CACHE_KB  300

/* Bytes of body fetched first and kept, and the cache budget in bytes. */
#define account_body_cap(a)      ((UInt32)(a)->body_kb * 1024UL)
#define account_cache_budget(a)  px_budget((UInt32)(a)->cache_kb * 1024UL)

typedef struct {
	UInt8 via;
	UInt16 imap_port;
	UInt16 helper_port;
	UInt16 flags;
	UInt16 body_kb;
	UInt16 cache_kb;
	UInt16 smtp_port;
	char address[PM_IMAP_USER_MAX + 1];
	char password[PM_IMAP_USER_MAX + 1];
	char imap_host[PM_TLS_HOST_MAX];
	char helper_host[PM_TLS_HOST_MAX];
	char smtp_host[PM_TLS_HOST_MAX];
	char pair_id[PM_PAIR_ID_MAX + 1];   /* "" when not paired */
	UInt8 pair_key[PM_PSK_KEY_LEN];
	char name[PM_NAME_MAX + 1];         /* the From name, "" for none */
	char sig[PM_SIG_MAX + 1];           /* the signature, "" for none */
	UInt8 fs;                           /* PM_FS_* */
	UInt32 last_dhe;
	UInt8 stored;                       /* ACCOUNT_PLAIN etc., how the secrets were read */
} pm_account;

/* How account_load found the secrets. */
#define ACCOUNT_PLAIN   0   /* in the clear */
#define ACCOUNT_KEYED   1   /* sealed with the lock's key */
#define ACCOUNT_OLDKEY  2   /* sealed with the key before a change, not finished */
#define ACCOUNT_UNREAD  3   /* sealed and locked, or damaged: no password or key */

#define account_paired(a)  ((a)->via == PM_VIA_HELPER && (a)->pair_id[0] != 0)

/* True if the account has a password, and a pairing key when it's paired. */
Boolean account_ready(const pm_account *a);

/* Number of accounts, 0 if there's no database. */
UInt16 account_count(void);

/* Load account index. errNone, or dmErrIndexOutOfRange, dmErrCorruptDatabase etc. */
Err account_load(UInt16 index, pm_account *a);

/* The account as the engine takes it (pm_eng_acct), with its store names. */
void account_eng(const pm_account *a, pm_eng_acct *e);

void account_wipe(pm_account *a);

/* A new account with the defaults: Pollen, Gmail IMAP and SMTP, 4 KB bodies, 300 KB cache. */
void account_defaults(pm_account *a);

/*
 * Write account index (an existing one, or account_count() to add at the
 * end), making the database if there is none. The secrets are sealed
 * when lock_key() gives a key. dmErrReadOnly while locked. The old record
 * is cleared once the new one is in.
 */
Err account_save(UInt16 index, const pm_account *a);

Err account_delete(UInt16 index);

/* Name of the address's cache database ("pMail Cache" and 8 hex digits). */
void account_cache_name(const char *address, char *name);

/* Name of the address's queue of changes for the server ("pMail Queue" and the same digits). */
void account_queue_name(const char *address, char *name);

/* Name of the address's folder list and open folder ("pMail Labels" and the same digits). */
void account_labels_name(const char *address, char *name);

/* Name of the address's session tickets ("pMail Tickets" and the same digits). */
void account_tickets_name(const char *address, char *name);

/*
 * Note a full handshake at time t in account index, if it's still the
 * account with this address. Errors are left; the next connect does
 * another full handshake.
 */
void account_note_dhe(UInt16 index, const char *address, UInt32 t);

/* Delete the address's cache, queue, label and ticket databases. They must not be open. */
void account_cache_delete(const char *address);

#endif
