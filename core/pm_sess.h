/*
 * An IMAP session kept open between actions, and opened again quietly
 * when it has gone.
 *
 * Before a session idle for idle_ms is used it gets a NOOP; if that
 * fails the session is closed and opened again. One left open while
 * the device slept, or whose link has gone down, is closed and opened
 * again without a NOOP. An action that loses
 * the connection on a session that was already open (not one just
 * opened for it) is run once more on a new session, if it's safe to
 * repeat: fetches, SELECT, LIST and the queue's moves.
 *
 * The caller gives open (connect, greeting, login, select; it sets
 * online once connected and leaves it set or closes on a failure as it
 * likes) and close (logout if asked, then drop the connection).
 */
#ifndef PM_SESS_H
#define PM_SESS_H

#include "pm_imap.h"

/*
 * NOOP before using a session idle this long. Pollen drops a session
 * after 30 minutes idle and Gmail drops idle sessions on its own terms,
 * and a NOOP over IR is about 0.3 s, so 5 minutes is cheap and catches
 * most dead sessions before an action finds one.
 */
#define PM_SESS_IDLE_MS  (5UL * 60UL * 1000UL)

/* Why the last pm_sess_ready or pm_sess_run opened a session again. */
#define PM_SESS_NEW      0   /* there was none, or it was still fine */
#define PM_SESS_IDLE     1   /* the NOOP after an idle spell failed */
#define PM_SESS_DROPPED  2   /* the connection went mid-action */
#define PM_SESS_SLEPT    3   /* the device slept since it was used */
#define PM_SESS_LINK     4   /* the link under it went down (pm_plat_link_up) */

/* Wall clock seconds ahead of pm_plat_msec that count as a sleep. */
#define PM_SESS_SLEPT_S  10UL

typedef struct pm_sess pm_sess;
struct pm_sess {
	pm_imap *im;
	int online;
	int fresh;                 /* opened by this run */
	int in_open;               /* the last error came from open */
	int why;                   /* PM_SESS_* of the last reopen */
	unsigned long last;        /* pm_plat_msec when last used */
	unsigned long last_sec;    /* pm_plat_time then */
	unsigned long idle_ms;
	int (*open)(pm_sess *s);
	void (*close)(pm_sess *s, int logout);
	void *ctx;
	unsigned long noops, reopens, retries;
};

void pm_sess_init(pm_sess *s, pm_imap *im, int (*open)(pm_sess *s),
	void (*close)(pm_sess *s, int logout), void *ctx);

/* Is err a connection that has gone (closed, reset, lost, timed out, BYE)? */
int pm_sess_dropped(int err);

/* Close the session if it's open. */
void pm_sess_close(pm_sess *s, int logout);

/*
 * A session ready to use: opened if there's none, opened again if the
 * device slept or the link went down, checked with NOOP if it has been idle and opened again
 * if that fails. PM_OK, or open's error
 * (in_open set). A NOOP stopped by the user closes the session and
 * returns PM_ERR_CANCEL without opening another.
 */
int pm_sess_ready(pm_sess *s);

/*
 * pm_sess_ready, then op. If op loses the connection on a session that
 * was already open and safe is set, a new session is opened and op runs
 * once more. Returns op's result (or open's, with in_open set). A
 * connection lost is closed; other errors leave the session as it is.
 */
int pm_sess_run(pm_sess *s, int (*op)(pm_sess *s, void *arg), void *arg,
	int safe);

/* Mark the session used now, for work done on it outside pm_sess_run. */
void pm_sess_used(pm_sess *s);

#endif
