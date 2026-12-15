/*
 * Changes waiting for the server, one queue per account: delete (move to
 * Trash, or expunge without one), archive (move to the archive folder,
 * All Mail on Gmail, which takes it out of the Inbox or off the label
 * it's in), \Seen set from reading or marking read and \Seen cleared
 * from marking unread, and a label added (UID COPY to the label's
 * folder, the message staying where it is), each in the folder it was
 * made in. Archive in the archive and delete in Trash do nothing.
 *
 * The queue is one record in its own pm_plat store, read whole when it's
 * opened and written whole after each change, so it outlives the app and
 * a cleared cache. Each entry has the folder and its UIDVALIDITY with the
 * UID; one whose folder has a new UIDVALIDITY is dropped unsent.
 *
 * An action goes in the queue and into the cache at once
 * (pm_queue_apply), and pm_queue_send sends what's waiting once the folder
 * is selected, before the sync. After a sync pm_queue_apply again keeps
 * what's still waiting out of the list.
 */
#ifndef PM_QUEUE_H
#define PM_QUEUE_H

#include "pm_cache.h"

#define PM_QUEUE_MAX    64
#define PM_QUEUE_TRIES  5     /* refusals of a message that's still there before it's given up */
#define PM_QUEUE_STORE  32

#define PM_Q_SEEN     1
#define PM_Q_TRASH    2
#define PM_Q_ARCHIVE  3
#define PM_Q_UNSEEN   4     /* \Seen cleared */
#define PM_Q_LABEL    5     /* copied to dest */

typedef struct {
	unsigned long uid, uidvalidity;
	unsigned char op, tries;
	char folder[PM_CACHE_NAME];
	char dest[PM_CACHE_NAME];      /* PM_Q_LABEL's label, else "" */
} pm_queue_ent;

typedef struct {
	char store[PM_QUEUE_STORE];
	int n;
	pm_queue_ent e[PM_QUEUE_MAX];
	/* The last label pm_queue_send gave up on and the server's words, "" if none; the caller clears them. */
	char lost[PM_CACHE_NAME];
	char lost_text[PM_IMAP_TEXT];
} pm_queue;

/* Read the queue from the named store. One that can't be read starts empty. */
int pm_queue_open(pm_queue *q, const char *store);

/*
 * Add a change and write the queue. The same change twice is kept once.
 * PM_Q_SEEN takes out a waiting PM_Q_UNSEEN of the same message and the
 * other way round, so the last one counts. PM_ERR_NOMEM if the queue is full.
 */
int pm_queue_add(pm_queue *q, int op, const char *folder,
	unsigned long uidvalidity, unsigned long uid);

/* Add PM_Q_LABEL: copy uid to label. The same label twice is kept once. */
int pm_queue_add_label(pm_queue *q, const char *folder, unsigned long uidvalidity,
	unsigned long uid, const char *label);

/* Entries waiting for the folder, all of them with folder NULL. */
int pm_queue_count(const pm_queue *q, const char *folder);

/*
 * Show what's waiting in the cache's current folder (named folder): deleted
 * and archived messages dropped, \Seen set or cleared, labels left as
 * they are (the message stays). Only entries with the cache's
 * UIDVALIDITY count.
 */
int pm_queue_apply(const pm_queue *q, pm_cache *c, const char *folder);

/*
 * Send the folder's entries, in the order they were made, to the server,
 * which has it selected; only those for one message if uid isn't 0. Done
 * ones go. One the server refuses goes if the message is no longer there
 * (a UID FETCH of its flags says so), else it stays for next time, up to
 * PM_QUEUE_TRIES refusals. A failed connection stops it, keeping what's
 * left, and returns the error. *sent counts the entries that went
 * through. The queue is written after. An entry given up on (refused
 * the last time, or from another UIDVALIDITY) has its message cached
 * again by the next sync, as c's pm_cache_refetch does; c may be NULL.
 * An archive on a server with no archive folder is given up on too, and
 * a refused LIST for Trash and the archive counts as a refusal. Each
 * entry is counted to pm_prog first, which can stop it (PM_ERR_CANCEL).
 */
int pm_queue_send(pm_queue *q, pm_imap *im, pm_cache *c, const char *folder,
	unsigned long uid, int *sent);

/*
 * Send what's waiting for every folder but skip, selecting each in turn
 * (select skip again after). A folder that can't be selected counts a
 * refusal on each of its entries. *sent counts what went through.
 */
int pm_queue_send_others(pm_queue *q, pm_imap *im, pm_cache *c, const char *skip,
	int *sent);

#endif
