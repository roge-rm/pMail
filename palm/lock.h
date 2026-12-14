/*
 * The app lock (core/pm_lock.h on the Palm): the "pMail Lock" database,
 * the lock form at launch and after the Dana sleeps, and the passphrase
 * forms Settings opens.
 *
 * "pMail Lock" (type 'lock', creator 'RMRF') has one record: the 37-byte
 * lock record (pm_lock_write), a byte of flags (1 while a change is
 * finishing, 2 for Encrypt the cache, 4 while the caches may not all be
 * converted to it, 8 while the accounts and tickets may not all be), a
 * byte with the minutes idle before it locks (0 for never), and while a
 * change finishes the key from before it sealed with the new one (kind
 * PM_LOCK_KIND_KEY, id 0, 60 bytes). No database, or one with no record,
 * means no passphrase.
 *
 * Once nothing is pending, plain records where sealed ones belong are
 * refused: an account without its secrets sealed reads as having no
 * password or key, and with Encrypt the cache on the cache treats plain
 * records as missing (pm_lock_stores.strict).
 *
 * With a passphrase set, account_save seals each account's password and
 * pairing key, and the ticket stores are sealed (pm_pair's seal). The key
 * is kept only while unlocked, and wiped with the passwords held in
 * memory when the Dana goes to sleep, after the minutes idle and at exit.
 * With Encrypt the cache on, pm_lock_stores seals each account's cache
 * and label list too. Turning it on or off, a change and Remove convert
 * them in the progress dialog, record by record; one cut short finishes
 * at the next unlock or when Settings opens.
 */
#ifndef LOCK_H
#define LOCK_H

#include <PalmOS.h>
#include "pm_lock.h"

#define LOCK_DB_NAME  "pMail Lock"
#define LOCK_DB_TYPE  'lock'

/* At launch: reads the lock record and asks to hear about sleep. */
void lock_init(void);

/* At exit, after mail has stopped: wipes the key and stops listening. */
void lock_stop(void);

/* A passphrase is set. */
Boolean lock_on(void);

/* An account record with its secrets plain is fine: no lock, or sealing them isn't finished. */
Boolean lock_plain_ok(void);

/* The lock form is due: at launch with a passphrase, and after a sleep. */
Boolean lock_due(void);

/*
 * The lock form over whatever is showing, until the right passphrase or
 * Start again. False if pMail is being left (the launcher, say) instead.
 */
Boolean lock_run(void);

/* The key new secrets are sealed with, NULL to keep them plain. */
const pm_lock_key *lock_key(void);

/* Keys to open sealed secrets with: 0 the lock's, 1 the one before a change. NULL if none. */
const pm_lock_key *lock_open_key(int n);

/* True while locked: nothing with secrets may be written. */
Boolean lock_blocked(void);

/* True if the engine's random numbers for sealing are ready. */
Boolean lock_rnd(void);

/*
 * From Settings: set or change the passphrase, or remove it, in a form
 * over the current one. True if something changed.
 */
Boolean lock_settings(Boolean remove);

/* Encrypt the cache is on. */
Boolean lock_cache_on(void);

/* Turns Encrypt the cache on or off and converts the caches. False if they aren't all done. */
Boolean lock_cache_set(Boolean on);

/* Finishes a conversion of the caches cut short; mail must be stopped. */
void lock_cache_finish(void);

/* Minutes idle before it locks, 0 for never, and setting it. */
UInt8 lock_idle(void);
void lock_idle_set(UInt8 min);

/* A key or pen event: the idle time starts again. */
void lock_input(void);

/* The event wait (ticks, evtWaitForever) cut short to when the idle lock is due. */
Int32 lock_idle_wait(Int32 wait);

/* Locks if the idle time has run out; the lock form shows next as after a sleep. */
void lock_idle_check(void);

/* Logs what the lock form at launch cost and the last cache conversion, once the log is open. */
void lock_log(void);

#endif
