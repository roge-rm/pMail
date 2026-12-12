/*
 * The milestone 3 test screen: logs in with the first account, lists
 * the newest Inbox headers and opens a message. Milestone 4's message
 * list and view replace it.
 */
#ifndef MAILVIEW_H
#define MAILVIEW_H

#include <PalmOS.h>

/* Starts it if there is an account; false if there's none. */
Boolean mail_start(void);

/* True once mail_start has taken over the screen. */
Boolean mail_active(void);

Boolean mail_key(EventPtr e);
void mail_draw(void);

/* Logs out and frees everything, at app exit. */
void mail_stop(void);

#endif
