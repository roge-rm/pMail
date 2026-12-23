/*
 * The mail engine (see pm_eng.h): the IMAP session kept open between
 * actions (pm_sess), the cache, the queue of changes and the label list
 * for the account shown, the message open with its decoder for "load
 * the rest", sends over their own connection, and the lock's work.
 *
 * Lines for the log go out through pm_eng_log, the progress dialog's
 * stages through pm_eng_stage. An op that fails leaves what it was doing
 * in pm_eng_v.what and the server's words in pm_eng_v.text and the rest;
 * the UI says it.
 */
#include <stdarg.h>
#include <string.h>
#include "pm_eng.h"
#include "pm_cache.h"
#include "pm_err.h"
#include "pm_plat.h"
#include "pm_queue.h"
#include "pm_rand.h"
#include "pm_reply.h"
#include "pm_sess.h"
#include "pm_util.h"

#define TIMEOUT_MS   30000UL
#define LOG_LINE     200

typedef struct {
	pm_eng_acct acct;
	pm_conn conn;
	pm_imap im;
	pm_cache cache;
	pm_queue queue;                 /* changes waiting for the server */
	pm_folders folders;
	char folder[PM_IMAP_BOX];       /* open, as the server names it */
	pm_imap_hdr hdr[PM_ENG_PAGE];   /* scratch for a sync */
	pm_imap_hdr rowh;
	pm_imap_msg msg;
	pm_imap_body body;
	pm_imap_body body0;             /* body before "load the rest", to run it again */
} eng_state;

/* A send's or a login test's own connection. */
typedef struct {
	pm_conn conn;
	union {
		pm_smtp sm;
		pm_imap im;
	} u;
} eng_side;

pm_eng_view pm_eng_v;
unsigned long pm_eng_text_max = PM_ENG_TEXT_MAX;

static eng_state *ms;
static char *text;
static unsigned long textlen;
static pm_sess sess;
static pm_rand *rnd;
static pm_conn_psk *cps;        /* the IMAP connection's paired link, while it's open */
#ifndef PM_NO_DIRECT_TLS
static pm_tls *tls;
static unsigned char *tlsbuf;
static pm_tls_session *tsess;   /* [0] IMAP, [1] SMTP: offered on the next connect */
#endif
static int cache_ok, labels_due, body_restart, was_online, active;
static unsigned long read_ms, sync_t0, ms_struct, rest_from;
static pm_imap_io conn_io;
static char body_line[PM_ENG_LINE];

/* The stores' keys and the secrets' key (pm_eng_stores). */
static const pm_lock_key *secret_key;

/* Text */

static void
put_ul(char **p, char *end, unsigned long v, unsigned base, int width)
{
	char d[12];
	int n;

	n = 0;
	do {
		d[n ++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v != 0 && n < 12);
	while (n < width && n < 12) {
		d[n ++] = '0';
	}
	while (n > 0 && *p < end) {
		*(*p) ++ = d[-- n];
	}
}

/*
 * A small printf: %s, %ld, %lu, %lx, %d, %c, %% and %M, milliseconds
 * (unsigned long) as seconds with three decimals.
 */
static void
vfmt(char *out, unsigned long max, const char *f, va_list ap)
{
	char *p, *end;
	const char *s;
	unsigned long u;
	long l;

	p = out;
	end = out + max - 1;
	for (; *f != 0 && p < end; f ++) {
		if (*f != '%') {
			*p ++ = *f;
			continue;
		}
		f ++;
		if (*f == 'l') {
			f ++;
			if (*f == 'd') {
				l = va_arg(ap, long);
				if (l < 0) {
					*p ++ = '-';
					u = (unsigned long)-l;
				} else {
					u = (unsigned long)l;
				}
				put_ul(&p, end, u, 10, 1);
			} else {
				put_ul(&p, end, va_arg(ap, unsigned long), *f == 'x' ? 16 : 10, 1);
			}
		} else if (*f == 'd') {
			l = va_arg(ap, int);
			if (l < 0) {
				*p ++ = '-';
				l = -l;
			}
			put_ul(&p, end, (unsigned long)l, 10, 1);
		} else if (*f == 'M') {
			u = va_arg(ap, unsigned long);
			put_ul(&p, end, u / 1000, 10, 1);
			if (p < end) {
				*p ++ = '.';
			}
			put_ul(&p, end, u % 1000, 10, 3);
		} else if (*f == 's') {
			s = va_arg(ap, const char *);
			while (*s != 0 && p < end) {
				*p ++ = *s ++;
			}
		} else if (*f == 'c') {
			*p ++ = (char)va_arg(ap, int);
		} else if (*f == '%') {
			*p ++ = '%';
		} else if (*f == 0) {
			break;
		}
	}
	*p = 0;
}

static void
fmt(char *out, unsigned long max, const char *f, ...)
{
	va_list ap;

	va_start(ap, f);
	vfmt(out, max, f, ap);
	va_end(ap);
}

/* A line for the log; show: on the log screen too. */
static void
say(int show, const char *f, ...)
{
	char s[LOG_LINE];
	va_list ap;

	va_start(ap, f);
	vfmt(s, sizeof s, f, ap);
	va_end(ap);
	pm_eng_log(show, s);
}

static void
what(const char *w)
{
	pm_strcut(pm_eng_v.what, w, sizeof pm_eng_v.what);
}

/* The view */

static void
view_counts(void)
{
	pm_eng_view *v = &pm_eng_v;
	int i;

	if (ms == NULL) {
		return;
	}
	pm_strcut(v->folder, ms->folder, sizeof v->folder);
	v->nhdr = cache_ok ? pm_cache_count(&ms->cache) : 0;
	v->nbody = cache_ok ? pm_cache_body_count(&ms->cache) : 0;
	v->uidvalidity = cache_ok ? pm_cache_uidvalidity(&ms->cache) : 0;
	v->qfolder = pm_queue_count(&ms->queue, ms->folder);
	v->qall = pm_queue_count(&ms->queue, NULL);
	v->online = sess.online;
	v->in_open = sess.in_open;
	v->why = sess.why;
	v->retries = (int)sess.retries;
	v->last = sess.last;
	v->idle_ms = sess.idle_ms;
	v->im_err = ms->im.err;
	v->selected = ms->im.selected;
	v->specials = ms->im.specials;
	v->uidnext = ms->im.uidnext;
	v->rx = ms->im.rx;
	pm_strcut(v->allmail, ms->im.allmail, sizeof v->allmail);
	pm_strcut(v->text, ms->im.text, sizeof v->text);
	pm_strcut(v->code, ms->im.code, sizeof v->code);
	pm_strcut(v->alert, ms->im.alert, sizeof v->alert);
	v->note[0] = 0;
	if (ms->queue.lost[0] != 0) {
		fmt(v->note, sizeof v->note, "Couldn't add label %s: %s", ms->queue.lost,
			ms->queue.lost_text);
	}
	v->has_text = ms->msg.text >= 0;
	v->more = ms->body.more;
	v->restart = body_restart;
	v->env_have = ms->msg.env.have;
	v->body_size = ms->body.size;
	v->body_offset = ms->body.offset;
	v->textlen = textlen;
	pm_strcut(v->to, ms->msg.env.to, sizeof v->to);
	pm_strcut(v->cc, ms->msg.env.cc, sizeof v->cc);
	memcpy(&v->folders, &ms->folders, sizeof v->folders);
	for (i = 0; i < PM_FOLDERS_MAX; i ++) {
		v->qwait[i] = i < ms->folders.n ? pm_queue_count(&ms->queue, ms->folders.b[i].name) : 0;
	}
}

/* Memory */

static void
wipe_free(void *p, unsigned long n)
{
	if (p != NULL) {
		memset(p, 0, n);
		pm_eng_mem_free(p);
	}
}

static int
rnd_alloc(void)
{
	int err;

	if (rnd != NULL) {
		return PM_OK;
	}
	rnd = (pm_rand *)pm_eng_mem(sizeof *rnd);
	if (rnd == NULL) {
		return PM_ERR_NOMEM;
	}
	memset(rnd, 0, sizeof *rnd);
	err = pm_rand_init(rnd);
	if (err != PM_OK) {
		wipe_free(rnd, sizeof *rnd);
		rnd = NULL;
	}
	pm_lock_stores.rnd = rnd;
	return err;
}

/* The PSK state for a paired connection (about 6.5 KB), NULL if it can't be had. */
static pm_conn_psk *
psk_new(int *err)
{
	pm_conn_psk *ps;

	*err = rnd_alloc();
	if (*err != PM_OK) {
		return NULL;
	}
	ps = (pm_conn_psk *)pm_eng_mem(sizeof *ps);
	if (ps == NULL) {
		*err = PM_ERR_NOMEM;
		return NULL;
	}
	memset(ps, 0, sizeof *ps);
	return ps;
}

static void
psk_free(pm_conn_psk **ps)
{
	wipe_free(*ps, sizeof **ps);
	*ps = NULL;
}

#ifdef PM_NO_DIRECT_TLS
static void
tls_free(void)
{
}
#else
static void tls_free(void);

/* The TLS state for the direct path. PM_OK, or what failed, with nothing left allocated. */
static int
tls_alloc(void)
{
	int err;

	tls = (pm_tls *)pm_eng_mem(sizeof *tls);
	tlsbuf = (unsigned char *)pm_eng_mem(PM_TLS_BUFSIZE);
	if (tsess == NULL) {
		tsess = (pm_tls_session *)pm_eng_mem(2 * sizeof *tsess);
		if (tsess != NULL) {
			memset(tsess, 0, 2 * sizeof *tsess);
		}
	}
	if (tls == NULL || tlsbuf == NULL || tsess == NULL) {
		tls_free();
		return PM_ERR_NOMEM;
	}
	err = rnd_alloc();
	if (err != PM_OK) {
		tls_free();
	}
	return err;
}

static void
tls_free(void)
{
	wipe_free(tlsbuf, PM_TLS_BUFSIZE);
	wipe_free(tls, sizeof *tls);   /* holds the session keys */
	tlsbuf = NULL;
	tls = NULL;
}

static void
tls_reset(void)
{
	if (tls != NULL) {
		pm_tls_init(tls, tlsbuf, PM_TLS_BUFSIZE);
	}
}
#endif

/* A connection for the account: the direct path's TLS, and the session to resume (which: 0 IMAP, 1 SMTP). */
static void
conn_setup(pm_conn *c, const pm_conn_cfg *cfg, pm_conn_psk *ps, int which)
{
	pm_conn_init(c, cfg, NULL, rnd);
#ifndef PM_NO_DIRECT_TLS
	if (cfg->via == PM_VIA_DIRECT) {
		tls_reset();
		c->tls = tls;
		pm_conn_set_session(c, tsess != NULL ? &tsess[which] : NULL);
	}
#else
	(void)which;
#endif
	pm_conn_set_psk(c, ps);
}

static void
conn_cfg(const pm_eng_acct *a, pm_conn_cfg *cfg)
{
	pm_conn_cfg_default(cfg);
	cfg->via = a->via;
	if (a->helper_host[0] != 0) {
		pm_strcut(cfg->helper_host, a->helper_host, sizeof cfg->helper_host);
	}
	if (a->helper_port != 0) {
		cfg->helper_port = (unsigned short)a->helper_port;
	}
	if (a->via == PM_VIA_HELPER && a->pair_id[0] != 0) {
		cfg->helper_port = PM_HELPER_PSK_PORT;
		pm_strcut(cfg->pair.id, a->pair_id, sizeof cfg->pair.id);
		memcpy(cfg->pair.key, a->pair_key, PM_PSK_KEY_LEN);
		cfg->pair.fs = a->fs;
		cfg->pair.last_dhe = a->last_dhe;
		pm_strcut(cfg->pair.store, a->tickets, sizeof cfg->pair.store);
		cfg->pair.seal = secret_key;
		cfg->pair.rnd = rnd;
	}
}

/* The account's connection needs: TLS on the direct path, random and PSK when paired. */
static int
conn_need(const pm_conn_cfg *cfg, pm_conn_psk **ps)
{
	int err;

	err = PM_OK;
	*ps = NULL;
	if (cfg->via == PM_VIA_DIRECT) {
#ifdef PM_NO_DIRECT_TLS
		return PM_ERR_PARAM;
#else
		if (tls == NULL) {
			err = tls_alloc();
		}
#endif
	}
	if (err == PM_OK && cfg->pair.id[0] != 0) {
		*ps = psk_new(&err);
	}
	return err;
}

/* Session */

static int
progress(void *ctx, unsigned long bytes)
{
	(void)ctx;
	return pm_eng_alive(0, bytes);
}

static long
timed_read(void *ctx, void *buf, unsigned long len)
{
	unsigned long t0;
	long r;

	t0 = pm_plat_msec();
	r = conn_io.read(ctx, buf, len);
	read_ms += pm_plat_msec() - t0;
	return r;
}

static void
sess_close(pm_sess *s, int logout)
{
	(void)s;
	if (logout && ms->im.err == PM_OK) {
		pm_eng_stage("Logging out");
		pm_imap_logout(&ms->im);
	}
	pm_conn_close(&ms->conn);
	psk_free(&cps);
}

/* After an error: drops the session if it can't go on. */
static void
after_err(void)
{
	pm_eng_v.err_online = sess.online;
	pm_eng_v.im_err = ms->im.err;
	if (sess.online && (ms->im.err != PM_OK || !ms->im.selected)) {
		pm_sess_close(&sess, 0);
	}
}

/* Sends what's waiting in the queue (only uid's if not 0) on the open session. */
static int
queue_send(unsigned long uid, int *sent)
{
	char e[40];
	unsigned long t0;
	int err;

	*sent = 0;
	if (!sess.online || pm_queue_count(&ms->queue, ms->folder) == 0) {
		return PM_OK;
	}
	pm_eng_stage("Sending changes");
	t0 = pm_plat_msec();
	err = pm_queue_send(&ms->queue, &ms->im, &ms->cache, ms->folder, uid, sent);
	e[0] = 0;
	if (err != PM_OK) {
		fmt(e, sizeof e, ", %s (%ld)", pm_err_text(err), (long)err);
	}
	say(1, "Changes %M s: %ld sent, %ld waiting%s", pm_plat_msec() - t0, (long)*sent,
		(long)pm_queue_count(&ms->queue, ms->folder), e);
	return err == PM_ERR_STORE ? PM_OK : err;
}

static int
set_folder(const char *name)
{
	int err;

	err = pm_cache_folder(&ms->cache, name);
	if (err != PM_OK) {
		say(1, "Cache %s: %s (%ld)", name, pm_err_text(err), (long)err);
		pm_cache_folder(&ms->cache, ms->folder);
		return err;
	}
	if (strcmp(name, ms->folder) != 0) {
		pm_strcut(ms->folder, name, sizeof ms->folder);
		pm_folders_save_cur(name, ms->acct.labels);
	}
	pm_queue_apply(&ms->queue, &ms->cache, ms->folder);
	pm_eng_v.exists = 0;
	say(1, "Folder %s: %ld headers, %ld bodies cached", name,
		(long)pm_cache_count(&ms->cache), (long)pm_cache_body_count(&ms->cache));
	return PM_OK;
}

static int
list_folders(void)
{
	char cur[PM_IMAP_BOX];
	unsigned long t0;
	int err;

	pm_eng_stage("Getting the labels");
	t0 = pm_plat_msec();
	err = pm_imap_list(&ms->im, ms->folders.b, PM_FOLDERS_MAX, &ms->folders.n,
		&ms->folders.delim);
	if (err != PM_OK) {
		pm_folders_load(&ms->folders, cur, ms->acct.labels);
		say(1, "Labels %M s: %s (%ld)", pm_plat_msec() - t0, pm_err_text(err), (long)err);
		return err == PM_ERR_IMAP_NO || err == PM_ERR_IMAP_BAD ? PM_OK : err;
	}
	pm_folders_order(&ms->folders);
	pm_folders_save(&ms->folders, ms->acct.labels);
	labels_due = 0;
	say(1, "Labels %M s: %ld", pm_plat_msec() - t0, (long)ms->folders.n);
	return PM_OK;
}

static int
select_folder(void)
{
	unsigned long t0;
	int err;

	pm_eng_stage("Opening the folder");
	t0 = pm_plat_msec();
	err = pm_imap_select(&ms->im, ms->folder);
	if (err == PM_ERR_NOMAILBOX && strcmp(ms->folder, "INBOX") != 0) {
		say(1, "Select %s: gone, back to INBOX", ms->folder);
		if (set_folder("INBOX") == PM_OK) {
			err = pm_imap_select(&ms->im, ms->folder);
		}
	}
	if (err != PM_OK) {
		return err;
	}
	say(1, "Select %s %M s: %lu messages, uidnext %lu", ms->folder, pm_plat_msec() - t0,
		ms->im.exists, ms->im.uidnext);
	return PM_OK;
}

/* An error in opening the session: what it was, for the UI. */
static int
open_fail(const char *w, int err)
{
	what(w);
	return err;
}

/*
 * pm_sess's open: connect, greeting, login, LIST (when the label list is
 * due), the queue of other folders, select, then the folder's queue.
 */
static int
sess_open(pm_sess *ss)
{
	pm_conn_cfg cfg;
	pm_imap_io io;
	pm_imap *im;
	unsigned long t0, net_ms, nerr;
	int err, n;

	im = &ms->im;
	if (ss->why == PM_SESS_IDLE) {
		say(0, "Session gone after %lu s idle, connecting again",
			(pm_plat_msec() - ss->last) / 1000UL);
	} else if (ss->why == PM_SESS_DROPPED) {
		say(0, "Connection dropped mid-way, connecting again");
	} else if (ss->why == PM_SESS_SLEPT) {
		say(0, "Woke from sleep, connecting again");
	} else if (ss->why == PM_SESS_LINK) {
		say(0, "Link down, connecting again");
	} else if (was_online) {
		say(0, "Connecting again");
	}
	if (!ms->acct.ready) {
		return open_fail("Login", PM_ERR_NOPASS);
	}
	conn_cfg(&ms->acct, &cfg);
	psk_free(&cps);
	err = conn_need(&cfg, &cps);
	if (err != PM_OK) {
		memset(&cfg, 0, sizeof cfg);
		return open_fail(err == PM_ERR_NOMEM ? "Connect" : "Random", err);
	}

	pm_eng_stage("Connecting");
	t0 = pm_plat_msec();
	nerr = pm_eng_net_open();
	net_ms = pm_plat_msec() - t0;
	if (nerr != 0) {
		memset(&cfg, 0, sizeof cfg);
		psk_free(&cps);
		say(1, "NetLib open failed: 0x%lx", nerr);
		return open_fail("Connect", PM_ERR_CONNECT);
	}

	conn_setup(&ms->conn, &cfg, cps, 0);
	err = pm_conn_open(&ms->conn, ms->acct.imap_host, (unsigned short)ms->acct.imap_port,
		TIMEOUT_MS);
	memset(&cfg, 0, sizeof cfg);   /* the key */
	if (err != PM_OK) {
		pm_conn_close(&ms->conn);
		psk_free(&cps);
		return open_fail(ms->acct.via == PM_VIA_DIRECT ? "TLS" : "Connect", err);
	}
	if (ms->acct.pair_id[0] != 0 && ms->acct.via == PM_VIA_HELPER) {
		say(0, ms->conn.psk_full ? "Secure link: full handshake"
			: ms->conn.psk_resumed ? "Secure link: ticket"
			: ms->conn.psk_offered ? "Secure link: ticket refused, paired key"
			: "Secure link: paired key");
	}
	if (ms->conn.psk_full) {
		ms->acct.last_dhe = pm_plat_time();
		pm_eng_dhe(ms->acct.last_dhe);
	}
	say(1, ms->acct.via == PM_VIA_DIRECT ? "Connect %M s, handshake %M s"
		: "Connect %M s, OK %M s later", ms->conn.connect_ms, ms->conn.ready_ms);
	/* Where a connect's time goes, in ms: NetLib open (PPP up), TCP, the handshake, OK. */
	say(0, "Connect ms: NetLib %lu, TCP %lu, handshake %lu (%s), OK %lu",
		net_ms, ms->conn.connect_ms,
		ms->acct.via == PM_VIA_DIRECT ? ms->conn.ready_ms : ms->conn.hs_ms,
		ms->acct.via == PM_VIA_DIRECT ? (ms->conn.tls_resumed ? "TLS resumed" : "TLS full")
		: ms->acct.pair_id[0] == 0 ? "none" : ms->conn.psk_full ? "full"
		: ms->conn.psk_resumed ? "ticket" : "paired key",
		ms->acct.via == PM_VIA_DIRECT ? 0UL : ms->conn.ready_ms - ms->conn.hs_ms);
	sess.online = 1;
	was_online = 1;
	pm_sess_used(&sess);

	pm_imap_io_conn(&conn_io, &ms->conn);
	io = conn_io;
	io.read = timed_read;
	pm_imap_init(im, &io);
	im->progress = progress;

	pm_eng_stage("Logging in");
	t0 = pm_plat_msec();
	err = pm_imap_greeting(im);
	if (err != PM_OK) {
		return open_fail("Greeting", err);
	}
	say(1, "Greeting %M s", pm_plat_msec() - t0);

	t0 = pm_plat_msec();
	err = pm_imap_login(im, ms->acct.address, ms->acct.password);
	if (err != PM_OK) {
		return open_fail("Login", err);
	}
	say(1, "Login %M s", pm_plat_msec() - t0);
	if (im->alert[0] != 0) {
		say(1, "Alert: %s", im->alert);
	}

	if (labels_due) {
		err = list_folders();
		if (err != PM_OK) {
			return open_fail("Labels", err);
		}
	} else if (!pm_folders_specials(&ms->folders, im)) {
		say(0, "No labels kept, or Gmail's lack Trash or All Mail");
	}
	if (pm_queue_count(&ms->queue, NULL) > pm_queue_count(&ms->queue, ms->folder)) {
		pm_eng_stage("Sending changes");
		t0 = pm_plat_msec();
		err = pm_queue_send_others(&ms->queue, im, &ms->cache, ms->folder, &n);
		say(1, "Other folders' changes %M s: %ld sent, %ld waiting", pm_plat_msec() - t0,
			(long)n, (long)(pm_queue_count(&ms->queue, NULL)
			- pm_queue_count(&ms->queue, ms->folder)));
		if (err != PM_OK && err != PM_ERR_STORE) {
			return open_fail("Changes", err);
		}
	}

	err = select_folder();
	if (err != PM_OK) {
		return open_fail("Select", err);
	}
	err = queue_send(0, &n);
	if (err != PM_OK) {
		return open_fail("Changes", err);
	}
	return PM_OK;
}

/* pm_sess_run with what failed kept, and the session dropped if it can't go on. */
static int
sess_run(int (*op)(pm_sess *s, void *arg), void *arg, int safe)
{
	int err;

	what("Connect");
	pm_eng_v.err_online = 0;
	err = pm_sess_run(&sess, op, arg, safe);
	if (sess.retries > 0 && sess.why == PM_SESS_DROPPED && err == PM_OK) {
		say(0, "Done on the new connection");
	}
	if (err != PM_OK) {
		after_err();
	}
	return err;
}

int
pm_eng_ready(void)
{
	int err;

	if (ms == NULL) {
		return PM_ERR_PARAM;
	}
	what("Check");
	if (sess.online) {
		pm_eng_stage("Checking the connection");
	}
	pm_eng_v.err_online = 0;
	err = pm_sess_ready(&sess);
	if (err != PM_OK) {
		after_err();
	}
	view_counts();
	return err;
}

/* Sync */

static int
op_sync(pm_sess *ss, void *arg)
{
	int err, n;

	(void)arg;
	if (!ss->fresh) {
		what("Select");
		err = select_folder();
		if (err != PM_OK) {
			return err;
		}
		what("Changes");
		err = queue_send(0, &n);
		if (err != PM_OK) {
			return err;
		}
	}
	what("Sync");
	pm_eng_stage("Getting new mail");
	read_ms = 0;
	sync_t0 = pm_plat_msec();
	return pm_cache_sync(&ms->cache, &ms->im, ms->hdr, PM_ENG_PAGE, &pm_eng_v.newn);
}

int
pm_eng_sync(void)
{
	int err;

	if (ms == NULL || !cache_ok) {
		return PM_ERR_PARAM;
	}
	pm_eng_v.newn = 0;
	ms->queue.lost[0] = 0;
	ms->queue.lost_text[0] = 0;
	err = sess_run(op_sync, NULL, 1);
	if (err == PM_OK) {
		/* What's still queued stays out of the list (or read) whatever the server said. */
		pm_queue_apply(&ms->queue, &ms->cache, ms->folder);
		pm_eng_v.exists = ms->im.exists;
		say(1, "Sync %M s (reading %M s), %ld new, %ld cached, %lu bytes",
			pm_plat_msec() - sync_t0, read_ms, (long)pm_eng_v.newn,
			(long)pm_cache_count(&ms->cache), ms->im.rx);
	}
	view_counts();
	return err;
}

/* Messages */

int
pm_eng_hdr(int i, pm_imap_hdr *h)
{
	if (ms == NULL || !cache_ok) {
		return PM_ERR_PARAM;
	}
	return pm_cache_hdr(&ms->cache, i, h);
}

int
pm_eng_unread(void)
{
	return ms != NULL && cache_ok ? pm_cache_unread(&ms->cache) : 0;
}

int
pm_eng_has_body(unsigned long uid)
{
	return ms != NULL && cache_ok && pm_cache_has_body(&ms->cache, uid);
}

static void
clean_text(char *p, unsigned long n)
{
	for (; n > 0; n --, p ++) {
		if ((unsigned char)*p < ' ' && *p != '\n') {
			*p = ' ';
		}
	}
}

static unsigned long
part_bytes(const pm_imap_part *p)
{
	return p->enc == PM_TE_BASE64 ? p->size / 4 * 3 : p->size;
}

static void
fmt_size(char *s, unsigned long max, unsigned long n)
{
	if (n < 1024) {
		fmt(s, max, "%lu bytes", n);
	} else {
		fmt(s, max, "%lu KB", (n + 512) / 1024);
	}
}

static void
att_add(const char *s)
{
	unsigned long n;

	n = strlen(pm_eng_v.att);
	pm_strcut(pm_eng_v.att + n, s, sizeof pm_eng_v.att - n);
}

static void
make_att(void)
{
	pm_imap_part *p;
	char s[PM_IMAP_NAME + 48], z[16];
	int i, n;

	pm_eng_v.att[0] = 0;
	n = 0;
	for (i = 0; i < ms->msg.nparts; i ++) {
		p = &ms->msg.part[i];
		if (!p->attach) {
			continue;
		}
		fmt_size(z, sizeof z, part_bytes(p));
		if (p->name[0] != 0) {
			fmt(s, sizeof s, "%s%s (%s)", n == 0 ? "Attached: " : ", ", p->name, z);
		} else {
			fmt(s, sizeof s, "%s%s/%s (%s)", n == 0 ? "Attached: " : ", ", p->type,
				p->subtype, z);
		}
		att_add(s);
		n ++;
	}
	if (ms->msg.dropped > 0) {
		fmt(s, sizeof s, "%s%ld more parts not listed", n == 0 ? "" : ", ",
			(long)ms->msg.dropped);
		att_add(s);
	}
}

/* One body fetch of up to cap bytes onto the end of text. */
static int
fetch_body(unsigned long cap, const char *w)
{
	unsigned long len, from, t0;
	int err;

	from = ms->body.offset;
	t0 = pm_plat_msec();
	read_ms = 0;
	err = pm_imap_body_fetch(&ms->im, &ms->body, cap, text + textlen,
		pm_eng_text_max - textlen, &len);
	if (err != PM_OK) {
		return err;
	}
	clean_text(text + textlen, len);
	textlen += len;
	fmt(body_line, sizeof body_line,
		"%s %lu of %lu bytes in %M s (reading %M s), %lu characters%s",
		w, ms->body.offset - from, ms->body.size, pm_plat_msec() - t0, read_ms, len,
		ms->body.more ? ", more" : "");
	return PM_OK;
}

/* Keeps the open message in the cache; a failure is only logged. */
static void
cache_body(void)
{
	int err;

	err = pm_cache_body_put(&ms->cache, &ms->msg, &ms->body, text, textlen);
	if (err != PM_OK) {
		say(1, "Cache write: %s (%ld)", pm_err_text(err), (long)err);
	}
}

static void
msg_reset(void)
{
	textlen = 0;
	text[0] = 0;
	memset(&ms->msg, 0, sizeof ms->msg);
	ms->msg.text = -1;
	memset(&ms->body, 0, sizeof ms->body);
	pm_eng_v.att[0] = 0;
	body_restart = 0;
}

int
pm_eng_open(int i)
{
	unsigned long len, t0;
	int err, restart;

	if (ms == NULL || !cache_ok) {
		return PM_ERR_PARAM;
	}
	err = pm_cache_hdr(&ms->cache, i, &pm_eng_v.cur);
	if (err != PM_OK) {
		return err;
	}
	msg_reset();
	t0 = pm_plat_msec();
	err = pm_cache_body_get(&ms->cache, pm_eng_v.cur.uid, &ms->msg, &ms->body, text,
		pm_eng_text_max, &len, &restart);
	if (err == PM_OK) {
		textlen = len;
		body_restart = restart != 0;
		make_att();
		say(1, "Open uid %lu from the cache in %M s, %lu characters", pm_eng_v.cur.uid,
			pm_plat_msec() - t0, len);
	} else {
		if (err != PM_ERR_NOENT) {
			say(1, "Cache read: %s (%ld)", pm_err_text(err), (long)err);
		}
		msg_reset();
		err = PM_ERR_NOENT;
	}
	view_counts();
	return err;
}

static int
op_open(pm_sess *ss, void *arg)
{
	unsigned long t0;
	int err;

	(void)ss;
	(void)arg;
	textlen = 0;
	text[0] = 0;
	body_line[0] = 0;
	memset(&ms->body, 0, sizeof ms->body);
	what("Structure");
	pm_eng_stage("Opening the message");
	t0 = pm_plat_msec();
	err = pm_imap_structure(&ms->im, pm_eng_v.cur.uid, &ms->msg);
	ms_struct = pm_plat_msec() - t0;
	if (err != PM_OK) {
		return err;
	}
	if (ms->msg.text >= 0) {
		pm_imap_body_init(&ms->body, &ms->msg, ms->msg.text);
		what("Body");
		return fetch_body(ms->acct.body_cap, "Body");
	}
	ms->body.uid = pm_eng_v.cur.uid;   /* cached under its uid: attachments, empty complete body */
	return PM_OK;
}

int
pm_eng_fetch(void)
{
	pm_imap_part *p;
	int err;

	if (ms == NULL || !cache_ok) {
		return PM_ERR_PARAM;
	}
	err = pm_eng_ready();
	if (err == PM_OK) {
		err = sess_run(op_open, NULL, 1);
	}
	if (err != PM_OK) {
		msg_reset();
		view_counts();
		return err;
	}
	if (ms->msg.text >= 0) {
		p = &ms->msg.part[ms->msg.text];
		say(1, "Open uid %lu: structure %M s, %ld parts, text %s %s/%s", pm_eng_v.cur.uid,
			ms_struct, (long)ms->msg.nparts, p->section, p->type, p->subtype);
	} else {
		say(1, "Open uid %lu: structure %M s, %ld parts, no text", pm_eng_v.cur.uid,
			ms_struct, (long)ms->msg.nparts);
	}
	if (body_line[0] != 0) {
		pm_eng_log(1, body_line);
	}
	make_att();
	cache_body();
	view_counts();
	return PM_OK;
}

static int
op_rest(pm_sess *ss, void *arg)
{
	(void)ss;
	(void)arg;
	ms->body = ms->body0;
	textlen = rest_from;
	text[textlen] = 0;
	what("Rest");
	pm_eng_stage("Loading the rest");
	return fetch_body(pm_eng_text_max - 1 - textlen, "Rest");
}

int
pm_eng_rest(void)
{
	int err;

	if (ms == NULL || ms->msg.text < 0 || !ms->body.more) {
		return PM_ERR_PARAM;
	}
	err = pm_eng_ready();
	if (err != PM_OK) {
		return err;
	}
	if (body_restart) {
		/* The cache cut the text and didn't keep the decoder: start the part again. */
		textlen = 0;
		text[0] = 0;
		body_restart = 0;
	}
	/* Where it starts from, so a run again after a drop starts there too. */
	ms->body0 = ms->body;
	rest_from = textlen;
	err = sess_run(op_rest, NULL, 1);
	if (err != PM_OK) {
		ms->body = ms->body0;
		textlen = rest_from;
		text[textlen] = 0;
		view_counts();
		return err;
	}
	pm_eng_log(1, body_line);
	cache_body();
	view_counts();
	return PM_OK;
}

/* Changes */

/* A change into the queue (label for PM_Q_LABEL), the cache trimmed once if storage is full. */
static int
queue_add(int op, unsigned long uid, const char *label)
{
	unsigned long uv;
	int err, tries;

	uv = pm_cache_uidvalidity(&ms->cache);
	err = PM_ERR_STORE;
	for (tries = 0; tries < 2 && err == PM_ERR_STORE; tries ++) {
		if (tries > 0) {
			if (pm_cache_squeeze(&ms->cache, 1024) != PM_OK) {
				break;
			}
			say(0, "Queue: storage full, cache trimmed");
		}
		err = op == PM_Q_LABEL ? pm_queue_add_label(&ms->queue, ms->folder, uv, uid, label)
			: pm_queue_add(&ms->queue, op, ms->folder, uv, uid);
	}
	return err;
}

/* The flags of uid in the cache and the message open, read or not. */
static void
set_seen(unsigned long uid, int read)
{
	int i;

	i = pm_cache_hdr_find(&ms->cache, uid);
	if (i >= 0 && pm_cache_hdr(&ms->cache, i, &ms->rowh) == PM_OK) {
		ms->rowh.flags = (unsigned char)(read ? ms->rowh.flags | PM_IMAP_SEEN
			: ms->rowh.flags & ~PM_IMAP_SEEN);
		pm_cache_hdr_flags(&ms->cache, uid, ms->rowh.flags);
	}
	if (pm_eng_v.cur.uid == uid) {
		pm_eng_v.cur.flags = (unsigned char)(read ? pm_eng_v.cur.flags | PM_IMAP_SEEN
			: pm_eng_v.cur.flags & ~PM_IMAP_SEEN);
	}
}

int
pm_eng_change(int op, unsigned long uid)
{
	int err;

	if (ms == NULL || !cache_ok) {
		return PM_ERR_PARAM;
	}
	err = queue_add(op, uid, "");
	if (err == PM_OK) {
		if (op == PM_Q_SEEN || op == PM_Q_UNSEEN) {
			set_seen(uid, op == PM_Q_SEEN);
		} else {
			pm_cache_drop(&ms->cache, uid);
			if (pm_eng_v.exists > 0) {
				pm_eng_v.exists --;
			}
		}
	}
	view_counts();
	return err;
}

int
pm_eng_label(unsigned long uid, const char *label)
{
	int err;

	if (ms == NULL || !cache_ok) {
		return PM_ERR_PARAM;
	}
	err = queue_add(PM_Q_LABEL, uid, label);
	view_counts();
	return err;
}

static int
op_queue(pm_sess *ss, void *arg)
{
	int sent;

	(void)ss;
	what("Changes");
	return queue_send(*(unsigned long *)arg, &sent);
}

int
pm_eng_queue_now(unsigned long uid)
{
	int err;

	if (ms == NULL || !sess.online) {
		return PM_ERR_CONNECT;
	}
	err = sess_run(op_queue, &uid, 1);
	if (err != PM_OK) {
		say(1, "%s: %s (%ld)", pm_eng_v.what, pm_err_text(err), (long)err);
		say(0, "Not connected, it waits");
	}
	view_counts();
	return err;
}

/* Labels */

static int
op_list(pm_sess *ss, void *arg)
{
	(void)ss;
	(void)arg;
	what("Labels");
	return labels_due ? list_folders() : PM_OK;
}

int
pm_eng_labels(void)
{
	int err;

	if (ms == NULL) {
		return PM_ERR_PARAM;
	}
	labels_due = 1;
	err = sess_run(op_list, NULL, 1);
	view_counts();
	return err;
}

int
pm_eng_folder(const char *name)
{
	int err;

	if (ms == NULL || !cache_ok) {
		return PM_ERR_PARAM;
	}
	err = set_folder(name);
	if (err == PM_OK) {
		/* Whatever the session has selected isn't this folder. */
		ms->im.selected = 0;
	}
	view_counts();
	return err;
}

/* Reply */

static int
op_env(pm_sess *ss, void *arg)
{
	(void)ss;
	(void)arg;
	pm_eng_stage("Getting the reply fields");
	return pm_imap_envelope(&ms->im, pm_eng_v.cur.uid, &ms->msg.env);
}

int
pm_eng_env(void)
{
	unsigned long t0;
	int err;

	if (ms == NULL || ms->msg.env.have || !sess.online) {
		return PM_OK;
	}
	t0 = pm_plat_msec();
	err = sess_run(op_env, NULL, 1);
	if (err != PM_OK) {
		memset(&ms->msg.env, 0, sizeof ms->msg.env);
		say(1, "Reply fields: %s (%ld)", pm_err_text(err), (long)err);
	} else {
		say(1, "Reply fields fetched in %lu ms", pm_plat_msec() - t0);
		/*
		 * A cut cached text without its decoder would be cached wrong; it gets
		 * them next time. After a failed fetch there's no body to keep.
		 */
		if (!body_restart && ms->body.uid == pm_eng_v.cur.uid) {
			cache_body();
		}
	}
	view_counts();
	return err;
}

unsigned long
pm_eng_reply(int kind, pm_eng_reply_out *o, char *body, unsigned long max)
{
	pm_imap_env *e;
	pm_imap_hdr *h;
	const char *t;
	int cut;

	memset(o, 0, sizeof *o);
	if (ms == NULL) {
		return 0;
	}
	e = &ms->msg.env;
	h = &pm_eng_v.cur;
	t = e->have && e->subject[0] != 0 ? e->subject : h->subject;
	pm_reply_subject(t, kind == PM_ENG_RE_FWD ? "Fwd: " : "Re: ", o->subj, sizeof o->subj);
	if (kind != PM_ENG_RE_FWD) {
		/* Without the reply fields the list's From is all there is; it may be only a name. */
		t = e->have ? pm_reply_to(e, ms->acct.address)
			: strchr(h->from, '@') != NULL ? h->from : "";
		pm_strcut(o->to, t, sizeof o->to);
		if (kind == PM_ENG_RE_ALL && e->have) {
			pm_reply_cc(e, o->to, ms->acct.address, o->cc, sizeof o->cc);
		}
		pm_reply_refs(e, o->refs, sizeof o->refs);
		pm_strcut(o->msgid, e->msgid, sizeof o->msgid);
	}
	cut = ms->msg.text >= 0 && ms->body.more;
	if (kind == PM_ENG_RE_FWD) {
		return pm_reply_forward(body, max, ms->acct.sig, &ms->msg, h, text, textlen, cut);
	}
	return pm_reply_quote(body, max, ms->acct.sig, h->date, h->from, text, textlen, cut);
}

int
pm_eng_squeeze(unsigned long need)
{
	int err;

	if (ms == NULL || !cache_ok) {
		return PM_ERR_PARAM;
	}
	err = pm_cache_squeeze(&ms->cache, need);
	if (err == PM_OK) {
		say(0, "Storage full, cache trimmed");
	}
	view_counts();
	return err;
}

/* Send */

static int
send_progress(void *ctx, unsigned long bytes)
{
	(void)ctx;
	return pm_eng_alive(1, bytes);
}

int
pm_eng_send(const char *to, const char *cc, const char *subj, const char *body,
	const char *irt, const char *refs, long tz)
{
	pm_conn_cfg cfg;
	pm_conn_psk *ps;
	pm_smtp_msg m;
	pm_imap_io io;
	eng_side *st;
	pm_eng_view *v = &pm_eng_v;
	unsigned long t0;
	int err, n, ncc;

	v->reached = 0;
	v->s_text[0] = v->s_code[0] = v->s_bad[0] = v->s_msgid[0] = 0;
	if (ms == NULL) {
		return PM_ERR_PARAM;
	}
	n = ncc = 0;
	err = pm_smtp_addr_check(to, &n, v->s_bad);
	if (err == PM_OK) {
		err = pm_smtp_addr_check(cc, &ncc, v->s_bad);
	}
	if (err == PM_OK && !ms->acct.ready) {
		err = PM_ERR_NOPASS;
	}
	if (err == PM_OK && n + ncc == 0) {
		err = PM_ERR_NORCPT;
	}
	if (err != PM_OK) {
		return err;
	}
	st = (eng_side *)pm_eng_mem(sizeof *st);
	if (st == NULL) {
		return PM_ERR_NOMEM;
	}
	memset(st, 0, sizeof *st);
	t0 = pm_plat_msec();
	if (ms->acct.via == PM_VIA_DIRECT) {
		/* One TLS buffer: the IMAP session goes, the next fetch connects again. */
		pm_eng_stage("Logging out");
		pm_sess_close(&sess, 1);
	}
	conn_cfg(&ms->acct, &cfg);
	err = conn_need(&cfg, &ps);
	if (err == PM_OK && pm_eng_net_open() != 0) {
		err = PM_ERR_CONNECT;
	}
	if (err == PM_OK) {
		conn_setup(&st->conn, &cfg, ps, 1);
		err = pm_conn_open(&st->conn, ms->acct.smtp_host, (unsigned short)ms->acct.smtp_port,
			TIMEOUT_MS);
		if (err == PM_OK && st->conn.psk_full) {
			ms->acct.last_dhe = pm_plat_time();
			pm_eng_dhe(ms->acct.last_dhe);
		}
	}
	memset(&cfg, 0, sizeof cfg);   /* the key */
	if (err == PM_OK) {
		say(0, "Compose: connect %M s, ready %M s later", st->conn.connect_ms,
			st->conn.ready_ms);
		pm_imap_io_conn(&io, &st->conn);
		pm_smtp_init(&st->u.sm, &io);
		st->u.sm.progress = send_progress;
		v->reached = 1;
		pm_eng_stage("Logging in");
		err = pm_smtp_greeting(&st->u.sm);
		if (err == PM_OK) {
			err = pm_smtp_login(&st->u.sm, ms->acct.address, ms->acct.password);
		}
		if (err == PM_OK) {
			memset(&m, 0, sizeof m);
			m.from = ms->acct.address;
			m.from_name = ms->acct.name[0] != 0 ? ms->acct.name : NULL;
			m.to = to;
			m.cc = cc != NULL && cc[0] != 0 ? cc : NULL;
			m.subject = subj;
			m.body = body;
			m.body_len = strlen(body);
			m.tz = tz;
			m.in_reply_to = irt != NULL && irt[0] != 0 ? irt : NULL;
			m.references = refs != NULL && refs[0] != 0 ? refs : NULL;
			m.rnd = rnd;
			pm_eng_stage("Sending the message");
			err = pm_smtp_send(&st->u.sm, &m);
		}
		if (err == PM_OK) {
			pm_smtp_quit(&st->u.sm);
		}
		pm_strcut(v->s_text, st->u.sm.text, sizeof v->s_text);
		pm_strcut(v->s_code, st->u.sm.code, sizeof v->s_code);
		pm_strcut(v->s_bad, st->u.sm.bad, sizeof v->s_bad);
		pm_strcut(v->s_msgid, st->u.sm.msgid, sizeof v->s_msgid);
	}
	if (err == PM_OK) {
		say(0, "Compose: sent in %lu ms, %lu body bytes", pm_plat_msec() - t0,
			(unsigned long)strlen(body));
		say(0, "Compose: id %s", v->s_msgid);
	}
	pm_conn_close(&st->conn);
	psk_free(&ps);
	wipe_free(st, sizeof *st);   /* the password was in the AUTH line */
	view_counts();
	return err;
}

/* Login test */

int
pm_eng_test(const pm_eng_acct *a, char *server, unsigned long max)
{
	pm_conn_cfg cfg;
	pm_conn_psk *ps;
	pm_imap_io io;
	eng_side *t;
	int err, opened;

	server[0] = 0;
	pm_eng_v.test_dhe = 0;
	t = (eng_side *)pm_eng_mem(sizeof *t);
	if (t == NULL) {
		return PM_ERR_NOMEM;
	}
	memset(t, 0, sizeof *t);
	conn_cfg(a, &cfg);
#ifndef PM_NO_DIRECT_TLS
	if (cfg.via == PM_VIA_DIRECT && ms != NULL && sess.online) {
		/* One TLS state: the mail session goes, the next fetch connects again. */
		pm_eng_stage("Logging out");
		pm_sess_close(&sess, 1);
	}
#endif
	err = conn_need(&cfg, &ps);
	if (err == PM_OK && pm_eng_net_open() != 0) {
		err = PM_ERR_CONNECT;
	}
	opened = 0;
	if (err == PM_OK) {
		conn_setup(&t->conn, &cfg, ps, 0);
		err = pm_conn_open(&t->conn, a->imap_host, (unsigned short)a->imap_port, TIMEOUT_MS);
		opened = err == PM_OK;
		if (opened && t->conn.psk_full) {
			pm_eng_v.test_dhe = 1;
		}
		if (!opened) {
			pm_conn_close(&t->conn);
		}
	}
	memset(&cfg, 0, sizeof cfg);
	if (opened) {
		pm_imap_io_conn(&io, &t->conn);
		pm_imap_init(&t->u.im, &io);
		t->u.im.progress = progress;
		pm_eng_stage("Logging in");
		err = pm_imap_greeting(&t->u.im);
		if (err == PM_OK) {
			err = pm_imap_login(&t->u.im, a->address, a->password);
		}
		if (err == PM_OK) {
			pm_imap_logout(&t->u.im);
		} else if (t->u.im.text[0] != 0 && err != PM_ERR_CANCEL) {
			pm_strcut(server, t->u.im.text, max);
		}
		pm_conn_close(&t->conn);
	}
	psk_free(&ps);
#ifndef PM_NO_DIRECT_TLS
	if (tsess != NULL) {
		memset(&tsess[0], 0, sizeof tsess[0]);   /* the test host's ticket */
	}
#endif
	if (!active) {
		tls_free();
	}
	wipe_free(t, sizeof *t);
	return err;
}

/* Account */

int
pm_eng_start(char *buf, unsigned long idle_ms)
{
	if (ms == NULL) {
		ms = (eng_state *)pm_eng_mem(sizeof *ms);
		if (ms == NULL) {
			return PM_ERR_NOMEM;
		}
	}
	memset(ms, 0, sizeof *ms);
	memset(&pm_eng_v, 0, sizeof pm_eng_v);
	text = buf;
	textlen = 0;
	cache_ok = 0;
	was_online = 0;
	active = 1;
	pm_sess_init(&sess, &ms->im, sess_open, sess_close, NULL);
	if (idle_ms != 0) {
		sess.idle_ms = idle_ms;
	}
	msg_reset();
	view_counts();
	return PM_OK;
}

int
pm_eng_account(const pm_eng_acct *a)
{
	int err;

	if (ms == NULL) {
		return PM_ERR_PARAM;
	}
	pm_sess_close(&sess, 0);   /* the last account's */
	if (cache_ok) {
		pm_cache_close(&ms->cache);
		cache_ok = 0;
	}
	ms->acct = *a;
	ms->im.specials = 0;   /* the last account's Trash and archive */
	pm_eng_v.exists = 0;
	was_online = 0;
	msg_reset();
	pm_folders_load(&ms->folders, ms->folder, a->labels);
	labels_due = 1;
	err = pm_cache_open(&ms->cache, a->cache, a->cache_budget, a->body_cap);
	if (err == PM_OK) {
		err = pm_cache_folder(&ms->cache, ms->folder);
		if (err != PM_OK && strcmp(ms->folder, "INBOX") != 0) {
			pm_strcut(ms->folder, "INBOX", sizeof ms->folder);
			err = pm_cache_folder(&ms->cache, ms->folder);
		}
		if (err != PM_OK) {
			pm_cache_close(&ms->cache);
		}
	}
	if (err != PM_OK) {
		if (err != PM_ERR_LOCKED) {
			say(1, "Cache: %s (%ld)", pm_err_text(err), (long)err);
		}
		view_counts();
		return err;
	}
	cache_ok = 1;
	say(1, "Cache %s: %s, %ld headers, %ld bodies, uidvalidity %lu", a->cache,
		ms->folder, (long)pm_cache_count(&ms->cache),
		(long)pm_cache_body_count(&ms->cache), pm_cache_uidvalidity(&ms->cache));
	err = pm_queue_open(&ms->queue, a->queue);
	if (err != PM_OK) {
		say(1, "Queue: %s (%ld)", pm_err_text(err), (long)err);
	} else if (ms->queue.n > 0) {
		/* Already in the cache unless it was cleared since. */
		pm_queue_apply(&ms->queue, &ms->cache, ms->folder);
		say(1, "Queue: %ld changes waiting", (long)ms->queue.n);
	}
	view_counts();
	return PM_OK;
}

void
pm_eng_secrets(const pm_eng_acct *a)
{
	if (ms == NULL) {
		return;
	}
	if (a == NULL) {
		memset(ms->acct.password, 0, sizeof ms->acct.password);
		memset(ms->acct.pair_key, 0, sizeof ms->acct.pair_key);
		ms->acct.ready = 0;
		return;
	}
	memcpy(ms->acct.password, a->password, sizeof a->password);
	memcpy(ms->acct.pair_key, a->pair_key, sizeof a->pair_key);
	ms->acct.ready = a->ready;
}

void
pm_eng_close(int logout, unsigned long timeout_ms)
{
	if (ms == NULL) {
		return;
	}
	if (sess.online && timeout_ms != 0) {
		pm_conn_set_timeout(&ms->conn, timeout_ms);
	}
	pm_sess_close(&sess, logout);
	view_counts();
}

void
pm_eng_cache_close(void)
{
	if (ms != NULL && cache_ok) {
		pm_cache_close(&ms->cache);
		cache_ok = 0;
	}
	view_counts();
}

void
pm_eng_stop(int logout, unsigned long timeout_ms)
{
	if (ms != NULL) {
		pm_eng_close(logout, timeout_ms);
		pm_eng_cache_close();
		wipe_free(ms, sizeof *ms);   /* the password */
		ms = NULL;
	}
	tls_free();
#ifndef PM_NO_DIRECT_TLS
	wipe_free(tsess, 2 * sizeof *tsess);
	tsess = NULL;
#endif
	text = NULL;
	active = 0;
	memset(&pm_eng_v, 0, sizeof pm_eng_v);
}

void
pm_eng_quit(void)
{
	pm_eng_stop(0, 0);
	wipe_free(rnd, sizeof *rnd);
	rnd = NULL;
	pm_eng_stores(NULL, NULL, NULL, NULL, 0);
}

/* Caches that aren't open */

int
pm_eng_cache_op(const char *name, int op, unsigned long budget, unsigned long cap,
	unsigned long *used, unsigned long *budget_out)
{
	pm_cache *c;
	int err;

	c = (pm_cache *)pm_eng_mem(sizeof *c);
	if (c == NULL) {
		return PM_ERR_NOMEM;
	}
	err = pm_cache_open(c, name, budget, cap);
	if (err == PM_OK) {
		if (op == PM_ENG_CACHE_USAGE) {
			pm_cache_usage(c, used, budget_out);
		} else if (op == PM_ENG_CACHE_BUDGET) {
			err = pm_cache_set_budget(c, budget);
		} else if (op == PM_ENG_CACHE_CLEAR) {
			err = pm_cache_clear(c);
		}
		pm_cache_close(c);
	}
	pm_eng_mem_free(c);
	return err;
}

int
pm_eng_convert(const char *cache, const char *labels, unsigned long budget,
	unsigned long cap, unsigned char *buf, int folders)
{
	pm_cache *c;
	pm_folders *f;
	char cur[PM_IMAP_BOX];
	int err;

	err = PM_OK;
	if (cache != NULL && cache[0] != 0) {
		c = (pm_cache *)pm_eng_mem(sizeof *c);
		if (c == NULL) {
			return PM_ERR_NOMEM;
		}
		err = pm_cache_open(c, cache, budget, cap);
		if (err == PM_OK) {
			err = pm_cache_convert(c, buf, pm_cache_body_buf + 32);
			pm_cache_close(c);
		}
		pm_eng_mem_free(c);
	}
	if (err == PM_OK && folders) {
		f = (pm_folders *)pm_eng_mem(sizeof *f);
		if (f == NULL) {
			return PM_ERR_NOMEM;
		}
		pm_folders_load(f, cur, labels);
		if (f->n > 1) {
			pm_folders_save(f, labels);
		}
		pm_folders_save_cur(cur, labels);
		pm_eng_mem_free(f);
	}
	return err;
}

/* The lock */

int
pm_eng_rand(void)
{
	return rnd_alloc() == PM_OK;
}

int
pm_eng_unlock(const unsigned char rec[PM_LOCK_REC_LEN], const char *pass,
	unsigned long len, pm_lock_key *key)
{
	pm_lock r;
	int err;

	err = pm_lock_read(&r, rec, PM_LOCK_REC_LEN);
	if (err == PM_OK) {
		err = pm_lock_unlock(&r, pass, len, key);
	}
	return err;
}

int
pm_eng_create(unsigned char rec[PM_LOCK_REC_LEN], unsigned long iter, const char *pass,
	unsigned long len, pm_lock_key *key)
{
	pm_lock r;
	int err;

	err = rnd_alloc();
	if (err == PM_OK) {
		err = pm_lock_create(&r, rnd, iter, pass, len, key);
	}
	if (err == PM_OK) {
		pm_lock_write(&r, rec);
	}
	return err;
}

int
pm_eng_seal(const pm_lock_key *key, int kind, unsigned long id, const void *plain,
	unsigned long len, unsigned char *out)
{
	if (rnd_alloc() != PM_OK) {
		return PM_ERR_RANDOM;
	}
	return pm_lock_seal(key, (unsigned char)kind, (pm_u32)id, rnd, plain, len, out);
}

int
pm_eng_unseal(const pm_lock_key *key, int kind, unsigned long id, const unsigned char *in,
	unsigned long inlen, unsigned char *out, unsigned long *outlen)
{
	return pm_lock_open(key, (unsigned char)kind, (pm_u32)id, in, inlen, out, outlen);
}

void
pm_eng_mac(const pm_lock_key *key, const unsigned char *data, unsigned long len,
	unsigned char *mac)
{
	pm_lock_mac(key, data, len, mac);
}

int
pm_eng_mac_ok(const pm_lock_key *key, const unsigned char *data, unsigned long len,
	const unsigned char *mac)
{
	return pm_lock_mac_ok(key, data, len, mac);
}

void
pm_eng_stores(const pm_lock_key *secret, const pm_lock_key *cache,
	const pm_lock_key *open0, const pm_lock_key *open1, int strict)
{
	secret_key = secret;
	pm_lock_stores.seal = cache;
	pm_lock_stores.open[0] = open0;
	pm_lock_stores.open[1] = open1;
	pm_lock_stores.rnd = rnd;
	pm_lock_stores.strict = strict;
}

void
pm_eng_pair_wipe(const char *store)
{
	pm_pair_wipe(store);
}

int
pm_eng_reseal(const char *id, const unsigned char *key, const char *store,
	const pm_lock_key *from)
{
	pm_pair *p;
	int err;

	if (rnd_alloc() != PM_OK && secret_key != NULL) {
		return PM_ERR_RANDOM;
	}
	p = (pm_pair *)pm_eng_mem(2 * sizeof *p);
	if (p == NULL) {
		return PM_ERR_NOMEM;
	}
	memset(p, 0, 2 * sizeof *p);
	pm_strcut(p[0].id, id, sizeof p[0].id);
	memcpy(p[0].key, key, PM_PSK_KEY_LEN);
	pm_strcut(p[0].store, store, sizeof p[0].store);
	p[0].seal = from;
	p[1] = p[0];
	p[1].seal = secret_key;
	p[1].rnd = rnd;
	err = pm_pair_reseal(&p[0], &p[1], pm_plat_time());
	wipe_free(p, 2 * sizeof *p);
	return err;
}
