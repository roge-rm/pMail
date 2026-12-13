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
 * words for a refusal (max bytes). Escape, or the pen held on the
 * TestForm's Cancel, stops it (PM_ERR_CANCEL). A full handshake on a
 * paired account sets a->last_dhe.
 */
int mail_test_login(pm_account *a, void (*note)(const char *),
	char *server, UInt16 max);

/* The account shown, with its app password: for compose, which must not keep or show it. */
const pm_account *mail_acct(void);

/* A note on the list's header row (an error across the whole row when err). */
void mail_note(const char *s, Boolean err);

/*
 * For a send over its own connection: the TLS state and random for the
 * direct path, the random alone for a paired account (NULL on the plain
 * helper path). The direct path closes the IMAP
 * connection first, as there is one TLS buffer; the next fetch connects
 * again. PM_OK or the error.
 */
int mail_send_prepare(pm_tls **tls, pm_rand **rnd);

/* PSK state for a paired connection (about 6.5 KB), NULL if there's no memory; free with mail_psk_free after pm_conn_close. */
pm_conn_psk *mail_psk_new(int *err);
void mail_psk_free(pm_conn_psk **ps);

/* The account shown did a full handshake just now: keep the time. */
void mail_note_dhe(void);

/*
 * Storage is full: the cache gives way as its budget would until need
 * bytes and a little more are free. True if anything went.
 */
Boolean mail_squeeze(UInt32 need);

/* True once mail_start has taken over the screen. */
Boolean mail_active(void);

Boolean mail_key(EventPtr e);

/* A pen tap; true if it was used. */
Boolean mail_pen(Coord x, Coord y);
void mail_draw(void);

/* Logs out and frees everything, at app exit. */
void mail_stop(void);

#endif
