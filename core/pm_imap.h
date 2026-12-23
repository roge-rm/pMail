/*
 * IMAP4rev1 client for reading mail: greeting, login, SELECT, a page of
 * headers newest first, a message's structure and a text part's body.
 *
 * Each call sends one command and blocks until its tagged reply, reading
 * through pm_imap_io (pm_conn on a device, a recorded transcript in the
 * tests). Fixed buffers only; literals are read in pieces as they come.
 * Errors are PM_ERR_* codes; the server's own text, if any, is in
 * im->text (and its [CODE] in im->code), an [ALERT] in im->alert.
 */
#ifndef PM_IMAP_H
#define PM_IMAP_H

#include "pm_conn.h"
#include "pm_mime.h"

/* Byte source and sink under the client. read returns > 0 or an error. */
typedef struct {
	long (*read)(void *ctx, void *buf, unsigned long len);
	int (*write)(void *ctx, const void *buf, unsigned long len);
	int (*flush)(void *ctx);
	void *ctx;
} pm_imap_io;

/* An io that reads and writes an open pm_conn. */
void pm_imap_io_conn(pm_imap_io *io, pm_conn *c);

#define PM_IMAP_RBUF   256   /* read buffer */
#define PM_IMAP_TOK    128   /* atoms and strings kept, longer cut */
#define PM_IMAP_CMD    384   /* one command line */
#define PM_IMAP_TEXT   120   /* server text kept for messages */
#define PM_IMAP_CODE   24
#define PM_IMAP_USER_MAX 100 /* longest user name or password */
#define PM_IMAP_BOX    48    /* mailbox names kept, longer ones skipped */

/* Capabilities seen */
#define PM_CAP_IMAP4REV1  0x01UL
#define PM_CAP_LOGINDIS   0x02UL
#define PM_CAP_AUTHPLAIN  0x04UL
#define PM_CAP_SASLIR     0x08UL
#define PM_CAP_GMAIL      0x20UL   /* X-GM-EXT-1 */
#define PM_CAP_UIDPLUS    0x40UL
#define PM_CAP_MOVE       0x100UL
#define PM_CAP_SPECIALUSE 0x200UL
#define PM_CAP_LISTEXT    0x400UL  /* LIST-EXTENDED */
#define PM_CAP_KNOWN      0x80000000UL

/*
 * A mailbox from LIST: its name as the server has it (modified UTF-7) and
 * which special one it is, if any.
 */
#define PM_BOX_TRASH     0x01
#define PM_BOX_ALL       0x02
#define PM_BOX_SENT      0x04
#define PM_BOX_DRAFTS    0x08
#define PM_BOX_JUNK      0x10
#define PM_BOX_FLAGGED   0x20
#define PM_BOX_IMPORTANT 0x40
#define PM_BOX_ARCHIVE   0x80

typedef struct {
	char name[PM_IMAP_BOX];
	unsigned char flags;           /* PM_BOX_* */
} pm_imap_box;

/* One list entry, fields cut to fit. */
#define PM_IMAP_FROM   40
#define PM_IMAP_SUBJ   80
#define PM_IMAP_DATE   12

#define PM_IMAP_SEEN      0x01
#define PM_IMAP_ANSWERED  0x02
#define PM_IMAP_FLAGGED   0x04
#define PM_IMAP_DELETED   0x08

typedef struct {
	unsigned long seq, uid, size;
	unsigned long when;            /* seconds since 1970 UTC, 0 if unknown */
	unsigned char flags;
	char from[PM_IMAP_FROM];       /* display name, Latin-1 */
	char subject[PM_IMAP_SUBJ];
	char date[PM_IMAP_DATE];       /* "9 Dec 2026", sender's day */
} pm_imap_hdr;

/* One message's flags, from pm_imap_flags. */
typedef struct {
	unsigned long uid;
	unsigned char flags;
} pm_imap_flag;

/* A leaf part from BODYSTRUCTURE. */
#define PM_IMAP_PARTS  12
#define PM_IMAP_SECT   16
#define PM_IMAP_NAME   40

typedef struct {
	char section[PM_IMAP_SECT];    /* "1", "2.1" */
	char type[12];                 /* lower case, cut */
	char subtype[16];
	char name[PM_IMAP_NAME];       /* file name, Latin-1, "" if none */
	unsigned long size;            /* bytes as sent (encoded) */
	unsigned char cs;              /* PM_CS_* */
	unsigned char enc;             /* PM_TE_* */
	unsigned char attach;          /* disposition attachment, or a named non-text part */
} pm_imap_part;

/*
 * What a reply or forward needs from the original's header, fetched with
 * its structure. Values are decoded to Latin-1 and cut to fit: a longer
 * Message-ID is dropped, References keeps its newest IDs, an address list
 * keeps the whole addresses that fit.
 */
#define PM_ENV_ID    100
#define PM_ENV_REFS  400
#define PM_ENV_ADDR  128   /* From, Reply-To */
#define PM_ENV_LIST  256   /* To, Cc */
#define PM_ENV_DATE  40
#define PM_ENV_SUBJ  160
#define PM_ENV_FIELDS 8

typedef struct {
	int have;                      /* 1 once fetched */
	char msgid[PM_ENV_ID];         /* "<id@host>" */
	char refs[PM_ENV_REFS];        /* "<a@x> <b@y>" */
	char from[PM_ENV_ADDR];
	char replyto[PM_ENV_ADDR];
	char to[PM_ENV_LIST];
	char cc[PM_ENV_LIST];
	char date[PM_ENV_DATE];
	char subject[PM_ENV_SUBJ];
} pm_imap_env;

/* Value f (0 to PM_ENV_FIELDS - 1) of e; *max is its size. */
char *pm_imap_env_field(pm_imap_env *e, int f, unsigned *max);

/* Scanner state while the header comes in. */
typedef struct {
	int st, field, nlen, over;
	char name[12];
	unsigned len;
} pm_envscan;

typedef struct {
	unsigned long uid;
	pm_imap_env env;
	int nparts;
	int dropped;                   /* leaves past PM_IMAP_PARTS */
	int text;                      /* part to show, -1 if none */
	int text_html;                 /* it's text/html */
	pm_imap_part part[PM_IMAP_PARTS];
} pm_imap_msg;

/*
 * A body being read in pieces. Keep it between calls to "load the
 * rest": decoding carries on where it left off.
 */
typedef struct {
	unsigned long uid;
	char section[PM_IMAP_SECT];
	unsigned long size;            /* part size, from BODYSTRUCTURE */
	unsigned long offset;          /* bytes as sent read so far */
	int more;                      /* there's more past offset */
	pm_textdec dec;
} pm_imap_body;

typedef struct {
	pm_imap_io io;
	unsigned char rbuf[PM_IMAP_RBUF];
	unsigned rpos, rlen;
	unsigned long tagn;
	char tag[12];
	/* lexer */
	int tt;
	char tok[PM_IMAP_TOK];
	unsigned long toklen;          /* full length; tok is cut */
	unsigned long lit;             /* literal bytes still unread */
	/* state */
	unsigned long caps;
	unsigned long exists, recent, uidvalidity, uidnext;
	int selected;
	int bye;
	int err;                       /* sticky: the stream is unusable */
	char text[PM_IMAP_TEXT];
	char code[PM_IMAP_CODE];
	char alert[PM_IMAP_TEXT];
	char cmd[PM_IMAP_CMD];
	unsigned long cmdlen;
	/* what the current command collects */
	int mode;
	void *dst;
	unsigned long lo, hi, n;
	char *obuf;                    /* body text out */
	unsigned long omax, olen, fed, litlen;
	int stopped;
	unsigned long over;            /* entries past the room given */
	unsigned long expect;          /* headers a fetch should bring, for pm_prog; 0 if not known */
	pm_imap_hdr oh;                /* the entry being read past it */
	/* Trash and where archive goes, once pm_imap_specials has run; "" for none */
	int specials;
	int copied;                    /* a COPY went out and its move isn't done */
	char trash[PM_IMAP_BOX];
	char allmail[PM_IMAP_BOX];     /* \Archive, else \All (Gmail's All Mail) */
	unsigned char trash_how, arch_how;   /* how they were found, the better one kept */
	int list_refused;              /* not Gmail and LIST was refused: not asked again */
	char delim;                    /* from the last LIST */
	pm_hdrscan hs;
	pm_envscan es;
	/*
	 * Called as data comes in, with the bytes read so far for this
	 * command. Return nonzero to stop (the call returns PM_ERR_CANCEL
	 * and the connection has to be closed).
	 */
	int (*progress)(void *ctx, unsigned long bytes);
	void *pctx;
	unsigned long rx;
} pm_imap;

void pm_imap_init(pm_imap *im, const pm_imap_io *io);

/* Read the server's greeting. PM_ERR_IMAP_BYE if it turned us away. */
int pm_imap_greeting(pm_imap *im);

/*
 * Log in: LOGIN with quoted user and password, or AUTHENTICATE PLAIN if
 * the server has LOGINDISABLED or the password can't be quoted. Asks
 * for CAPABILITY first if the greeting didn't give it.
 */
int pm_imap_login(pm_imap *im, const char *user, const char *pass);

/* SELECT a mailbox; fills exists, uidvalidity and uidnext. */
int pm_imap_select(pm_imap *im, const char *mailbox);

/*
 * Headers for messages top down to top - max + 1 (sequence numbers,
 * top 0 for the newest), newest first. *n gets how many were filled.
 */
int pm_imap_headers(pm_imap *im, unsigned long top, pm_imap_hdr *h,
	int max, int *n);

/*
 * Headers of the messages with a UID of from_uid or more (UID FETCH
 * from_uid:*), newest first, at most max of them (the newest if there
 * are more; *over counts those left out). The seq fields are 0.
 */
int pm_imap_headers_uid(pm_imap *im, unsigned long from_uid, pm_imap_hdr *h,
	int max, int *n, unsigned long *over);

/*
 * Flags of the messages with a UID from lo to hi (UID FETCH lo:hi FLAGS),
 * in the server's order, at most max of them. *n gets how many were
 * stored and *over how many more came. A message that is gone isn't in
 * the answer.
 */
int pm_imap_flags(pm_imap *im, unsigned long lo, unsigned long hi,
	pm_imap_flag *f, int max, int *n, unsigned long *over);

/* BODYSTRUCTURE of a message, and the part to show picked, with m->env. */
int pm_imap_structure(pm_imap *im, unsigned long uid, pm_imap_msg *m);

/*
 * The header fields a reply needs (Message-ID, References, From,
 * Reply-To, To, Cc, Date, Subject) on their own, for a message whose
 * structure came from somewhere else. pm_imap_structure gets them too.
 */
int pm_imap_envelope(pm_imap *im, unsigned long uid, pm_imap_env *env);

/* Start reading part (index into m->part, usually m->text) of the message. */
void pm_imap_body_init(pm_imap_body *b, const pm_imap_msg *m, int part);

/*
 * Fetch up to cap bytes of the part from where the last call stopped
 * and decode them into out (max bytes, NUL-terminated). *len gets the
 * text length; b->more says if there's more to load. Stops early if
 * out fills, and the next call starts from there.
 */
int pm_imap_body_fetch(pm_imap *im, pm_imap_body *b, unsigned long cap,
	char *out, unsigned long max, unsigned long *len);

/* Set \Seen on a message (UID STORE), as opening it should. */
int pm_imap_seen(pm_imap *im, unsigned long uid);

/* Clear \Seen, to mark it unread. */
int pm_imap_unseen(pm_imap *im, unsigned long uid);

/*
 * Find Trash and the archive with one LIST, into im->trash and im->allmail.
 * LIST (SPECIAL-USE) when the server has LIST-EXTENDED and SPECIAL-USE,
 * else a plain LIST of everything. Trash is the \Trash one, else one named
 * Trash, Deleted Items or Deleted Messages (any case, at the top or under
 * INBOX). The archive is the \Archive one, else the \All one. One not found
 * is "", or on Gmail (X-GM-EXT-1) [Gmail]/Trash or [Gmail]/All Mail, which
 * Gmail also gets when LIST is refused; elsewhere a refused LIST is
 * returned, and again at once for the rest of the session. Not on Gmail,
 * a LIST (SPECIAL-USE) with no \Trash is followed by a plain LIST for one
 * by name. Runs once a session; later calls return at once.
 */
int pm_imap_specials(pm_imap *im);

/* Is name Trash, Deleted Items or Deleted Messages (any case), at the top or under INBOX? */
int pm_imap_trash_name(const char *name, char delim);

/*
 * List every mailbox (LIST "" "*", with RETURN (SPECIAL-USE) when the
 * server has LIST-EXTENDED and SPECIAL-USE) into b, at most max, in the
 * server's order. \Noselect and \NonExistent ones and names of
 * PM_IMAP_BOX bytes or more are left out. When b is full, INBOX and the
 * special ones take the places of the last others. *delim gets the
 * hierarchy delimiter ('/' if the server gave none). Trash and the archive
 * are set as by pm_imap_specials, so it doesn't need to LIST again, and a
 * Trash found by its name gets PM_BOX_TRASH in b.
 */
int pm_imap_list(pm_imap *im, pm_imap_box *b, int max, int *n, char *delim);

/*
 * Move a message from the selected mailbox to another: UID MOVE if the
 * server has MOVE, else UID COPY, \Deleted and UID EXPUNGE (only with
 * UIDPLUS; without it the message is left marked \Deleted). Servers answer
 * OK for a UID that's gone.
 */
int pm_imap_move(pm_imap *im, unsigned long uid, const char *mailbox);

/*
 * Copy a message from the selected mailbox to another with UID COPY,
 * leaving it where it is. On Gmail that adds the label.
 */
int pm_imap_copy(pm_imap *im, unsigned long uid, const char *mailbox);

/*
 * Delete: move to Trash, or with no Trash, \Deleted and UID EXPUNGE.
 * Without UIDPLUS, UID SEARCH DELETED and EXPUNGE only if this is the only
 * \Deleted message, else it's left marked (PM_OK all the same).
 * Archive: move to the archive, out of the Inbox; PM_ERR_PARAM if the
 * server has none.
 */
int pm_imap_trash(pm_imap *im, unsigned long uid);
int pm_imap_archive(pm_imap *im, unsigned long uid);

/* NOOP, to see the session is still there (EXISTS and the like are taken in). */
int pm_imap_noop(pm_imap *im);

int pm_imap_logout(pm_imap *im);

/* Exposed for tests. */

/* IMAP quoted string of s into out. 0 if s can't be quoted or won't fit. */
int pm_imap_quote(const char *s, char *out, unsigned long max);

#endif
