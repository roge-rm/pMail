/* Session reuse, see pm_sess.h. */
#include "pm_sess.h"
#include "pm_plat.h"

void
pm_sess_init(pm_sess *s, pm_imap *im, int (*open)(pm_sess *s),
	void (*close)(pm_sess *s, int logout), void *ctx)
{
	s->im = im;
	s->online = 0;
	s->fresh = 0;
	s->in_open = 0;
	s->why = PM_SESS_NEW;
	s->last = s->last_sec = 0;
	s->idle_ms = PM_SESS_IDLE_MS;
	s->open = open;
	s->close = close;
	s->ctx = ctx;
	s->noops = s->reopens = s->retries = 0;
}

int
pm_sess_dropped(int err)
{
	switch (err) {
	case PM_ERR_LOST:
	case PM_ERR_TIMEOUT:
	case PM_ERR_CLOSED:
	case PM_ERR_RESET:
	case PM_ERR_H_RESET:
	case PM_ERR_IMAP_BYE:
		return 1;
	default:
		return 0;
	}
}

void
pm_sess_close(pm_sess *s, int logout)
{
	if (s->online) {
		s->close(s, logout);
		s->online = 0;
	}
}

static void
mark(pm_sess *s)
{
	s->last = pm_plat_msec();
	s->last_sec = pm_plat_time();
}

void
pm_sess_used(pm_sess *s)
{
	mark(s);
}

/*
 * Has the device slept since the session was last used? pm_plat_msec
 * stops while asleep (Palm ticks, a monotonic clock) and pm_plat_time
 * doesn't, so the wall clock runs ahead. The clock set forward looks
 * the same and costs one reconnect; set back, it doesn't count.
 */
static int
slept(const pm_sess *s)
{
	unsigned long now, ms;

	now = pm_plat_time();
	ms = pm_plat_msec() - s->last;
	if (s->last_sec == 0 || now < s->last_sec) {
		return 0;
	}
	return now - s->last_sec > ms / 1000UL + PM_SESS_SLEPT_S;
}

static int
reopen(pm_sess *s)
{
	int err;

	s->fresh = 1;
	err = s->open(s);
	if (err != PM_OK) {
		s->in_open = 1;
		return err;
	}
	s->online = 1;
	mark(s);
	return PM_OK;
}

int
pm_sess_ready(pm_sess *s)
{
	int err;

	s->fresh = 0;
	s->in_open = 0;
	s->why = PM_SESS_NEW;
	if (s->online && (s->im->err != PM_OK || s->im->bye)) {
		pm_sess_close(s, 0);
	}
	if (s->online && slept(s)) {
		/* Links like PPP over IR go down in sleep: no NOOP to wait on. */
		pm_sess_close(s, 0);
		s->why = PM_SESS_SLEPT;
		s->reopens ++;
	}
	if (s->online && !pm_plat_link_up()) {
		/* A NOOP on a dead link only waits out the timeout. */
		pm_sess_close(s, 0);
		s->why = PM_SESS_LINK;
		s->reopens ++;
	}
	if (s->online && pm_plat_msec() - s->last >= s->idle_ms) {
		s->noops ++;
		err = pm_imap_noop(s->im);
		if (err == PM_OK) {
			mark(s);
			return PM_OK;
		}
		if (err == PM_ERR_CANCEL) {
			/* Stopped: no new connection either. */
			pm_sess_close(s, 0);
			return err;
		}
		/* Gone, or answering oddly: start again either way. */
		pm_sess_close(s, 0);
		s->why = PM_SESS_IDLE;
		s->reopens ++;
	}
	if (s->online) {
		return PM_OK;
	}
	return reopen(s);
}

int
pm_sess_run(pm_sess *s, int (*op)(pm_sess *s, void *arg), void *arg, int safe)
{
	int err;

	err = pm_sess_ready(s);
	if (err != PM_OK) {
		return err;
	}
	err = op(s, arg);
	if (err != PM_OK && pm_sess_dropped(err) && safe && !s->fresh && !s->im->copied) {
		pm_sess_close(s, 0);
		s->why = PM_SESS_DROPPED;
		s->reopens ++;
		s->retries ++;
		err = reopen(s);
		if (err != PM_OK) {
			return err;
		}
		err = op(s, arg);
	}
	if (err != PM_OK && pm_sess_dropped(err)) {
		pm_sess_close(s, 0);
	} else if (s->online) {
		mark(s);
	}
	return err;
}
