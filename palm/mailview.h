/*
 * The message list and message view: the account's cached Inbox at once,
 * synced at launch and on a key, messages opened from the cache or
 * fetched, a key to switch accounts.
 */
#ifndef MAILVIEW_H
#define MAILVIEW_H

#include <PalmOS.h>
#include "account.h"

/* Starts it on account index first (the first if it's not there); false if there are no accounts. */
Boolean mail_start(UInt16 first);

/* The account shown. */
UInt16 mail_account(void);

/*
 * Connect, greeting, LOGIN and logout with the account, for setup. note
 * gets progress lines. PM_OK, or the error; server gets the server's own
 * words for a refusal (max bytes). Escape stops it (PM_ERR_CANCEL).
 */
int mail_test_login(const pm_account *a, void (*note)(const char *),
	char *server, UInt16 max);

/* True once mail_start has taken over the screen. */
Boolean mail_active(void);

Boolean mail_key(EventPtr e);

/* A pen tap; true if it was used. */
Boolean mail_pen(Coord x, Coord y);
void mail_draw(void);

/* Logs out and frees everything, at app exit. */
void mail_stop(void);

#endif
