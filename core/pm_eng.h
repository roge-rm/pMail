/*
 * The mail engine: everything the UI does with core/ that keeps state,
 * one call per thing the user does (sync, open a message, load the
 * rest, archive, send, the labels, unlock and the lock's sealing).
 *
 * It holds the account, the IMAP session, the TLS and PSK state, the
 * cache, the queue, the label list, the open message and its decoder,
 * and the random generator. On the Dana it runs in 68k; on Palm OS 5 it
 * runs in the ARM blob, and palm/px.c passes the calls across. The UI
 * reads what it needs from pm_eng_view after each call.
 *
 * Arguments are numbers and pointers to bytes (strings, buffers, lock
 * keys), so they cross to ARM as they are; the structs with numbers in
 * them (pm_eng_acct, pm_eng_view, a header) cross through pm_wire.
 *
 * The platform gives the hooks at the end. None of it is reentrant.
 */
#ifndef PM_ENG_H
#define PM_ENG_H

#include "pm_imap.h"
#include "pm_folders.h"
#include "pm_lock.h"
#include "pm_pair.h"
#include "pm_conn.h"
#include "pm_smtp.h"
#include "pm_sig.h"

#define PM_ENG_TEXT_MAX   32000UL  /* decoded text of one message */
#define PM_ENG_PAGE       40       /* headers fetched at a time */
#define PM_ENG_STORE      32       /* a store's name */
#define PM_ENG_ATT        160      /* the attachment line */
#define PM_ENG_LINE       120      /* a body fetch's line for the log */
#define PM_ENG_WHAT       16

/* An account, as the platform keeps it (palm/account.c fills it). */
typedef struct {
	char address[PM_IMAP_USER_MAX + 1];
	char password[PM_IMAP_USER_MAX + 1];
	char imap_host[PM_TLS_HOST_MAX];
	char smtp_host[PM_TLS_HOST_MAX];
	char helper_host[PM_TLS_HOST_MAX];
	char pair_id[PM_PAIR_ID_MAX + 1];      /* "" when not paired */
	unsigned char pair_key[PM_PSK_KEY_LEN];
	char name[PM_NAME_MAX + 1];            /* the From name on sent mail, "" for none */
	char sig[PM_SIG_MAX + 1];              /* the signature, "" for none */
	char cache[PM_ENG_STORE];              /* store names */
	char queue[PM_ENG_STORE];
	char labels[PM_ENG_STORE];
	char tickets[PM_ENG_STORE];
	int via;                               /* PM_VIA_* */
	int fs;                                /* PM_FS_* */
	int ready;                             /* has its password (and key when paired) */
	unsigned long imap_port, smtp_port, helper_port;
	unsigned long last_dhe;
	unsigned long body_cap, cache_budget;  /* bytes */
} pm_eng_acct;

/* What the UI shows, as of the last call. */
typedef struct {
	/* The folder open and its cache */
	char folder[PM_IMAP_BOX];
	int nhdr, nbody;
	unsigned long uidvalidity;
	int qfolder, qall;                     /* changes waiting: this folder, all */
	unsigned long exists;                  /* messages as of the last sync, 0 none yet */
	int newn;                              /* new from the last sync */

	/* The session; err_online: it was open when the last error came */
	int online, in_open, err_online, why, retries;
	unsigned long last, idle_ms;
	char what[PM_ENG_WHAT];                /* what the last error came from */

	/* The server's side */
	int im_err, selected, specials;
	unsigned long uidnext, rx;
	char allmail[PM_IMAP_BOX];
	char text[PM_IMAP_TEXT];
	char code[PM_IMAP_CODE];
	char alert[PM_IMAP_TEXT];
	char note[96];                         /* a label given up on in the last sync, else "" */

	/* The message open */
	pm_imap_hdr cur;
	int has_text, more, restart, env_have;
	unsigned long body_size, body_offset, textlen;
	char to[PM_ENV_LIST];
	char cc[PM_ENV_LIST];
	char att[PM_ENG_ATT];

	/* The label list, with what's waiting for each */
	pm_folders folders;
	int qwait[PM_FOLDERS_MAX];

	/* The last send or login test */
	int reached, test_dhe;
	char s_text[PM_SMTP_TEXT];
	char s_code[PM_SMTP_CODE];
	char s_bad[PM_SMTP_ADDR];
	char s_msgid[PM_SMTP_MSGID];
} pm_eng_view;

/* What a reply or forward starts with (pm_eng_reply). Bytes only. */
typedef struct {
	char to[PM_ENV_ADDR];
	char cc[PM_ENV_LIST * 2];
	char subj[PM_ENV_SUBJ + 8];
	char refs[PM_ENV_REFS];
	char msgid[PM_ENV_ID];
} pm_eng_reply_out;

#define PM_ENG_RE_REPLY  0
#define PM_ENG_RE_ALL    1
#define PM_ENG_RE_FWD    2

/* pm_eng_cache_op */
#define PM_ENG_CACHE_USAGE   1
#define PM_ENG_CACHE_BUDGET  2
#define PM_ENG_CACHE_CLEAR   3

extern pm_eng_view pm_eng_v;

/* The text buffer's size, PM_ENG_TEXT_MAX unless set smaller before pm_eng_start. */
extern unsigned long pm_eng_text_max;

/* Start: text gets each message's decoded text (pm_eng_text_max bytes). idle_ms 0 for the usual. */
int pm_eng_start(char *text, unsigned long idle_ms);

/* Logs out (if logout) within timeout_ms (0: the usual) and frees it all. */
void pm_eng_stop(int logout, unsigned long timeout_ms);

/* Leaving the app: all of it goes, the random generator too. */
void pm_eng_quit(void);

/* The account: its label list, cache and queue. PM_ERR_LOCKED if its cache is sealed and can't be opened. */
int pm_eng_account(const pm_eng_acct *a);

/* The account's password and key again (after an unlock), or wiped (a NULL a). */
void pm_eng_secrets(const pm_eng_acct *a);

/* Closes the session, with LOGOUT if logout, each read and write within timeout_ms (0: as it is). */
void pm_eng_close(int logout, unsigned long timeout_ms);

/* The account's cache closes (switching account, Start again). */
void pm_eng_cache_close(void);

/* A session ready to use, connecting if need be. */
int pm_eng_ready(void);

/* Fetch what's new into the cache. */
int pm_eng_sync(void);

/* Header i of the list into h. */
int pm_eng_hdr(int i, pm_imap_hdr *h);
/* Unread headers in the list, without reading them. */
int pm_eng_unread(void);
int pm_eng_has_body(unsigned long uid);

/* Message i from the cache: PM_OK, PM_ERR_NOENT if it has to be fetched (pm_eng_fetch), or an error. */
int pm_eng_open(int i);
int pm_eng_fetch(void);

/* Load the rest into what's there. */
int pm_eng_rest(void);

/* Read or unread, archive or delete (PM_Q_*), through the queue; PM_OK once it's queued. */
int pm_eng_change(int op, unsigned long uid);

/* Adds label to uid (UID COPY to it) through the queue; PM_OK once it's queued. */
int pm_eng_label(unsigned long uid, const char *label);

/* Sends what's queued for uid now, quietly: PM_OK, or what failed (it waits). */
int pm_eng_queue_now(unsigned long uid);

/* LIST again. */
int pm_eng_labels(void);

/* Open folder name from its cache. */
int pm_eng_folder(const char *name);

/* The reply fields of the open message, if there's a session. */
int pm_eng_env(void);

/* A reply or forward of the open message: out, and the body into body (max bytes); its length. */
unsigned long pm_eng_reply(int kind, pm_eng_reply_out *out, char *body, unsigned long max);

/* Storage full: the cache gives way until need bytes are free. */
int pm_eng_squeeze(unsigned long need);

/*
 * Send a message over its own connection (the direct path closes the
 * IMAP session first). tz: minutes east of UTC.
 */
int pm_eng_send(const char *to, const char *cc, const char *subj, const char *body,
	const char *irt, const char *refs, long tz);

/* Connect, log in and out with account a, for setup; server gets the server's words. */
int pm_eng_test(const pm_eng_acct *a, char *server, unsigned long max);

/* A cache that isn't open: PM_ENG_CACHE_* with budget and cap; usage gives used and budget. */
int pm_eng_cache_op(const char *name, int op, unsigned long budget, unsigned long cap,
	unsigned long *used, unsigned long *budget_out);

/* A cache and label list brought to the stores' keys (pm_eng_stores); buf pm_cache_body_buf + 32 bytes. */
int pm_eng_convert(const char *cache, const char *labels, unsigned long budget,
	unsigned long cap, unsigned char *buf, int folders);

/* The lock. Keys are pm_lock_key bytes kept by the platform. */
int pm_eng_rand(void);   /* the random generator is ready */
int pm_eng_unlock(const unsigned char rec[PM_LOCK_REC_LEN], const char *pass,
	unsigned long len, pm_lock_key *key);
int pm_eng_create(unsigned char rec[PM_LOCK_REC_LEN], unsigned long iter, const char *pass,
	unsigned long len, pm_lock_key *key);
int pm_eng_seal(const pm_lock_key *key, int kind, unsigned long id, const void *plain,
	unsigned long len, unsigned char *out);
int pm_eng_unseal(const pm_lock_key *key, int kind, unsigned long id, const unsigned char *in,
	unsigned long inlen, unsigned char *out, unsigned long *outlen);
void pm_eng_mac(const pm_lock_key *key, const unsigned char *data, unsigned long len,
	unsigned char *mac);
int pm_eng_mac_ok(const pm_lock_key *key, const unsigned char *data, unsigned long len,
	const unsigned char *mac);

/*
 * The keys: secrets (passwords, keys and tickets) sealed with secret,
 * cached records with cache, opened with open0 or open1; NULL for none.
 */
void pm_eng_stores(const pm_lock_key *secret, const pm_lock_key *cache,
	const pm_lock_key *open0, const pm_lock_key *open1, int strict);

/* Overwrites and empties a ticket store. */
void pm_eng_pair_wipe(const char *store);

/* A paired account's tickets read with from and written with the secret key. */
int pm_eng_reseal(const char *id, const unsigned char *key, const char *store,
	const pm_lock_key *from);


/* Hooks the platform gives. */

/* A line for the log; show: on the screen too when the log screen is up. */
void pm_eng_log(int show, const char *s);
/* The progress dialog's stage. */
void pm_eng_stage(const char *s);
/* Called as bytes come and go: nonzero to stop. sending: an SMTP send. */
int pm_eng_alive(int sending, unsigned long bytes);
/* Bring up the network: 0, or the platform's error. */
unsigned long pm_eng_net_open(void);
/* A full handshake on the account just now, at time t. */
void pm_eng_dhe(unsigned long t);
/* Memory for the engine (NULL if there's none) and back. */
void *pm_eng_mem(unsigned long n);
void pm_eng_mem_free(void *p);

#endif
