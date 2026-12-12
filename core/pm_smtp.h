/*
 * SMTP client for sending one plain text message: greeting, EHLO,
 * AUTH PLAIN, MAIL FROM, RCPT TO for each To and Cc, DATA, QUIT.
 *
 * Talks through the same pm_imap_io as pm_imap (pm_imap_io_conn for a
 * pm_conn). Each call sends one command and blocks until its reply.
 * The message is written as it's encoded, through a small buffer, so
 * nothing grows with the body. Errors are PM_ERR_* codes; the server's
 * own text is in sm->text (its enhanced status code, like "5.7.8", in
 * sm->code), and the address a failure is about in sm->bad.
 *
 * The message: Date, From, To, Cc, Subject (RFC 2047 when it isn't
 * plain ASCII), Message-ID, In-Reply-To and References when given,
 * then text/plain; charset=ISO-8859-1, quoted-printable, CR LF line ends.
 */
#ifndef PM_SMTP_H
#define PM_SMTP_H

#include "pm_imap.h"
#include "pm_rand.h"

#define PM_SMTP_RBUF   256   /* read buffer */
#define PM_SMTP_WBUF   512   /* write buffer */
#define PM_SMTP_LINE   160   /* one reply line kept, longer cut */
#define PM_SMTP_TEXT   120   /* server text kept for messages */
#define PM_SMTP_CODE   12
#define PM_SMTP_ADDR   256   /* a@b, 254 at most */
#define PM_SMTP_NAME   64    /* display name, cut */
#define PM_SMTP_MSGID  100

/* Extensions seen in the EHLO reply */
#define PM_SMTP_AUTHPLAIN  0x01UL
#define PM_SMTP_8BITMIME   0x02UL
#define PM_SMTP_PIPELINING 0x04UL
#define PM_SMTP_EHLO       0x80000000UL   /* EHLO done */

/* One address from a typed list. */
typedef struct {
	char name[PM_SMTP_NAME];   /* display name, Latin-1, "" if none */
	char addr[PM_SMTP_ADDR];
} pm_smtp_addr;

/* What to send. Strings are Latin-1 and NUL-terminated. */
typedef struct {
	const char *from;          /* the sender's address, a@b */
	const char *from_name;     /* display name, or NULL */
	const char *to;            /* address lists as typed */
	const char *cc;            /* or NULL */
	const char *subject;
	const char *body;          /* LF line ends */
	unsigned long body_len;
	const char *in_reply_to;   /* "<id@host>", or NULL */
	const char *references;    /* "<a@x> <b@y>", or NULL */
	unsigned long when;        /* seconds since 1970 UTC, 0 for now */
	long tz;                   /* minutes east of UTC for the Date header */
	pm_rand *rnd;              /* for the Message-ID; NULL uses platform entropy */
} pm_smtp_msg;

typedef struct {
	pm_imap_io io;
	unsigned char rbuf[PM_SMTP_RBUF];
	unsigned rpos, rlen;
	unsigned char wbuf[PM_SMTP_WBUF];
	unsigned wlen;
	int data;                  /* writing the message: dot-stuff lines */
	int bol;                   /* at the start of a line */
	int col;                   /* header column, for folding */
	int hw;                    /* a word written in this header */
	unsigned long caps;
	int err;                   /* sticky: the stream is unusable */
	int reply;                 /* last reply code */
	char line[PM_SMTP_LINE];
	char text[PM_SMTP_TEXT];
	char code[PM_SMTP_CODE];
	char bad[PM_SMTP_ADDR];
	char msgid[PM_SMTP_MSGID]; /* the sent message's Message-ID */
	pm_smtp_addr a;            /* scratch */
	/*
	 * Called as the message goes out, with the body bytes sent so far.
	 * Return nonzero to stop (PM_ERR_CANCEL; close the connection).
	 */
	int (*progress)(void *ctx, unsigned long bytes);
	void *pctx;
} pm_smtp;

void pm_smtp_init(pm_smtp *sm, const pm_imap_io *io);

/* Read the server's 220 greeting. */
int pm_smtp_greeting(pm_smtp *sm);

/* EHLO, then AUTH PLAIN. PM_ERR_LOGIN if the server turns it down. */
int pm_smtp_login(pm_smtp *sm, const char *user, const char *pass);

/*
 * Check the addresses, then MAIL FROM, RCPT TO for each To and Cc
 * address, DATA and the message. sm->msgid gets its Message-ID.
 */
int pm_smtp_send(pm_smtp *sm, const pm_smtp_msg *m);

int pm_smtp_quit(pm_smtp *sm);

/*
 * Next address from a typed list at *p: commas or semicolons between
 * addresses, each "Name <a@b>", "\"Last, First\" <a@b>" or a@b. *p
 * moves past it. Returns 1 with a filled, 0 at the end of the list, or
 * PM_ERR_NOAT or PM_ERR_ADDR with the bad text in a->addr (cut to fit).
 */
int pm_smtp_addr_next(const char **p, pm_smtp_addr *a);

/*
 * Check a typed list: *count gets how many addresses it has. On a bad
 * one, returns its error with the text in bad (PM_SMTP_ADDR bytes).
 */
int pm_smtp_addr_check(const char *list, int *count, char *bad);

#endif
