/*
 * The signature under a new message or a reply: a "-- " line and the
 * account's signature, Latin-1 with LF line ends.
 */
#ifndef PM_SIG_H
#define PM_SIG_H

/* Most a signature holds, without the NUL. */
#define PM_SIG_MAX   200
/* Most a display name holds, without the NUL. */
#define PM_NAME_MAX  63

/* Bytes of sig without the blanks and line ends at its end. */
unsigned long pm_sig_len(const char *sig);

/*
 * A blank line, "-- " and sig into out (max bytes with the NUL), "" for an
 * empty signature or when it doesn't fit. Returns the length.
 */
unsigned long pm_sig_text(char *out, unsigned long max, const char *sig);

#endif
