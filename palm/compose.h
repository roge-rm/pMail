/*
 * Compose and send: the To, Cc, Subject and body are Palm fields on the
 * ComposeForm. Ctrl-Enter sends through the account's connection path to its
 * SMTP host. A failed send keeps a draft in the "pMail Drafts" database
 * (one record per draft, with the account's address), reopened from the
 * list.
 *
 * Keys: Tab and Shift-Tab (or Enter on the one line fields) move between
 * fields, Ctrl-Enter sends, Ctrl-S saves the draft and goes on, Escape
 * cancels (and asks whether to keep what was typed as a draft).
 */
#ifndef COMPOSE_H
#define COMPOSE_H

#include <PalmOS.h>

#define COMPOSE_DB_NAME  "pMail Drafts"
#define COMPOSE_DB_TYPE  'drft'

/* Opens the compose form for the loaded mail account: a new message, or its newest draft. */
void compose_new(void);
void compose_draft(void);

/*
 * Opens the form filled in, for a reply or forward: title for the header
 * row, to, cc and subj copied, body a handle the form takes (NULL for
 * none). in_reply_to and references ("" for none) go with the message
 * and its draft. The cursor starts at the top of the body, or in To if
 * to is empty. False, with body freed, if there's no memory for the fields.
 */
Boolean compose_open(const char *title, const char *to, const char *cc, const char *subj,
	MemHandle body, const char *in_reply_to, const char *references);

/* How many drafts the address has. */
UInt16 compose_drafts(const char *address);

Boolean compose_active(void);

/* Event handler for the ComposeForm. */
Boolean compose_form_event(EventPtr e);

/* App exit: free what's held. */
void compose_stop(void);

/* During a send: drops typed keys so an Esc behind them is still seen. */
void compose_keys(void);

#endif
