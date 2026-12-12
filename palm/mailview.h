/*
 * The message list and message view: the account's cached Inbox at once,
 * synced at launch and on a key, messages opened from the cache or
 * fetched, a key to switch accounts.
 */
#ifndef MAILVIEW_H
#define MAILVIEW_H

#include <PalmOS.h>

/* Starts it if there is an account; false if there's none. */
Boolean mail_start(void);

/* True once mail_start has taken over the screen. */
Boolean mail_active(void);

Boolean mail_key(EventPtr e);

/* A pen tap; true if it was used. */
Boolean mail_pen(Coord x, Coord y);
void mail_draw(void);

/* Logs out and frees everything, at app exit. */
void mail_stop(void);

#endif
