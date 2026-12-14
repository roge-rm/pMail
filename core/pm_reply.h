/*
 * Reply, reply all and forward: the subject, who it goes to, References
 * and the body with the original quoted or inline. Works on what the
 * view has: the header from the list, the reply fields from the
 * structure fetch (pm_imap_env, if it came) and the text loaded so far.
 * Strings are Latin-1 with LF line ends.
 */
#ifndef PM_REPLY_H
#define PM_REPLY_H

#include "pm_imap.h"

/* Most text a compose body holds (its Palm field's limit). */
#define PM_REPLY_BODY_MAX  32000UL

/* subj with prefix ("Re: ", "Fwd: ") in front, unless it starts with it already (any case). */
void pm_reply_subject(const char *subj, const char *prefix, char *out,
	unsigned long max);

/*
 * Who a reply goes to: Reply-To, else From. "" if neither came. A reply
 * to your own message (From is self) goes to its To instead.
 */
const char *pm_reply_to(const pm_imap_env *e, const char *self);

/*
 * Cc for reply all: the original's To and Cc, without self and without
 * anyone already in to, each address once. Whole addresses that fit in
 * out, comma separated. Returns how many.
 */
int pm_reply_cc(const pm_imap_env *e, const char *to, const char *self,
	char *out, unsigned long max);

/* References for a reply: the original's plus its Message-ID, the oldest dropped to fit. */
void pm_reply_refs(const pm_imap_env *e, char *out, unsigned long max);

/*
 * A reply's body: the signature block (pm_sig_text, nothing for ""), a
 * blank line, "On <date>, <who> wrote:", then text
 * with "> " in front of each line. cut says text isn't the whole
 * original. If it doesn't all fit in max (with the NUL), it's cut at a
 * line. Either way "(cut off)" ends it. Returns the length.
 */
unsigned long pm_reply_quote(char *out, unsigned long max, const char *sig, const char *date,
	const char *who, const char *text, unsigned long len, int cut);

/*
 * A forward's body: the signature block as for a reply, a blank line,
 * the "Forwarded message" block (From,
 * Date, Subject, To), the attachments' names as not included, a blank
 * line and text as it is. Cut as pm_reply_quote. Returns the length.
 */
unsigned long pm_reply_forward(char *out, unsigned long max, const char *sig,
	const pm_imap_msg *m, const pm_imap_hdr *h, const char *text,
	unsigned long len, int cut);

#endif
