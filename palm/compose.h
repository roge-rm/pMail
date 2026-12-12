/*
 * Compose and send: the To, Cc, Subject and body are Palm fields on the
 * ComposeForm. Ctrl-S sends through the account's connection path to its
 * SMTP host. A failed send keeps a draft in the "pMail Drafts" database
 * (one record per draft, with the account's address), reopened from the
 * list.
 *
 * Keys: Tab and Shift-Tab (or Enter on the one line fields) move between
 * fields, Ctrl-S or Ctrl-Enter sends, Escape cancels (and asks whether to
 * keep what was typed as a draft).
 */
#ifndef COMPOSE_H
#define COMPOSE_H

#include <PalmOS.h>

#define COMPOSE_DB_NAME  "pMail Drafts"
#define COMPOSE_DB_TYPE  'drft'

/* Opens the compose form for the loaded mail account: a new message, or its newest draft. */
void compose_new(void);
void compose_draft(void);

/* How many drafts the address has. */
UInt16 compose_drafts(const char *address);

Boolean compose_active(void);

/* Event handler for the ComposeForm. */
Boolean compose_form_event(EventPtr e);

/* App exit: free what's held. */
void compose_stop(void);

#endif
