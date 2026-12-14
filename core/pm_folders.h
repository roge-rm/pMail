/*
 * The account's folders and labels for the label screen, kept in their
 * own pm_plat store so the screen works offline, with the folder that was
 * open last.
 *
 * Order: INBOX, then the special ones (Starred, Sent Mail, Drafts,
 * Archive, All Mail, Spam, Trash, Important), then the others as the
 * server listed them. Names are kept as the server has them (modified UTF-7) and turned
 * into Latin-1 only to show them.
 *
 * Store: record 0 is "pMF1", the delimiter, a count, then each entry's
 * flags byte and NUL-terminated name. Record 1 is the open folder's name.
 * Both are sealed (pm_lock_rec_seal) when pm_lock_stores has a seal key,
 * and either kind reads back.
 */
#ifndef PM_FOLDERS_H
#define PM_FOLDERS_H

#include "pm_imap.h"

#define PM_FOLDERS_MAX  40

typedef struct {
	int n;
	char delim;
	pm_imap_box b[PM_FOLDERS_MAX];
} pm_folders;

/* Just INBOX, as before the first LIST. */
void pm_folders_init(pm_folders *f);

/* Put a LIST's entries in order, adding INBOX if it isn't there. */
void pm_folders_order(pm_folders *f);

/* Index of the folder with this name, -1 if it isn't there. */
int pm_folders_find(const pm_folders *f, const char *name);

/* True for INBOX in any case. */
int pm_folders_is_inbox(const char *s);

/*
 * The name to show, Latin-1: "Inbox", the last part of one of Gmail's
 * specials ("Sent Mail"), or the whole name ("Work/Projects"). flags and
 * delim as in the list.
 */
void pm_folders_show(const char *name, int flags, char delim, char *out,
	unsigned long max);

/*
 * Read the list and the open folder from the store (cur gets PM_IMAP_BOX
 * bytes, "INBOX" if none was kept). A list that can't be read is just
 * INBOX.
 */
int pm_folders_load(pm_folders *f, char *cur, const char *store);

/* Write the list, or the open folder. */
int pm_folders_save(const pm_folders *f, const char *store);
int pm_folders_save_cur(const char *cur, const char *store);

/*
 * Give the session Trash and the archive (\Archive, else All Mail) from a
 * kept list, so a session that didn't LIST needn't LIST for a delete or
 * archive; one the list doesn't have is "". Returns 0 if there's no list
 * yet (just INBOX), or on Gmail if it lacks one, and the session finds
 * them itself when it needs them.
 */
int pm_folders_specials(const pm_folders *f, pm_imap *im);

/*
 * Modified UTF-7 (RFC 3501 mailbox names) to Latin-1, NUL-terminated in
 * out (max bytes, cut to fit). Characters past Latin-1 and bad base64
 * come out as '?'.
 */
void pm_utf7_decode(const char *in, char *out, unsigned long max);

#endif
