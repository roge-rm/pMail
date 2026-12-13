/*
 * The message list and message view (see mailview.h), over the cache
 * (core/pm_cache): the list and opened messages come from it without
 * connecting, and the list syncs once at launch and on Shift-N.
 *
 * The keys (Gmail's) and the pen and menu are in mailkeys.c; this file
 * has the screens and what the keys do. The list, the label screen (its
 * folder opened with its cached list at once, then a sync) and the view
 * of a message, with reply, reply all and forward in compose.c. E
 * archives and # deletes on the list and in the view, which then shows
 * the next message. A server with no archive folder has no archive, and
 * one with no Trash deletes for good. Escape while a fetch is running
 * stops it (and drops the connection; the next action reconnects). The
 * folder open is kept per account across launches.
 *
 * Archive, delete, read and unread go through the account's queue
 * (core/pm_queue): the cache changes at once, and they're sent at once if
 * connected, else when a connection is next opened, before the sync.
 *
 * All of it is drawn on MainForm, under its title tab (the folder, "Labels"
 * or "pMail"), with the buttons for the screen it's on along the bottom and
 * scroll arrows on the right: Get Mail, New and Labels on the list; Done,
 * Reply and the previous and next message on the view; Open and Cancel on
 * the labels. A tap on a row opens it. The menu (the Menu key or a tap on
 * the title) has the same commands, with the ones that don't apply hidden.
 *
 * Errors show on the title row, in the cache's and pm_err's words; the
 * details go to the "pMail Log" database. With no list yet they show on a
 * log screen. The password is never shown or logged.
 */
#include <PalmOS.h>
#include "lock.h"
#include "mailview.h"
#include "mailview_int.h"
#include "pMailRsc.h"
#include "account.h"
#include "applog.h"
#include "compose.h"
#include "plat_palm.h"
#include "progress.h"
#include "setup.h"
#include "pm_cache.h"
#include "pm_folders.h"
#include "pm_imap.h"
#include "pm_plat.h"
#include "pm_queue.h"
#include "pm_reply.h"
#include "pm_sess.h"

#define TIMEOUT_MS   30000UL
#define EXIT_MS      2000UL    /* each LOGOUT read or write when leaving */
#define SLEEP_MS     800UL     /* the close_notify, the far end's answer and the close before a sleep */
#ifndef PM_NO_DIRECT_TLS
#define TLS_BUFSIZE  PM_TLS_BUFSIZE   /* mbedTLS's pool */
#endif

#define PAGE_HDRS    40        /* headers fetched at a time, 168 bytes each */
#define TEXT_MAX     32000UL   /* decoded text kept for one message */
#define LINES_MAX    2000

/* Screen: the title row (the form's tab and our notes), rows of text, the buttons. */
#define SCR_W     560
#define HEAD_H    13           /* the form's title line is under it */
#define TITLE_W   200          /* longest title tab text */
#define TEXT_X    3
#define TEXT_W    (SCR_W - 2 * TEXT_X)
#define HEAD_SPLIT 300           /* left part of the header row ends here */

/* List columns */
#define COL_MARK  3
#define COL_FROM  12
#define W_FROM    150
#define COL_SUBJ  170
#define W_SUBJ    316
#define W_DATE    68

typedef struct {
	pm_account acct;
	pm_conn conn;
	pm_imap im;
	pm_cache cache;
	pm_queue queue;                 /* changes waiting for the server */
	pm_folders folders;             /* for the label screen */
	char folder[PM_IMAP_BOX];       /* open, as the server names it */
	pm_imap_hdr hdr[PAGE_HDRS];     /* scratch for a sync */
	pm_imap_hdr rowh, curh;         /* a list row, the open message */
	pm_imap_msg msg;
	pm_imap_body body;
	pm_imap_body body0;             /* body before "load the rest", to run it again */
} mail_state;

static mail_state *ms;
static char *text;              /* decoded body, Latin-1, LF line ends */
static UInt16 *lines;           /* start of each wrapped line in text */
static pm_tls *tls;             /* direct path only */
static pm_rand *rnd;
static pm_conn_psk *cps;        /* the IMAP connection's paired link, while it's open */
#ifndef PM_NO_DIRECT_TLS
static unsigned char *tlsbuf;
#endif

static Boolean active, net_logged;
static pm_sess sess;            /* the IMAP session, kept open between actions */
static Boolean labels_due;      /* LIST on the next session opened */
static const char *op_what;     /* what an op was doing when it failed */
static int op_new;              /* new headers from the last sync */
static UInt32 sync_t0;          /* when it started, after any connecting */
static Boolean quiet;           /* a failed connect is only logged (a queued change waits) */
static Boolean cache_ok;        /* the cache is open */
static Boolean body_restart;    /* the cached text has to be fetched again to go on */
static Boolean loading;         /* a body fetch is running: the view's last row says so */
static unsigned long exists;    /* messages in the folder as of the last sync, 0 if none yet */
Boolean ready;                  /* buffers allocated and the account loaded */
int screen;
int nhdr, sel, ltop;            /* list */
static int cur;                 /* message open, index into hdr */
int lsel;                       /* label screen: the selected folder */
static UInt32 textlen;
static UInt16 nlines, vtop;     /* view */
#define ERR_LINE 160   /* a log line with a folder name, an error text and its number */
static char att[160];           /* attachment line, "" if none */
char status[100];               /* right side of the list's header row */
static const char *prog_what;
static Boolean was_online;
Boolean status_err;             /* status is an error, shown across the header row */
static UInt16 acct_idx;         /* account shown */
UInt16 acct_n;                  /* accounts there are */
static UInt16 ndrafts;          /* drafts of the account shown */
static pm_imap_io conn_io;      /* pm_conn's own io, under timed_read */
static UInt32 read_ms;          /* time spent waiting in reads */
static char form_title[40];     /* the title tab's text; FrmSetTitle keeps the pointer */
static int drawn_for = -1;      /* the screen the form's title and buttons are drawn for */
static UInt8 arrows_now;        /* scroll arrows shown: 1 up, 2 down, 0x80 set */
Boolean head_due;               /* the title row has a status cleared but still shown */

static void draw_list(void);
static void to_main(void);
static void draw_view(void);
static void rows_update(int otop, int top, int osel, int at, UInt16 more);
static UInt16 rows_scroll(int from, int to, int by);
static void fmt_size(char *s, UInt32 n);
static UInt32 shown_bytes(void);

/* Drawing */

static void
erase(Coord x, Coord y, Coord w, Coord h)
{
	RectangleType r;

	r.topLeft.x = x;
	r.topLeft.y = y;
	r.extent.x = w;
	r.extent.y = h;
	WinEraseRectangle(&r, 0);
}

/* s drawn to end at x + w, cut to w. */
static void
draw_right(const char *s, Coord x, Coord y, Coord w)
{
	Int16 len, tw;

	len = (Int16)StrLen(s);
	tw = FntCharsWidth(s, len);
	if (tw > w) {
		WinDrawTruncChars(s, len, x, y, w);
	} else {
		WinDrawChars(s, len, (Coord)(x + w - tw), y);
	}
}

/* Where the notes on the title row start, past the tab. */
static Coord
head_x(void)
{
	FntSetFont(boldFont);
	return (Coord)(FntCharsWidth(form_title, (Int16)StrLen(form_title)) + 16);
}

/* The title row past the tab: left and right in plain, or an error in bold across it. */
static void
draw_head(const char *left, const char *right)
{
	Coord x;

	head_due = false;
	x = head_x();
	erase(x, 0, SCR_W - x, HEAD_H);
	if (status_err && screen != SCR_LOG) {
		FntSetFont(boldFont);
		WinDrawTruncChars(status, (Int16)StrLen(status), x, 0, SCR_W - 2 - x);
	} else {
		FntSetFont(stdFont);
		if (x < HEAD_SPLIT - 6) {
			WinDrawTruncChars(left, (Int16)StrLen(left), x, 0, HEAD_SPLIT - 6 - x);
		}
		draw_right(right, HEAD_SPLIT, 0, SCR_W - HEAD_SPLIT - 2);
	}
}

/* A progress or status note over the right of the title row. */
static void
draw_status(const char *s)
{
	erase(HEAD_SPLIT, 0, SCR_W - HEAD_SPLIT, HEAD_H);
	FntSetFont(stdFont);
	draw_right(s, HEAD_SPLIT, 0, SCR_W - HEAD_SPLIT - 2);
}

/* pm_palm_status lines ("Looking up ..."): logged, and on the log screen when it's up. */
static void
net_status(const char *msg)
{
	if (say_on_screen) {
		say(msg);
	} else {
		applog(msg);
	}
}

/* Called as pm_imap reads; the progress dialog's Escape or Cancel stops the command. */
static int
progress(void *ctx, unsigned long bytes)
{
	(void)ctx;
	pm_palm_stir((UInt32)bytes);
	return prog_alive() ? 1 : 0;
}

/* The progress dialog for work that waits on the network. */
static void
busy(const char *title)
{
	prog_begin(title);
}

/* Connection */

static void tls_free(void);

/* The random generator for the direct and paired paths. PM_OK, or what failed. */
static int
rnd_alloc(void)
{
	int err;

	if (rnd != NULL) {
		return PM_OK;
	}
	rnd = (pm_rand *)pm_palm_new(sizeof *rnd);
	if (rnd == NULL) {
		return PM_ERR_NOMEM;
	}
	err = pm_rand_init(rnd);
	if (err != PM_OK) {
		MemSet(rnd, sizeof *rnd, 0);
		MemPtrFree(rnd);
		rnd = NULL;
	}
	return err;
}

static void
rnd_free(void)
{
	if (rnd != NULL) {
		MemSet(rnd, sizeof *rnd, 0);
		MemPtrFree(rnd);
		rnd = NULL;
	}
}

/*
 * The PSK state for a paired connection, allocated with it (about
 * 6.5 KB) and freed when it closes. NULL if it can't be had.
 */
static pm_conn_psk *
psk_new(int *err)
{
	pm_conn_psk *ps;

	*err = rnd_alloc();
	if (*err != PM_OK) {
		return NULL;
	}
	ps = (pm_conn_psk *)pm_palm_new(sizeof *ps);
	if (ps == NULL) {
		*err = PM_ERR_NOMEM;
		return NULL;
	}
	MemSet(ps, sizeof *ps, 0);
	return ps;
}

/* Frees what psk_new gave, after pm_conn_close has wiped it. */
static void
psk_free(pm_conn_psk **ps)
{
	if (*ps != NULL) {
		MemSet(*ps, sizeof **ps, 0);
		MemPtrFree(*ps);
		*ps = NULL;
	}
}

/* Logs how a paired connection went. */
static void
say_psk(const pm_conn *c)
{
	if (c->cfg.pair.id[0] == 0) {
		return;
	}
	applog(c->psk_full ? "Secure link: full handshake"
		: c->psk_resumed ? "Secure link: ticket"
		: c->psk_offered ? "Secure link: ticket refused, paired key"
		: "Secure link: paired key");
}

#ifdef PM_NO_DIRECT_TLS
/* 68k builds go through Pollen only; account_load never gives the direct path. */
static int
tls_alloc(void)
{
	return PM_ERR_PARAM;
}

static void
tls_free(void)
{
	rnd_free();
}

static void
tls_reset(void)
{
}
#else
/* The TLS state for the direct path. PM_OK, or what failed, with nothing left allocated. */
static int
tls_alloc(void)
{
	int err;

	tls = (pm_tls *)pm_palm_new(sizeof *tls);
	tlsbuf = (unsigned char *)pm_palm_new(TLS_BUFSIZE);
	if (tls == NULL || tlsbuf == NULL) {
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
	if (tlsbuf != NULL) {
		MemSet(tlsbuf, TLS_BUFSIZE, 0);
		MemPtrFree(tlsbuf);
	}
	rnd_free();
	if (tls != NULL) {
		MemSet(tls, sizeof *tls, 0);   /* holds the session keys */
		MemPtrFree(tls);
	}
	tlsbuf = NULL;
	tls = NULL;
}

/* Ready the TLS state for a new connection. */
static void
tls_reset(void)
{
	if (tls != NULL) {
		pm_tls_init(tls, tlsbuf, TLS_BUFSIZE);
	}
}
#endif

/* pm_conn's read, timed, to tell waiting on the network from the rest. */
static long
timed_read(void *ctx, void *buf, unsigned long len)
{
	UInt32 t0;
	long r;

	t0 = pm_plat_msec();
	r = conn_io.read(ctx, buf, len);
	read_ms += pm_plat_msec() - t0;
	return r;
}

/* pm_sess's close: LOGOUT if asked and the session is sound, then drop the connection. */
static void
sess_close(pm_sess *s, int logout)
{
	(void)s;
	if (logout && ms->im.err == PM_OK) {
		prog_what = "Logout";
		prog_stage("Logging out");
		pm_imap_logout(&ms->im);
	}
	pm_conn_close(&ms->conn);
	psk_free(&cps);
}

static void
session_close(Boolean logout)
{
	pm_sess_close(&sess, logout);
}

/*
 * Reports what failed. On the log screen it shows the error, the
 * server's text and any [ALERT]; with a list or message showing it goes
 * on the header row in plain words and the details to the log. Drops
 * the connection if it can't go on.
 */
static void
fail(const char *what, int err)
{
	char s[40 + PM_IMAP_TEXT + PM_IMAP_CODE];
	pm_imap *im;
	Boolean log;

	im = &ms->im;
	log = screen == SCR_LOG;
	StrPrintF(s, "%s: %s (%ld)", what, pm_err_text(err), (long)err);
	say(s);
	if (quiet) {
		/* Only a background send: what it was for is kept, and goes later. */
		if (sess.online && (im->err != PM_OK || !im->selected)) {
			session_close(false);
		}
		applog("Not connected, it waits");
		return;
	}
	if (!log) {
		StrPrintF(status, "%s: %s", what, pm_err_text(err));
		if (sess.online && im->text[0] != 0 && err != PM_ERR_CANCEL) {
			StrNCopy(status + StrLen(status), ": ",
				(Int16)(sizeof status - 1 - StrLen(status)));
			StrNCopy(status + StrLen(status), im->text,
				(Int16)(sizeof status - 1 - StrLen(status)));
		}
		status[sizeof status - 1] = 0;
		status_err = true;
		StrPrintF(s, "Header: %s", status);
		applog(s);
	}
	if (sess.online && (im->code[0] != 0 || im->text[0] != 0)) {
		StrPrintF(s, "Server: %s%s%s%s", im->code[0] != 0 ? "[" : "", im->code,
			im->code[0] != 0 ? "] " : "", im->text);
		say(s);
	}
	if (sess.online && im->alert[0] != 0) {
		StrPrintF(s, "Alert: %s", im->alert);
		say(s);
	}
	if (sess.online && (im->err != PM_OK || !im->selected)) {
		session_close(false);
	}
	say_heap("after error");
	say_stack();
	applog("Failed");
	if (err != PM_ERR_CANCEL) {
		if (log) {
			StrPrintF(s, "%s: %s", what, pm_err_text(err));
		}
		prog_fail(log ? s : status);
	}
	if (log) {
		draw_status(nhdr > 0 ? "Enter connects again, Esc back to the list"
			: "Enter connects again");
	} else {
		head_refresh();
	}
}

static void
say_took(const char *what, UInt32 t0, const char *more)
{
	char s[120], a[16];

	fmt_ms(a, pm_plat_msec() - t0);
	StrPrintF(s, "%s %s s%s", what, a, more);
	say(s);
}

/*
 * Sends what's waiting in the queue (only uid's if not 0) on the open
 * session and logs it. A connection that failed is left to the caller,
 * with im.err set; a failed write of the queue only means it's sent again.
 */
static int
queue_send(unsigned long uid, int *sent)
{
	char s[ERR_LINE], a[16];
	UInt32 t0;
	int err;

	*sent = 0;
	if (!sess.online || pm_queue_count(&ms->queue, ms->folder) == 0) {
		return PM_OK;
	}
	prog_what = "Changes";
	prog_stage("Sending changes");
	t0 = pm_plat_msec();
	err = pm_queue_send(&ms->queue, &ms->im, &ms->cache, ms->folder, uid, sent);
	fmt_ms(a, pm_plat_msec() - t0);
	/* A given-up entry empties the folder for a refetch. */
	nhdr = pm_cache_count(&ms->cache);
	if (sel >= nhdr) {
		sel = nhdr > 0 ? nhdr - 1 : 0;
	}
	if (ltop > sel) {
		ltop = sel;
	}
	StrPrintF(s, "Changes %s s: %ld sent, %ld waiting", a, (long)*sent,
		(long)pm_queue_count(&ms->queue, ms->folder));
	if (err != PM_OK) {
		StrPrintF(s + StrLen(s), ", %s (%ld)", pm_err_text(err), (long)err);
	}
	say(s);
	return err == PM_ERR_STORE ? PM_OK : err;
}

/* Sending what's queued for one message (*(unsigned long *)arg) as a session op. */
static int
op_queue(pm_sess *ss, void *arg)
{
	int sent;

	(void)ss;
	op_what = "Changes";
	return queue_send(*(unsigned long *)arg, &sent);
}

/*
 * Sends what's queued for uid now if there's a session (checked first if
 * it was idle, and opened again if it has gone); else it waits for the
 * next one. True if nothing for it is left waiting.
 */
static Boolean
queue_now(unsigned long uid)
{
	int err;

	if (!sess.online) {
		return false;
	}
	quiet = true;
	busy("Sending changes");
	err = pm_sess_run(&sess, op_queue, &uid, 1);
	prog_end();
	quiet = false;
	if (err != PM_OK && !sess.in_open && sess.online && ms->im.err != PM_OK) {
		session_close(false);
	}
	if (err != PM_OK && sess.in_open) {
		/* sess_open showed it; the change waits for the next connection. */
		return false;
	}
	return pm_queue_count(&ms->queue, ms->folder) == 0;
}

/* Flags of the open folder in the label list, 0 if it isn't there. */
static int
folder_flags(void)
{
	int i;

	i = pm_folders_find(&ms->folders, ms->folder);
	return i >= 0 ? ms->folders.b[i].flags : 0;
}

/* Is the open folder the archive (PM_BOX_ALL) or Trash (PM_BOX_TRASH)? Gmail's names if not listed yet. */
static Boolean
folder_is(int which)
{
	if (which == PM_BOX_ALL && ms->im.specials) {
		return StrCompare(ms->folder, ms->im.allmail) == 0;
	}
	if (folder_flags() & (which == PM_BOX_ALL ? PM_BOX_ALL | PM_BOX_ARCHIVE : which)) {
		return true;
	}
	return StrCompare(ms->folder, which == PM_BOX_ALL ? "[Gmail]/All Mail"
		: "[Gmail]/Trash") == 0;
}

/*
 * Makes name the open folder: its cache directory, kept as the one to
 * open next launch, with what's queued for it applied. PM_OK or the
 * cache's error, which leaves the folder as it was.
 */
static int
set_folder(const char *name)
{
	char s[ERR_LINE], db[32];
	int err;

	err = pm_cache_folder(&ms->cache, name);
	if (err != PM_OK) {
		StrPrintF(s, "Cache %s: %s (%ld)", name, pm_err_text(err), (long)err);
		say(s);
		pm_cache_folder(&ms->cache, ms->folder);
		return err;
	}
	if (StrCompare(name, ms->folder) != 0) {
		StrCopy(ms->folder, name);
		account_labels_name(ms->acct.address, db);
		pm_folders_save_cur(name, db);
	}
	pm_queue_apply(&ms->queue, &ms->cache, ms->folder);
	nhdr = pm_cache_count(&ms->cache);
	exists = 0;
	sel = 0;
	ltop = 0;
	StrPrintF(s, "Folder %s: %ld headers, %ld bodies cached", name, (long)nhdr,
		(long)pm_cache_body_count(&ms->cache));
	say(s);
	return PM_OK;
}

/* LIST the folders into the label list and keep it. A refused LIST keeps the old one. */
static int
list_folders(void)
{
	char s[ERR_LINE], a[16], db[32], cur[PM_IMAP_BOX];
	UInt32 t0;
	int err;

	prog_what = "Labels";
	prog_stage("Getting the labels");
	t0 = pm_plat_msec();
	account_labels_name(ms->acct.address, db);
	err = pm_imap_list(&ms->im, ms->folders.b, PM_FOLDERS_MAX, &ms->folders.n,
		&ms->folders.delim);
	fmt_ms(a, pm_plat_msec() - t0);
	if (err != PM_OK) {
		pm_folders_load(&ms->folders, cur, db);
		StrPrintF(s, "Labels %s s: %s (%ld)", a, pm_err_text(err), (long)err);
		say(s);
		return err == PM_ERR_IMAP_NO || err == PM_ERR_IMAP_BAD ? PM_OK : err;
	}
	pm_folders_order(&ms->folders);
	pm_folders_save(&ms->folders, db);
	labels_due = false;
	StrPrintF(s, "Labels %s s: %ld", a, (long)ms->folders.n);
	say(s);
	return PM_OK;
}

/* SELECT the open folder. One that's gone falls back to INBOX. */
static int
select_folder(void)
{
	char s[60 + PM_IMAP_BOX];
	UInt32 t0;
	int err;

	prog_what = "Select";
	prog_stage("Opening the folder");
	t0 = pm_plat_msec();
	err = pm_imap_select(&ms->im, ms->folder);
	if (err == PM_ERR_NOMAILBOX && StrCompare(ms->folder, "INBOX") != 0) {
		StrPrintF(s, "Select %s: gone, back to INBOX", ms->folder);
		say(s);
		if (set_folder("INBOX") == PM_OK) {
			err = pm_imap_select(&ms->im, ms->folder);
		}
	}
	if (err != PM_OK) {
		return err;
	}
	StrPrintF(s, "Select %s", ms->folder);
	StrPrintF(s + 60, ": %lu messages, uidnext %lu", ms->im.exists, ms->im.uidnext);
	say_took(s, t0, s + 60);
	return PM_OK;
}

/*
 * pm_sess's open: connect, greeting, login, LIST (when the label list is
 * due), the queue of other folders, select, then the folder's queue.
 * PM_OK, or the error shown.
 */
static int
sess_open(pm_sess *ss)
{
	pm_conn_cfg cfg;
	pm_imap_io io;
	pm_imap *im;
	char s[120], a[16], b[16];
	UInt32 t0, net_ms;
	Err nerr;
	int err, n;

	im = &ms->im;
	if (screen != SCR_LOG) {
		say_on_screen = false;
	}
	if (ss->why == PM_SESS_IDLE) {
		StrPrintF(s, "Session gone after %lu s idle, connecting again",
			(unsigned long)((pm_plat_msec() - ss->last) / 1000UL));
		applog(s);
	} else if (ss->why == PM_SESS_DROPPED) {
		applog("Connection dropped mid-way, connecting again");
	} else if (ss->why == PM_SESS_SLEPT) {
		applog("Woke from sleep, connecting again");
	} else if (ss->why == PM_SESS_LINK) {
		applog("Link down, connecting again");
	} else if (was_online) {
		applog("Connecting again");
	}
	if (!account_ready(&ms->acct)) {
		/* Start again on the lock form leaves accounts with no password. */
		fail("Login", PM_ERR_NOPASS);
		return PM_ERR_NOPASS;
	}
	account_conn_cfg(&ms->acct, &cfg);
	if (cfg.via == PM_VIA_DIRECT && tls == NULL) {
		err = tls_alloc();
		if (err != PM_OK) {
			fail(err == PM_ERR_NOMEM ? "Connect" : "Random", err);
			return err;
		}
	}
	tls_reset();

	prog_stage("Connecting");
	t0 = pm_plat_msec();
	nerr = pm_palm_net_open();
	net_ms = pm_plat_msec() - t0;
	if (nerr != errNone) {
		StrPrintF(s, "NetLib open failed: 0x%lx", (unsigned long)nerr);
		say(s);
		fail("Connect", PM_ERR_CONNECT);
		return PM_ERR_CONNECT;
	}
	if (!net_logged) {
		say_heap("NetLib open");
		net_logged = true;
	}

	psk_free(&cps);
	if (cfg.pair.id[0] != 0) {
		cps = psk_new(&err);
		if (cps == NULL) {
			fail("Connect", err);
			return err;
		}
	}
	pm_conn_init(&ms->conn, &cfg, tls, rnd);
	pm_conn_set_psk(&ms->conn, cps);
	err = pm_conn_open(&ms->conn, ms->acct.imap_host, ms->acct.imap_port,
		TIMEOUT_MS);
	if (err != PM_OK) {
		pm_conn_close(&ms->conn);
		psk_free(&cps);
		fail(cfg.via == PM_VIA_DIRECT ? "TLS" : "Connect", err);
		return err;
	}
	say_psk(&ms->conn);
	if (ms->conn.psk_full) {
		mail_note_dhe();
	}
	fmt_ms(a, ms->conn.connect_ms);
	fmt_ms(b, ms->conn.ready_ms);
	StrPrintF(s, cfg.via == PM_VIA_DIRECT ? "Connect %s s, handshake %s s"
		: "Connect %s s, OK %s s later", a, b);
	say(s);
	/* Where a connect's time goes, in ms: NetLib open (PPP up), TCP, the PSK handshake, OK. */
	StrPrintF(s, "Connect ms: NetLib %lu, TCP %lu, handshake %lu (%s), OK %lu",
		(unsigned long)net_ms, ms->conn.connect_ms, ms->conn.hs_ms,
		cfg.pair.id[0] == 0 ? "none" : ms->conn.psk_full ? "full"
		: ms->conn.psk_resumed ? "ticket" : "paired key",
		ms->conn.ready_ms - ms->conn.hs_ms);
	applog(s);
	sess.online = true;
	was_online = true;
	pm_sess_used(&sess);

	pm_imap_io_conn(&conn_io, &ms->conn);
	io = conn_io;
	io.read = timed_read;
	pm_imap_init(im, &io);
	im->progress = progress;

	prog_what = "Greeting";
	prog_stage("Logging in");
	t0 = pm_plat_msec();
	err = pm_imap_greeting(im);
	if (err != PM_OK) {
		fail("Greeting", err);
		return err;
	}
	say_took("Greeting", t0, "");

	prog_what = "Login";
	t0 = pm_plat_msec();
	err = pm_imap_login(im, ms->acct.address, ms->acct.password);
	if (err != PM_OK) {
		fail("Login", err);
		return err;
	}
	say_took("Login", t0, "");
	status[0] = 0;
	if (im->alert[0] != 0) {
		StrPrintF(s, "Alert: %s", im->alert);
		say(s);
		StrNCopy(status, s, sizeof status - 1);
		status[sizeof status - 1] = 0;
	}

	if (labels_due) {
		err = list_folders();
		if (err != PM_OK) {
			fail("Labels", err);
			return err;
		}
	} else if (!pm_folders_specials(&ms->folders, im)) {
		applog("No labels kept, or Gmail's lack Trash or All Mail");
	}
	if (pm_queue_count(&ms->queue, NULL) > pm_queue_count(&ms->queue, ms->folder)) {
		prog_what = "Changes";
		prog_stage("Sending changes");
		t0 = pm_plat_msec();
		err = pm_queue_send_others(&ms->queue, im, &ms->cache, ms->folder, &n);
		fmt_ms(a, pm_plat_msec() - t0);
		StrPrintF(s, "Other folders' changes %s s: %ld sent, %ld waiting", a, (long)n,
			(long)(pm_queue_count(&ms->queue, NULL) - pm_queue_count(&ms->queue, ms->folder)));
		say(s);
		if (err != PM_OK && err != PM_ERR_STORE) {
			fail("Changes", err);
			return err;
		}
	}

	err = select_folder();
	if (err != PM_OK) {
		fail("Select", err);
		return err;
	}

	err = queue_send(0, &n);
	if (err != PM_OK) {
		fail("Changes", err);
		return err;
	}
	return PM_OK;
}

/*
 * A session ready to use: connects if there's none, and checks one idle
 * a while with NOOP, connecting again quietly if it has gone. False if
 * it can't, with the error shown.
 */
static Boolean
ensure_online(void)
{
	prog_what = "Check";
	if (sess.online) {
		prog_stage("Checking the connection");
	}
	return pm_sess_ready(&sess) == PM_OK;
}

/*
 * Runs op on a ready session (see pm_sess_run; safe ops run again once
 * on a new session if the connection drops). Shows op's error under
 * op_what unless opening the session failed, which showed its own.
 */
static int
sess_run(int (*op)(pm_sess *s, void *arg), void *arg, Boolean safe)
{
	int err;

	op_what = "Connect";
	err = pm_sess_run(&sess, op, arg, safe);
	if (sess.retries > 0 && sess.why == PM_SESS_DROPPED && err == PM_OK) {
		applog("Done on the new connection");
	}
	if (err != PM_OK && !sess.in_open) {
		fail(op_what, err);
	}
	return err;
}

/* List */

/* The address, with "(1 of 2)" when there are more accounts. */
static void
title_left(char *l)
{
	if (acct_n > 1) {
		StrPrintF(l, "%s (%lu of %lu)", ms->acct.address,
			(unsigned long)acct_idx + 1, (unsigned long)acct_n);
	} else {
		StrCopy(l, ms->acct.address);
	}
}

/* The title tab's text for screen scr: the folder, "Labels" or "pMail", cut to TITLE_W. */
static void
title_for(int scr, char *t)
{
	char f[PM_IMAP_BOX];
	Int16 w, n;
	Boolean fits;

	if (!ready || scr == SCR_LOG) {
		StrCopy(t, "pMail");
		return;
	}
	if (scr == SCR_LABELS) {
		StrCopy(t, "Labels");
		return;
	}
	pm_folders_show(ms->folder, folder_flags(), ms->folders.delim, f, sizeof f);
	FntSetFont(boldFont);
	w = TITLE_W;
	n = (Int16)StrLen(f);
	FntCharsInWidth(f, &w, &n, &fits);
	if (n > (Int16)sizeof form_title - 4) {
		n = (Int16)sizeof form_title - 4;
	}
	MemMove(t, f, n);
	t[n] = 0;
	if (n < (Int16)StrLen(f)) {
		StrCat(t, "...");
	}
}

/* The buttons each screen shows; the scroll arrows go with all but the log. */
static const UInt16 btn_ids[] = {
	BtnGetMail, BtnNew, BtnLabels, BtnDone, BtnReply, BtnPrev, BtnNext,
	BtnScrUp, BtnScrDown
};

static Boolean
btn_on(int scr, UInt16 id)
{
	switch (scr) {
	case SCR_LIST:
		return id == BtnGetMail || id == BtnNew || id == BtnLabels || id >= BtnScrUp;
	case SCR_VIEW:
		return (id >= BtnDone && id <= BtnNext) || id >= BtnScrUp;
	default:
		return false;
	}
}

/*
 * Would chrome(scr) change the title or buttons, erasing the screen?
 * Partial drawing draws the whole screen instead when it would.
 */
static Boolean
chrome_due(int scr)
{
	FormPtr f;
	char t[sizeof form_title];

	f = FrmGetActiveForm();
	if (f == NULL || FrmGetFormId(f) != MainForm) {
		return false;
	}
	title_for(scr, t);
	return scr != drawn_for || StrCompare(t, form_title) != 0;
}

/*
 * The form's title and buttons for screen scr, erasing the screen when
 * they change. Only while MainForm is the active form.
 */
static void
chrome(int scr)
{
	FormPtr f;
	char t[sizeof form_title];
	UInt16 i;

	if (!chrome_due(scr)) {
		return;
	}
	f = FrmGetActiveForm();
	title_for(scr, t);
	for (i = 0; i < sizeof btn_ids / sizeof btn_ids[0]; i ++) {
		CtlSetUsable((ControlType *)FrmGetObjectPtr(f, FrmGetObjectIndex(f, btn_ids[i])),
			btn_on(scr, btn_ids[i]));
	}
	StrCopy(form_title, t);
	FrmSetTitle(f, form_title);
	WinEraseWindow();
	FrmDrawForm(f);
	drawn_for = scr;
	arrows_now = 0;
}

/* The scroll arrows, black when there's more that way and grey and off when not. */
static void
arrows(Boolean up, Boolean down)
{
	FormPtr f;
	ControlType *c;
	UInt8 now;

	now = (UInt8)(0x80 | (up ? 1 : 0) | (down ? 2 : 0));
	f = FrmGetActiveForm();
	if (now == arrows_now || f == NULL || FrmGetFormId(f) != MainForm) {
		return;
	}
	arrows_now = now;
	c = (ControlType *)FrmGetObjectPtr(f, FrmGetObjectIndex(f, BtnScrUp));
	CtlSetLabel(c, up ? "\001" : "\003");
	CtlSetEnabled(c, up);
	c = (ControlType *)FrmGetObjectPtr(f, FrmGetObjectIndex(f, BtnScrDown));
	CtlSetLabel(c, down ? "\002" : "\004");
	CtlSetEnabled(c, down);
}

static void
list_head(void)
{
	char l[PM_IMAP_USER_MAX + 40], r[48];

	chrome(SCR_LIST);
	title_left(l);
	r[0] = 0;
	if (status[0] != 0) {
		StrNCopy(r, status, sizeof r - 1);
		r[sizeof r - 1] = 0;
	} else if (nhdr > 0) {
		StrPrintF(r, "%ld of %ld", (long)sel + 1, (long)nhdr);
		if (exists > (unsigned long)nhdr) {
			StrPrintF(r + StrLen(r), ", %lu in all", exists);
		}
		if (ndrafts > 0) {
			StrPrintF(r + StrLen(r), ", %lu draft%s", (unsigned long)ndrafts,
				ndrafts > 1 ? "s" : "");
		}
	}
	draw_head(l, r);
}

static void
view_head(void)
{
	char l[PM_IMAP_USER_MAX + 40], r[64], a[16], b[16];

	chrome(SCR_VIEW);
	title_left(l);
	if (status[0] != 0) {
		StrNCopy(r, status, sizeof r - 1);
		r[sizeof r - 1] = 0;
	} else {
		StrPrintF(r, "%ld of %ld", (long)cur + 1, (long)nhdr);
		if (ms->body.more) {
			fmt_size(a, shown_bytes());
			fmt_size(b, ms->body.size);
			StrPrintF(r + StrLen(r), ", %s of %s", a, b);
		}
	}
	draw_head(l, r);
}

/* The title row, or the whole screen when the form's title has to change. */
void
head_refresh(void)
{
	if (screen == SCR_LIST) {
		if (chrome_due(SCR_LIST)) {
			draw_list();
		} else {
			list_head();
		}
	} else if (screen == SCR_VIEW) {
		if (chrome_due(SCR_VIEW)) {
			draw_view();
		} else {
			view_head();
		}
	} else if (screen == SCR_LABELS) {
		labels_head();
	}
}

static void
draw_row(int i)
{
	RectangleType r;
	pm_imap_hdr *h;
	const char *subj;
	Coord y;

	y = (Coord)(ROW_TOP + (i - ltop) * ROW_H);
	erase(0, y, SCR_W, ROW_H);
	h = &ms->rowh;
	if (pm_cache_hdr(&ms->cache, i, h) != PM_OK) {
		return;
	}
	FntSetFont((h->flags & PM_IMAP_SEEN) ? stdFont : boldFont);
	if (!(h->flags & PM_IMAP_SEEN)) {
		WinDrawChar(0x95, COL_MARK, y);   /* bullet */
	}
	WinDrawTruncChars(h->from, (Int16)StrLen(h->from), COL_FROM, y, W_FROM);
	subj = h->subject[0] != 0 ? h->subject : "(no subject)";
	WinDrawTruncChars(subj, (Int16)StrLen(subj), COL_SUBJ, y, W_SUBJ);
	draw_right(h->date, SCR_W - W_DATE - 3, y, W_DATE);
	if (i == sel) {
		r.topLeft.x = 0;
		r.topLeft.y = y;
		r.extent.x = SCR_W;
		r.extent.y = ROW_H;
		WinInvertRectangle(&r, 0);
	}
}

static void
draw_list(void)
{
	int i;

	list_head();
	erase(0, ROW_TOP, SCR_W, ROWS * ROW_H);
	arrows(ltop > 0, ltop + ROWS < nhdr);
	if (nhdr == 0) {
		FntSetFont(stdFont);
		WinDrawChars("No messages", 11, TEXT_X, ROW_TOP);
		return;
	}
	for (i = ltop; i < nhdr && i < ltop + ROWS; i ++) {
		draw_row(i);
	}
}

/* Selects row to, scrolling the list to show it. */
static void
list_select(int to)
{
	if (to < 0) {
		to = 0;
	}
	if (to >= nhdr) {
		to = nhdr - 1;
	}
	sel = to;
	if (sel < ltop) {
		ltop = sel;
	} else if (sel >= ltop + ROWS) {
		ltop = sel - ROWS + 1;
	}
}

/* The list after the top was otop and the selection osel: only the rows that change. */
void
list_shown(int otop, int osel)
{
	if (drawn_for != SCR_LIST || chrome_due(SCR_LIST)) {
		draw_list();
		return;
	}
	list_head();
	arrows(ltop > 0, ltop + ROWS < nhdr);
	rows_update(otop, ltop, osel, sel, 0);
}

void
list_move(int to)
{
	int otop, osel;

	if (nhdr == 0) {
		return;
	}
	otop = ltop;
	osel = sel;
	list_select(to);
	list_shown(otop, osel);
}

/*
 * The sync as a session op: on a session that was already open, SELECT
 * again for a fresh count and send the queue (a new one has done both),
 * then fetch what's new. Safe to run again.
 */
static int
op_sync(pm_sess *ss, void *arg)
{
	int err, n;

	(void)arg;
	if (!ss->fresh) {
		op_what = "Select";
		err = select_folder();
		if (err != PM_OK) {
			return err;
		}
		op_what = "Changes";
		err = queue_send(0, &n);
		if (err != PM_OK) {
			return err;
		}
	}
	op_what = "Sync";
	prog_what = "Sync";
	prog_stage("Getting new mail");
	read_ms = 0;
	sync_t0 = pm_plat_msec();
	return pm_cache_sync(&ms->cache, &ms->im, ms->hdr, PAGE_HDRS, &op_new);
}

/* Connects if needed, then fetches what's new into the cache and shows the list. */
void
reload(void)
{
	char s[100], a[16], b[16];
	Boolean was_list;
	int err, n;

	busy("Getting mail");
	err = sess_run(op_sync, NULL, true);
	prog_end();
	if (err != PM_OK) {
		return;
	}
	n = op_new;
	/* What's still queued stays out of the list (or read) whatever the server said. */
	pm_queue_apply(&ms->queue, &ms->cache, ms->folder);
	exists = ms->im.exists;
	nhdr = pm_cache_count(&ms->cache);
	fmt_ms(a, pm_plat_msec() - sync_t0);
	fmt_ms(b, read_ms);
	StrPrintF(s, "Sync %s s (reading %s s), %ld new, %ld cached, %lu bytes", a, b,
		(long)n, (long)nhdr, ms->im.rx);
	say(s);
	say_heap("with the list");
	say_stack();

	status[0] = 0;
	status_err = false;
	if (ms->im.alert[0] != 0) {
		StrPrintF(status, "Alert: %s", ms->im.alert);
	} else if (n > 0) {
		StrPrintF(status, "%ld new", (long)n);
	}
	/* Keep the same message selected when new ones came in above it. */
	was_list = screen == SCR_LIST;
	if (was_list && sel > 0 && n > 0 && n < PAGE_HDRS) {
		ltop += n;
		list_select(sel + n);
	} else {
		sel = 0;
		ltop = 0;
	}
	screen = SCR_LIST;
	to_main();
	say_on_screen = false;
	draw_list();
	applog("Showing list");
}

/* Message view */

/* Control characters (tabs and the like) as spaces. */
static void
clean_text(char *p, UInt32 n)
{
	for (; n > 0; p ++, n --) {
		if ((UInt8)*p < 0x20 && *p != '\n') {
			*p = ' ';
		}
	}
}

static void
wrap(void)
{
	UInt32 pos;
	UInt16 n;

	FntSetFont(stdFont);
	nlines = 0;
	pos = 0;
	while (pos < textlen && nlines < LINES_MAX) {
		lines[nlines ++] = (UInt16)pos;
		n = FntWordWrap(text + pos, TEXT_W);
		if (n == 0) {
			n = 1;
		}
		pos += n;
	}
}

/* Size as sent to roughly the file's own size. */
static UInt32
part_bytes(const pm_imap_part *p)
{
	return p->enc == PM_TE_BASE64 ? p->size / 4 * 3 : p->size;
}

static void
fmt_size(char *s, UInt32 n)
{
	if (n < 1024) {
		StrPrintF(s, "%lu bytes", (unsigned long)n);
	} else {
		StrPrintF(s, "%lu KB", (unsigned long)((n + 512) / 1024));
	}
}

static void
make_att(void)
{
	pm_imap_part *p;
	char s[PM_IMAP_NAME + 48], z[16];
	UInt16 len;
	int i, n;

	att[0] = 0;
	n = 0;
	for (i = 0; i < ms->msg.nparts; i ++) {
		p = &ms->msg.part[i];
		if (!p->attach) {
			continue;
		}
		fmt_size(z, part_bytes(p));
		if (p->name[0] != 0) {
			StrPrintF(s, "%s%s (%s)", n == 0 ? "Attached: " : ", ", p->name, z);
		} else {
			StrPrintF(s, "%s%s/%s (%s)", n == 0 ? "Attached: " : ", ", p->type,
				p->subtype, z);
		}
		len = (UInt16)StrLen(att);
		StrNCopy(att + len, s, (Int16)(sizeof att - 1 - len));
		att[sizeof att - 1] = 0;
		n ++;
	}
	if (ms->msg.dropped > 0) {
		StrPrintF(s, "%s%ld more parts not listed", n == 0 ? "" : ", ",
			(long)ms->msg.dropped);
		len = (UInt16)StrLen(att);
		StrNCopy(att + len, s, (Int16)(sizeof att - 1 - len));
		att[sizeof att - 1] = 0;
	}
}

static Boolean
has_footer(void)
{
	return ms->msg.text < 0 || ms->body.more;
}

/* To and Cc have a row, if the reply fields came. */
static Boolean
has_tocc(void)
{
	return ms->msg.env.have && (ms->msg.env.to[0] != 0 || ms->msg.env.cc[0] != 0);
}

/* Rows above the text: from and date, To and Cc, subject, attachments if any. */
static UInt16
hdr_rows(void)
{
	return (UInt16)(2 + has_tocc() + (att[0] != 0));
}

/* "To: ..." or "Cc: ..." cut to w. */
static void
draw_list_field(const char *name, const char *v, Coord x, Coord y, Coord w)
{
	char s[PM_ENV_LIST + 8];

	StrPrintF(s, "%s: %s", name, v);
	WinDrawTruncChars(s, (Int16)StrLen(s), x, y, w);
}

/* Rows in the view: the header block, the text, then the footer. */
static UInt16
view_rows(void)
{
	return (UInt16)(hdr_rows() + nlines + has_footer());
}

/* Bytes as sent shown so far; a cut cached body counts its text instead. */
static UInt32
shown_bytes(void)
{
	return body_restart ? textlen : ms->body.offset;
}

/* No room left for another fetch (the fetch needs PM_TEXTDEC_OUT + 1). */
static Boolean
text_full(void)
{
	return TEXT_MAX - textlen <= PM_TEXTDEC_OUT + 1;
}

static void
view_row(UInt16 i, Coord y)
{
	char s[PM_IMAP_SUBJ + 20], a[16], b[16];
	UInt32 start, end;

	erase(0, y, SCR_W, ROW_H);
	if (i < hdr_rows()) {
		pm_imap_hdr *h = &ms->curh;
		const char *v;

		if (i > 0 && !has_tocc()) {
			i ++;
		}
		if (i == 1) {
			pm_imap_env *e = &ms->msg.env;

			FntSetFont(stdFont);
			if (e->to[0] != 0 && e->cc[0] != 0) {
				draw_list_field("To", e->to, TEXT_X, y, TEXT_W / 2 - 8);
				draw_list_field("Cc", e->cc, TEXT_X + TEXT_W / 2, y, TEXT_W / 2);
			} else if (e->to[0] != 0) {
				draw_list_field("To", e->to, TEXT_X, y, TEXT_W);
			} else {
				draw_list_field("Cc", e->cc, TEXT_X, y, TEXT_W);
			}
			return;
		}
		if (i == 0) {
			StrPrintF(s, "From: %s", h->from);
			FntSetFont(boldFont);
			WinDrawTruncChars(s, (Int16)StrLen(s), TEXT_X, y, TEXT_W - W_DATE - 10);
			FntSetFont(stdFont);
			draw_right(h->date, SCR_W - W_DATE - 3, y, W_DATE);
		} else if (i == 2) {
			v = h->subject[0] != 0 ? h->subject : "(no subject)";
			StrPrintF(s, "Subject: %s", v);
			FntSetFont(stdFont);
			WinDrawTruncChars(s, (Int16)StrLen(s), TEXT_X, y, TEXT_W);
		} else {
			FntSetFont(boldFont);
			WinDrawTruncChars(att, (Int16)StrLen(att), TEXT_X, y, TEXT_W);
		}
		return;
	}
	i = (UInt16)(i - hdr_rows());
	FntSetFont(stdFont);
	if (i < nlines) {
		start = lines[i];
		end = i + 1 < nlines ? lines[i + 1] : textlen;
		while (end > start && (text[end - 1] == '\n' || text[end - 1] == ' ')) {
			end --;
		}
		WinDrawTruncChars(text + start, (Int16)(end - start), TEXT_X, y, TEXT_W);
		return;
	}
	FntSetFont(boldFont);
	if (loading) {
		StrCopy(s, "Loading...");
	} else if (ms->msg.text < 0) {
		StrCopy(s, "No text in this message");
	} else if (text_full()) {
		fmt_size(a, shown_bytes());
		StrPrintF(s, "Cut off at %s, the limit for one message", a);
	} else {
		fmt_size(a, shown_bytes());
		fmt_size(b, ms->body.size);
		StrPrintF(s, "%s of %s loaded. Space loads the rest", a, b);
	}
	WinDrawTruncChars(s, (Int16)StrLen(s), TEXT_X, y, TEXT_W);
}

static void
draw_view(void)
{
	UInt16 i, n;

	view_head();
	erase(0, ROW_TOP, SCR_W, ROWS * ROW_H);
	n = view_rows();
	arrows(vtop > 0, vtop + ROWS < n);
	for (i = 0; i < ROWS && vtop + i < n; i ++) {
		view_row((UInt16)(vtop + i), (Coord)(ROW_TOP + i * ROW_H));
	}
}

void
view_scroll(int by)
{
	int top, max, otop;

	max = (int)view_rows() - ROWS;
	if (max < 0) {
		max = 0;
	}
	top = (int)vtop + by;
	if (top > max) {
		top = max;
	}
	if (top < 0) {
		top = 0;
	}
	if (drawn_for != SCR_VIEW || chrome_due(SCR_VIEW)) {
		vtop = (UInt16)top;
		draw_view();
		return;
	}
	if (head_due) {
		view_head();
	}
	if (top != vtop) {
		otop = vtop;
		vtop = (UInt16)top;
		arrows(vtop > 0, vtop + ROWS < view_rows());
		rows_update(otop, vtop, -1, -1, 0);
	}
}

static char body_line[120];     /* the last body fetch, for the log */

/* One body fetch of up to cap bytes onto the end of text. PM_OK or the error, not shown. */
static int
fetch_body(UInt32 cap, const char *what)
{
	char a[16], b[16];
	unsigned long len, from;
	UInt32 t0;
	int err;

	prog_what = what;
	from = ms->body.offset;
	t0 = pm_plat_msec();
	read_ms = 0;
	err = pm_imap_body_fetch(&ms->im, &ms->body, cap, text + textlen,
		TEXT_MAX - textlen, &len);
	if (err != PM_OK) {
		return err;
	}
	clean_text(text + textlen, len);
	textlen += len;
	fmt_ms(a, pm_plat_msec() - t0);
	fmt_ms(b, read_ms);
	StrPrintF(body_line, "%s %lu of %lu bytes in %s s (reading %s s), %lu characters%s",
		what, ms->body.offset - from, ms->body.size, a, b, len,
		ms->body.more ? ", more" : "");
	return PM_OK;
}

static void
say_showing(void)
{
	char s[40 + PM_IMAP_SUBJ];

	say_heap("with the message");
	say_stack();
	StrPrintF(s, "Showing uid %lu, %lu rows: %s", ms->curh.uid,
		(unsigned long)view_rows(), ms->curh.subject);
	applog(s);
}

/* Keeps the open message in the cache; a failure is only logged. */
static void
cache_body(void)
{
	char s[ERR_LINE];
	int err;

	err = pm_cache_body_put(&ms->cache, &ms->msg, &ms->body, text, textlen);
	if (err != PM_OK) {
		StrPrintF(s, "Cache write: %s (%ld)", pm_err_text(err), (long)err);
		say(s);
		if (err == PM_ERR_STORE) {
			StrCopy(status, "Storage full, not kept in the cache");
			status_err = false;
		}
	}
	/* Making room can drop the oldest headers. */
	nhdr = pm_cache_count(&ms->cache);
	if (sel >= nhdr) {
		sel = nhdr > 0 ? nhdr - 1 : 0;
	}
	if (cur >= nhdr) {
		cur = nhdr > 0 ? nhdr - 1 : 0;
	}
	if (ltop > sel) {
		ltop = sel;
	}
}

/* The form for the list, view and log screens, when the label form is up. */
static void
to_main(void)
{
	if (labels_form_active()) {
		form_swap(MainForm);
		drawn_for = -1;
		keys_menu_reset();
	}
}

/* Shows the list again, at the row last on screen. */
void
back_to_list(void)
{
	screen = SCR_LIST;
	to_main();
	say_on_screen = false;
	draw_list();
	applog("Showing list");
}

/*
 * Adds a change to the queue. When storage is full the cache gives way
 * (as its budget would) and it's tried once more.
 */
static int
queue_add(int op, unsigned long uid)
{
	int err;

	err = pm_queue_add(&ms->queue, op, ms->folder, pm_cache_uidvalidity(&ms->cache), uid);
	if (err == PM_ERR_STORE && pm_cache_squeeze(&ms->cache, 1024) == PM_OK) {
		applog("Queue: storage full, cache trimmed");
		err = pm_queue_add(&ms->queue, op, ms->folder, pm_cache_uidvalidity(&ms->cache), uid);
		nhdr = pm_cache_count(&ms->cache);
	}
	return err;
}

/* The open message is read: in the list now, and on the server now or when next connected. */
static void
mark_seen(void)
{
	char s[ERR_LINE];
	int err;

	if (ms->curh.flags & PM_IMAP_SEEN) {
		return;
	}
	ms->curh.flags |= PM_IMAP_SEEN;
	pm_cache_hdr_flags(&ms->cache, ms->curh.uid, ms->curh.flags);
	err = queue_add(PM_Q_SEEN, ms->curh.uid);
	if (err != PM_OK) {
		StrPrintF(s, "Mark read not kept: %s (%ld)", pm_err_text(err), (long)err);
		say(s);
		return;
	}
	queue_now(ms->curh.uid);
}

static UInt32 ms_struct;        /* the last structure fetch took */

/*
 * Fetching a message as a session op: its structure, then the first
 * body_cap of the text part. Starts afresh each time, so it's safe to
 * run again.
 */
static int
op_open(pm_sess *ss, void *arg)
{
	UInt32 t0;
	int err;

	(void)ss;
	(void)arg;
	textlen = 0;
	text[0] = 0;
	body_line[0] = 0;
	MemSet(&ms->body, sizeof ms->body, 0);
	op_what = "Structure";
	prog_what = "Structure";
	prog_stage("Opening the message");
	t0 = pm_plat_msec();
	err = pm_imap_structure(&ms->im, ms->curh.uid, &ms->msg);
	ms_struct = pm_plat_msec() - t0;
	if (err != PM_OK) {
		return err;
	}
	if (ms->msg.text >= 0) {
		pm_imap_body_init(&ms->body, &ms->msg, ms->msg.text);
		op_what = "Body";
		return fetch_body(account_body_cap(&ms->acct), "Body");
	}
	ms->body.uid = ms->curh.uid;   /* cached under its uid: attachments, empty complete body */
	return PM_OK;
}

void
open_msg(int i)
{
	pm_imap_part *p;
	char s[ERR_LINE], a[16];
	unsigned long len;
	UInt32 t0;
	int err, restart;

	if (i < 0 || i >= nhdr || pm_cache_hdr(&ms->cache, i, &ms->curh) != PM_OK) {
		return;
	}
	cur = i;
	list_select(i);
	textlen = 0;
	text[0] = 0;
	nlines = 0;
	vtop = 0;
	att[0] = 0;
	body_restart = false;

	/* Cached: no connection needed. */
	t0 = pm_plat_msec();
	err = pm_cache_body_get(&ms->cache, ms->curh.uid, &ms->msg, &ms->body, text,
		TEXT_MAX, &len, &restart);
	if (err == PM_OK) {
		textlen = len;
		body_restart = restart != 0;
		screen = SCR_VIEW;
		say_on_screen = false;
		make_att();
		wrap();
		mark_seen();
		draw_view();
		fmt_ms(a, pm_plat_msec() - t0);
		StrPrintF(s, "Open uid %lu from the cache in %s s, %lu characters",
			ms->curh.uid, a, len);
		say(s);
		say_showing();
		return;
	}
	if (err != PM_ERR_NOENT) {
		StrPrintF(s, "Cache read: %s (%ld)", pm_err_text(err), (long)err);
		say(s);
	}
	textlen = 0;
	text[0] = 0;
	MemSet(&ms->msg, sizeof ms->msg, 0);
	ms->msg.text = -1;
	MemSet(&ms->body, sizeof ms->body, 0);
	screen = SCR_VIEW;
	say_on_screen = false;
	loading = true;
	draw_view();

	busy("Opening the message");
	t0 = pm_plat_msec();
	err = ensure_online() ? sess_run(op_open, NULL, true) : PM_ERR_CONNECT;
	prog_end();
	loading = false;
	if (err != PM_OK) {
		ms->msg.text = -1;
		textlen = 0;
		text[0] = 0;
		back_to_list();
		return;
	}
	fmt_ms(a, ms_struct);
	if (ms->msg.text >= 0) {
		p = &ms->msg.part[ms->msg.text];
		StrPrintF(s, "Open uid %lu: structure %s s, %ld parts, text %s %s/%s",
			ms->curh.uid, a, (long)ms->msg.nparts, p->section, p->type,
			p->subtype);
	} else {
		StrPrintF(s, "Open uid %lu: structure %s s, %ld parts, no text",
			ms->curh.uid, a, (long)ms->msg.nparts);
	}
	say(s);
	if (body_line[0] != 0) {
		say(body_line);
	}
	make_att();
	wrap();
	cache_body();
	mark_seen();
	draw_view();
	say_showing();
}

static UInt32 rest_from;

/* "Load the rest" as a session op, from where the text and decoder were. */
static int
op_rest(pm_sess *ss, void *arg)
{
	(void)ss;
	(void)arg;
	ms->body = ms->body0;
	textlen = rest_from;
	text[textlen] = 0;
	op_what = "Rest";
	prog_stage("Loading the rest");
	return fetch_body(TEXT_MAX - 1 - textlen, "Rest");
}

/* Loads the rest of the body, as much as text has room for. */
void
load_rest(void)
{
	int err;

	if (ms->msg.text < 0 || !ms->body.more) {
		return;
	}
	if (text_full()) {
		draw_status("No room for more");
		return;
	}
	busy("Loading the rest");
	if (!ensure_online()) {
		prog_end();
		return;
	}
	if (body_restart) {
		/* The cache cut the text and didn't keep the decoder: start the part again. */
		textlen = 0;
		text[0] = 0;
		body_restart = false;
	}
	/* Where it starts from, so a run again after a drop starts there too. */
	ms->body0 = ms->body;
	rest_from = textlen;
	loading = true;
	draw_view();
	prog_redraw();
	err = sess_run(op_rest, NULL, true);
	prog_end();
	loading = false;
	if (err != PM_OK) {
		ms->body = ms->body0;
		textlen = rest_from;
		text[textlen] = 0;
		if (screen == SCR_VIEW) {
			draw_view();
		}
		return;
	}
	say(body_line);
	wrap();
	draw_view();
	cache_body();
	say_showing();
}

/* The next (older, by 1) or previous message in the list. */
void
view_step(int by)
{
	int to;

	to = cur + by;
	if (to < 0 || to >= nhdr) {
		StrCopy(status, by > 0 ? "No older messages" : "No newer messages");
		status_err = false;
		head_refresh();
		return;
	}
	open_msg(to);
}

/* Space in the view: a page, or at the end of a cut message the rest. */
void
view_space(void)
{
	if (vtop + ROWS >= view_rows() && ms->msg.text >= 0 && ms->body.more) {
		load_rest();
	} else {
		view_scroll(ROWS - 1);
	}
}

/* Archive and delete */

/*
 * Can the server archive? What the session found, else the kept list:
 * \Archive or All Mail, or not listed yet (the queue gives it up if not).
 */
Boolean
can_archive(void)
{
	int i;

	if (ms->im.specials) {
		return ms->im.allmail[0] != 0;
	}
	if (ms->folders.n <= 1) {
		return true;
	}
	for (i = 0; i < ms->folders.n; i ++) {
		if (ms->folders.b[i].flags & (PM_BOX_ARCHIVE | PM_BOX_ALL)) {
			return true;
		}
	}
	return false;
}

/*
 * Deletes (moves to Trash) or archives message uid: out of the cache and
 * the list at once, through the queue, sent now if connected. False if it
 * couldn't be queued, which the header row says.
 */
static Boolean
remove_msg(int op, unsigned long uid)
{
	char s[ERR_LINE];
	const char *what;
	int err, waiting;
	Boolean sent;

	what = op == PM_Q_TRASH ? "Deleted" : "Archived";
	if (op == PM_Q_ARCHIVE && !can_archive()) {
		StrCopy(status, "This server has no archive folder");
		applog(status);
		status_err = false;
		head_refresh();
		return false;
	}
	/* Gmail has nothing to do for these; deleting forever is left out. */
	if (folder_is(op == PM_Q_TRASH ? PM_BOX_TRASH : PM_BOX_ALL)) {
		StrCopy(status, op == PM_Q_TRASH ? "Already in Trash" : "Already archived");
		status_err = false;
		head_refresh();
		return false;
	}
	err = queue_add(op, uid);
	if (err != PM_OK) {
		StrPrintF(s, "%s uid %lu not queued: %s (%ld)", what, uid, pm_err_text(err),
			(long)err);
		say(s);
		StrCopy(status, err == PM_ERR_NOMEM ? "Too many changes waiting, get mail first"
			: op == PM_Q_TRASH ? "Storage full, not deleted. Make the cache smaller in Settings"
			: "Storage full, not archived. Make the cache smaller in Settings");
		status_err = true;
		head_refresh();
		return false;
	}
	pm_cache_drop(&ms->cache, uid);
	nhdr = pm_cache_count(&ms->cache);
	if (exists > 0) {
		exists --;
	}
	sent = queue_now(uid);
	waiting = pm_queue_count(&ms->queue, ms->folder);
	StrPrintF(s, "%s uid %lu, %s, %ld waiting, %ld in the list", what, uid,
		sent ? "sent" : "queued", (long)waiting, (long)nhdr);
	say(s);
	if (waiting > 0) {
		StrPrintF(status, "%s, %ld change%s to send", what, (long)waiting,
			waiting > 1 ? "s" : "");
	} else {
		StrCopy(status, what);
	}
	status_err = false;
	return true;
}

/* E or # on the list: the selected message. */
void
list_remove(int op)
{
	int otop, r;
	UInt16 m;

	if (nhdr == 0 || pm_cache_hdr(&ms->cache, sel, &ms->rowh) != PM_OK
		|| !remove_msg(op, ms->rowh.uid))
	{
		return;
	}
	otop = ltop;
	r = sel - ltop;
	if (nhdr == 0) {
		sel = ltop = 0;
	} else {
		list_select(sel);
		if (ltop > 0 && ltop + ROWS > nhdr) {
			ltop = nhdr > ROWS ? nhdr - ROWS : 0;
		}
	}
	/* The rows below the gap move up into it, or those above it down. */
	if (nhdr == 0 || drawn_for != SCR_LIST || chrome_due(SCR_LIST)
		|| (ltop != otop && ltop != otop - 1))
	{
		draw_list();
		return;
	}
	m = ltop == otop ? rows_scroll(r, ROWS, 1) : rows_scroll(0, r + 1, -1);
	list_head();
	arrows(ltop > 0, ltop + ROWS < nhdr);
	rows_update(ltop, ltop, -1, -1, (UInt16)(m | (1 << (sel - ltop))));
}

/*
 * E or # in the view: the open message, then the next (older) one. Back
 * to the list when there's none, or when it isn't cached and there's no
 * connection.
 */
void
view_remove(int op)
{
	if (!remove_msg(op, ms->curh.uid)) {
		return;
	}
	if (cur < nhdr && pm_cache_hdr(&ms->cache, cur, &ms->rowh) == PM_OK
		&& (sess.online || pm_cache_has_body(&ms->cache, ms->rowh.uid)))
	{
		open_msg(cur);
		return;
	}
	sel = cur < nhdr ? cur : nhdr - 1;
	if (sel < 0) {
		sel = 0;
	}
	ltop = 0;
	list_select(sel);
	back_to_list();
}

/*
 * Shift-I and Shift-U: the selected message on the list, or the open one,
 * read or unread, through the queue like reading it.
 */
void
mark_read(Boolean read)
{
	pm_imap_hdr *h;
	char s[ERR_LINE];
	unsigned long uid;
	int err;

	if (screen == SCR_VIEW) {
		h = &ms->curh;
	} else if (screen == SCR_LIST && nhdr > 0
		&& pm_cache_hdr(&ms->cache, sel, &ms->rowh) == PM_OK)
	{
		h = &ms->rowh;
	} else {
		return;
	}
	uid = h->uid;
	if (((h->flags & PM_IMAP_SEEN) != 0) != read) {
		err = queue_add(read ? PM_Q_SEEN : PM_Q_UNSEEN, uid);
		if (err != PM_OK) {
			StrPrintF(s, "Mark %s not kept: %s (%ld)", read ? "read" : "unread",
				pm_err_text(err), (long)err);
			say(s);
			StrCopy(status, err == PM_ERR_NOMEM ? "Too many changes waiting, get mail first"
				: "Storage full, not marked. Make the cache smaller in Settings");
			status_err = true;
			head_refresh();
			return;
		}
		h->flags ^= PM_IMAP_SEEN;
		pm_cache_hdr_flags(&ms->cache, uid, h->flags);
		if (screen == SCR_LIST && drawn_for == SCR_LIST) {
			rows_update(ltop, ltop, -1, -1, (UInt16)(1 << (sel - ltop)));
		}
		StrPrintF(s, "Marked uid %lu %s", uid, read ? "read" : "unread");
		applog(s);
		queue_now(uid);
	}
	StrCopy(status, read ? "Marked read" : "Marked unread");
	status_err = false;
	head_refresh();
}

/* Label screen */

void
labels_head(void)
{
	char l[PM_IMAP_USER_MAX + 40], r[48];

	StrCopy(form_title, "Labels");
	title_left(l);
	if (status[0] != 0) {
		StrNCopy(r, status, sizeof r - 1);
		r[sizeof r - 1] = 0;
	} else {
		StrPrintF(r, "%ld of %ld", (long)lsel + 1, (long)ms->folders.n);
	}
	draw_head(l, r);
}

/* Row i of the label list for the Palm list on LabelsForm. */
void
labels_row(int i, char *name, UInt16 max, Boolean *is_open, int *waiting)
{
	const pm_imap_box *b;

	b = &ms->folders.b[i];
	pm_folders_show(b->name, b->flags, ms->folders.delim, name, max);
	*is_open = StrCompare(b->name, ms->folder) == 0;
	*waiting = pm_queue_count(&ms->queue, b->name);
}

/* Partial drawing */

/* Screen row r of the screen shown, erased past its end. */
static void
draw_at(int r)
{
	Coord y;

	y = (Coord)(ROW_TOP + r * ROW_H);
	if (screen == SCR_LIST && ltop + r < nhdr) {
		draw_row(ltop + r);
	} else if (screen == SCR_VIEW && vtop + r < view_rows()) {
		view_row((UInt16)(vtop + r), y);
	} else {
		erase(0, y, SCR_W, ROW_H);
	}
}

static void
invert_at(int r)
{
	RectangleType b;

	b.topLeft.x = 0;
	b.topLeft.y = (Coord)(ROW_TOP + r * ROW_H);
	b.extent.x = SCR_W;
	b.extent.y = ROW_H;
	WinInvertRectangle(&b, 0);
}

/*
 * Moves screen rows from to to - 1 up by rows (down when by is negative)
 * with WinScrollRectangle. Gives the rows left empty, one bit a row.
 */
static UInt16
rows_scroll(int from, int to, int by)
{
	RectangleType r, v;
	int a, n;

	a = by < 0 ? -by : by;
	n = to - from;
	if (a == 0 || n <= 0) {
		return 0;
	}
	if (a >= n) {
		return (UInt16)(((1 << n) - 1) << from);
	}
	r.topLeft.x = 0;
	r.topLeft.y = (Coord)(ROW_TOP + from * ROW_H);
	r.extent.x = SCR_W;
	r.extent.y = (Coord)(n * ROW_H);
	WinScrollRectangle(&r, by > 0 ? winUp : winDown, (Coord)(a * ROW_H), &v);
	return (UInt16)(((1 << a) - 1) << (by > 0 ? to - a : from));
}

/*
 * The rows after the top went from otop to top and the highlight from
 * osel to at (-1 for none): scrolls the rows still in view, draws those
 * that came into view and the rows in more, and inverts the old and new
 * highlight where they weren't drawn.
 */
static void
rows_update(int otop, int top, int osel, int at, UInt16 more)
{
	UInt16 m;
	int r;

	m = (UInt16)(more | rows_scroll(0, ROWS, top - otop));
	if (osel != at) {
		r = osel - top;
		if (osel >= 0 && r >= 0 && r < ROWS && !(m & (1 << r))) {
			invert_at(r);
		}
		r = at - top;
		if (at >= 0 && r >= 0 && r < ROWS && !(m & (1 << r))) {
			invert_at(r);
		}
	}
	for (r = 0; r < ROWS; r ++) {
		if (m & (1 << r)) {
			draw_at(r);
		}
	}
}

/*
 * Test only (the debug record's PM_PALM_DEBUG_DRAW, key Z): times 10 whole
 * redraws of the rows against 10 one-row moves, then puts the rows back
 * where they were and draws the screen whole, so a test can compare it
 * with what was on the screen before.
 */
void
draw_test(void)
{
	UInt32 t0, t1, t2, tps;
	int k, by, at[2];
	UInt16 vt;
	char s[80];

	if (!ready || screen == SCR_LOG || screen == SCR_LABELS) {
		return;
	}
	at[0] = sel;
	at[1] = ltop;
	vt = vtop;
	t0 = TimGetTicks();
	for (k = 0; k < 10; k ++) {
		if (screen == SCR_LIST) {
			draw_list();
		} else if (screen == SCR_VIEW) {
			draw_view();
		}
	}
	t1 = TimGetTicks();
	by = (screen == SCR_LIST ? sel : vtop) > 0 ? -1 : 1;
	for (k = 0; k < 10; k ++, by = -by) {
		if (screen == SCR_LIST) {
			list_move(sel + by);
		} else if (screen == SCR_VIEW) {
			view_scroll(by);
		}
	}
	t2 = TimGetTicks();
	tps = SysTicksPerSecond();
	StrPrintF(s, "Draw test: 10 whole %lu ms, 10 moves %lu ms",
		(unsigned long)((t1 - t0) * 1000UL / tps), (unsigned long)((t2 - t1) * 1000UL / tps));
	applog(s);
	sel = at[0];
	ltop = at[1];
	vtop = vt;
	mail_draw();
}

/* G then L: the labels, with the open folder selected. */
void
labels_show(void)
{
	int i;

	screen = SCR_LABELS;
	say_on_screen = false;
	i = pm_folders_find(&ms->folders, ms->folder);
	lsel = i >= 0 ? i : 0;
	labels_enter();
	applog("Showing labels");
}

/* LIST as a session op, unless the session just opened has listed. */
static int
op_list(pm_sess *ss, void *arg)
{
	(void)ss;
	(void)arg;
	op_what = "Labels";
	return labels_due ? list_folders() : PM_OK;
}

/* Shift-N on the labels: LIST again (connecting if need be, which lists too). */
void
labels_refresh(void)
{
	labels_due = true;
	busy("Getting the labels");
	sess_run(op_list, NULL, true);
	prog_end();
	if (screen == SCR_LABELS) {
		labels_reset();
	}
}

/* The folder's cached list at once, then a sync. */
static void
open_folder(const char *name)
{
	if (StrCompare(name, ms->folder) == 0) {
		back_to_list();
		return;
	}
	if (set_folder(name) != PM_OK) {
		StrCopy(status, "Cache can't be opened");
		status_err = true;
		head_refresh();
		return;
	}
	/* Whatever the session has selected isn't this folder. */
	ms->im.selected = 0;
	status[0] = 0;
	status_err = false;
	back_to_list();
	reload();
}

/* Enter on the labels: the one selected. */
/* Folders on the label screen. */
int
labels_n(void)
{
	return ms->folders.n;
}

void
labels_open(void)
{
	open_folder(ms->folders.b[lsel].name);
}

/*
 * G then I, T or A: Inbox (which 0), or the folder with the SPECIAL-USE
 * flag which (PM_BOX_SENT, PM_BOX_ALL) in the label list.
 */
void
go_folder(int which)
{
	int i;

	if (which == 0) {
		open_folder("INBOX");
		return;
	}
	for (i = 0; i < ms->folders.n; i ++) {
		if (ms->folders.b[i].flags & which) {
			open_folder(ms->folders.b[i].name);
			return;
		}
	}
	if (ms->folders.n <= 1) {
		StrCopy(status, "No labels yet, get mail first");
	} else {
		StrCopy(status, which == PM_BOX_SENT ? "This server has no Sent folder"
			: "This server has no All Mail folder");
	}
	status_err = false;
	applog(status);
	head_refresh();
}

/* Reply, reply all and forward */


static int
op_env(pm_sess *ss, void *arg)
{
	(void)ss;
	(void)arg;
	prog_what = "Reply fields";
	prog_stage("Getting the reply fields");
	return pm_imap_envelope(&ms->im, ms->curh.uid, &ms->msg.env);
}

/*
 * The reply fields of a body cached before they were kept: fetched if
 * connected, else the reply goes ahead with From and Subject.
 */
static void
reply_fields(void)
{
	char s[ERR_LINE];
	UInt32 t0;
	int err;

	if (ms->msg.env.have || !sess.online) {
		return;
	}
	t0 = pm_plat_msec();
	quiet = true;
	busy("Getting ready to reply");
	err = pm_sess_run(&sess, op_env, NULL, 1);
	prog_end();
	quiet = false;
	if (err != PM_OK) {
		MemSet(&ms->msg.env, sizeof ms->msg.env, 0);
		StrPrintF(s, "Reply fields: %s (%ld)", pm_err_text(err), (long)err);
		say(s);
		if (sess.online && ms->im.err != PM_OK) {
			session_close(false);
		}
		return;
	}
	StrPrintF(s, "Reply fields fetched in %lu ms", (unsigned long)(pm_plat_msec() - t0));
	say(s);
	/* A cut cached text without its decoder would be cached wrong; it gets them next time. */
	if (!body_restart) {
		cache_body();
	}
}

void
reply(int kind)
{
	pm_imap_env *e;
	char to[PM_ENV_ADDR], cc[PM_ENV_LIST * 2], subj[PM_ENV_SUBJ + 8], refs[PM_ENV_REFS];
	char s[100];
	const char *t;
	MemHandle h;
	char *body;
	UInt32 len;
	Boolean cut;

	reply_fields();
	e = &ms->msg.env;
	to[0] = cc[0] = refs[0] = 0;
	t = e->have && e->subject[0] != 0 ? e->subject : ms->curh.subject;
	pm_reply_subject(t, kind == RE_FWD ? "Fwd: " : "Re: ", subj, sizeof subj);
	if (kind != RE_FWD) {
		/* Without the reply fields the list's From is all there is; it may be only a name. */
		t = e->have ? pm_reply_to(e, ms->acct.address)
			: StrChr(ms->curh.from, '@') != NULL ? ms->curh.from : "";
		StrNCopy(to, t, sizeof to - 1);
		to[sizeof to - 1] = 0;
		if (kind == RE_ALL && e->have) {
			pm_reply_cc(e, to, ms->acct.address, cc, sizeof cc);
		}
		pm_reply_refs(e, refs, sizeof refs);
	}
	h = pm_palm_hnew(PM_REPLY_BODY_MAX + 1);
	if (h == NULL) {
		applog("Reply: no memory for the body");
		StrCopy(status, "Not enough memory to write a reply");
		status_err = true;
		head_refresh();
		return;
	}
	body = (char *)MemHandleLock(h);
	cut = ms->msg.text >= 0 && ms->body.more;
	if (kind == RE_FWD) {
		len = pm_reply_forward(body, PM_REPLY_BODY_MAX + 1, &ms->msg, &ms->curh, text,
			textlen, cut);
	} else {
		len = pm_reply_quote(body, PM_REPLY_BODY_MAX + 1, ms->curh.date, ms->curh.from,
			text, textlen, cut);
	}
	MemHandleUnlock(h);
	pm_palm_hresize(h, len + 1);
	StrPrintF(s, "%s uid %lu: %lu characters, reply fields %s", kind == RE_FWD ? "Forward"
		: kind == RE_ALL ? "Reply all" : "Reply", ms->curh.uid, (unsigned long)len,
		e->have ? "kept" : "none");
	applog(s);
	if (!compose_open(kind == RE_FWD ? "Forward" : kind == RE_ALL ? "Reply all" : "Reply",
		to, cc, subj, h, kind == RE_FWD ? "" : e->msgid, refs))
	{
		applog("Reply: no memory for the fields");
		StrCopy(status, "Not enough memory to write a reply");
		status_err = true;
		head_refresh();
	}
}

/* Switch to the next account (by 1) or the one before (by -1): its cached list at once, then a sync. */
static Boolean open_account(UInt16 idx);

void
switch_account(int by)
{
	if (acct_n < 2 || !ready) {
		return;
	}
	prog_what = "Logout";
	busy("Logging out");
	session_close(true);
	prog_end();
	if (cache_ok) {
		pm_cache_close(&ms->cache);
		cache_ok = false;
	}
	account_wipe(&ms->acct);
	ready = false;
	exists = 0;
	nhdr = 0;
	sel = 0;
	ltop = 0;
	was_online = false;
	status[0] = 0;
	status_err = false;
	screen = SCR_LOG;
	to_main();
	say_on_screen = true;
	chrome(SCR_LOG);
	draw_head("", "Switching account");
	say_clear();
	if (!open_account((UInt16)((acct_idx + acct_n + by) % acct_n))) {
		return;
	}
	if (nhdr == 0) {
		reload();
		return;
	}
	back_to_list();
	reload();
}

void
mail_draw(void)
{
	drawn_for = -1;
	keys_menu_reset();   /* a form opened again has a new menu bar */
	switch (screen) {
	case SCR_LIST:
		ndrafts = compose_drafts(ms->acct.address);
		draw_list();
		break;
	case SCR_VIEW:
		draw_view();
		break;
	case SCR_LABELS:
		/* Back from compose or settings: the list. */
		screen = SCR_LIST;
		ndrafts = compose_drafts(ms->acct.address);
		draw_list();
		break;
	default:
		chrome(SCR_LOG);
		break;
	}
}

/* Loads account idx, opens its cache and the folder. False if it can't, shown on the log screen. */
static Boolean
open_account(UInt16 idx)
{
	/* Longest status line: address, three hosts' worth of text and ports. */
	char s[96 + PM_IMAP_USER_MAX + 2 * PM_TLS_HOST_MAX + 40];
	char name[32];
	Err err;
	int perr;

	acct_idx = idx;
	ms->im.specials = 0;   /* the last account's Trash and archive */
	err = account_load(idx, &ms->acct);
	if (err != errNone) {
		StrPrintF(s, "Account %lu of %lu can't be read (0x%lx)",
			(unsigned long)idx + 1, (unsigned long)acct_n, (unsigned long)err);
		say(s);
		draw_head("", "Account can't be read");
		return false;
	}
	if (ms->acct.via == PM_VIA_DIRECT) {
		StrPrintF(s, "Account %lu of %lu: %s at %s:%lu, TLS on the device",
			(unsigned long)idx + 1, (unsigned long)acct_n, ms->acct.address,
			ms->acct.imap_host, (unsigned long)ms->acct.imap_port);
	} else {
		pm_conn_cfg cfg;

		account_conn_cfg(&ms->acct, &cfg);
		StrPrintF(s, "Account %lu of %lu: %s at %s:%lu through %s:%lu%s%s",
			(unsigned long)idx + 1, (unsigned long)acct_n, ms->acct.address,
			ms->acct.imap_host, (unsigned long)ms->acct.imap_port,
			cfg.helper_host, (unsigned long)cfg.helper_port,
			cfg.pair.id[0] != 0 ? ", paired as " : "", cfg.pair.id);
		MemSet(&cfg, sizeof cfg, 0);   /* the key */
	}
	say(s);
	say_clock();
	say_heap("at start");
	ready = true;

	account_labels_name(ms->acct.address, name);
	pm_folders_load(&ms->folders, ms->folder, name);
	labels_due = true;
	account_cache_name(ms->acct.address, name);
	perr = pm_cache_open(&ms->cache, name, account_cache_budget(&ms->acct),
		account_body_cap(&ms->acct));
	if (perr == PM_ERR_LOCKED && !lock_on()) {
		/* Sealed with no lock left to open it: it starts again empty. */
		LocalID id = DmFindDatabase(0, name);

		if (id != 0) {
			DmDeleteDatabase(0, id);
		}
		perr = pm_cache_open(&ms->cache, name, account_cache_budget(&ms->acct),
			account_body_cap(&ms->acct));
	}
	if (perr == PM_OK) {
		perr = pm_cache_folder(&ms->cache, ms->folder);
		if (perr != PM_OK && StrCompare(ms->folder, "INBOX") != 0) {
			StrCopy(ms->folder, "INBOX");
			perr = pm_cache_folder(&ms->cache, ms->folder);
		}
		if (perr != PM_OK) {
			pm_cache_close(&ms->cache);
		}
	}
	if (perr != PM_OK) {
		StrPrintF(s, "Cache: %s (%ld)", pm_err_text(perr), (long)perr);
		say(s);
		draw_head("", "Cache can't be opened");
		return false;
	}
	cache_ok = true;
	StrPrintF(s, "Cache %s: %s, %ld headers, %ld bodies, uidvalidity %lu", name,
		ms->folder, (long)pm_cache_count(&ms->cache),
		(long)pm_cache_body_count(&ms->cache), pm_cache_uidvalidity(&ms->cache));
	say(s);
	account_queue_name(ms->acct.address, name);
	perr = pm_queue_open(&ms->queue, name);
	if (perr != PM_OK) {
		StrPrintF(s, "Queue: %s (%ld)", pm_err_text(perr), (long)perr);
		say(s);
	} else if (ms->queue.n > 0) {
		/* Already in the cache unless it was cleared since. */
		pm_queue_apply(&ms->queue, &ms->cache, ms->folder);
		StrPrintF(s, "Queue: %ld changes waiting", (long)ms->queue.n);
		say(s);
	}
	nhdr = pm_cache_count(&ms->cache);
	sel = 0;
	ltop = 0;
	return true;
}

const pm_account *
mail_acct(void)
{
	return &ms->acct;
}

void
mail_note(const char *s, Boolean err)
{
	char line[8 + sizeof status];

	StrNCopy(status, s, sizeof status - 1);
	status[sizeof status - 1] = 0;
	status_err = err && s[0] != 0;
	if (status_err) {
		StrPrintF(line, "Note: %s", status);
		applog(line);
	}
}

int
mail_send_prepare(pm_tls **t, pm_rand **r)
{
	int err;

	*t = NULL;
	*r = NULL;
	if (ms->acct.via != PM_VIA_DIRECT) {
		if (account_paired(&ms->acct)) {
			err = rnd_alloc();
			*r = rnd;
			return err;
		}
		return PM_OK;
	}
	prog_what = "Logout";
	busy("Logging out");
	session_close(true);
	prog_end();
	if (tls == NULL) {
		err = tls_alloc();
		if (err != PM_OK) {
			return err;
		}
	}
	tls_reset();
	*t = tls;
	*r = rnd;
	return PM_OK;
}

pm_conn_psk *
mail_psk_new(int *err)
{
	return psk_new(err);
}

void
mail_psk_free(pm_conn_psk **ps)
{
	psk_free(ps);
}

void
mail_note_dhe(void)
{
	ms->acct.last_dhe = pm_plat_time();
	account_note_dhe(acct_idx, ms->acct.address, ms->acct.last_dhe);
}

Boolean
mail_squeeze(UInt32 need)
{
	if (!cache_ok || pm_cache_squeeze(&ms->cache, need) != PM_OK) {
		return false;
	}
	applog("Storage full, cache trimmed");
	nhdr = pm_cache_count(&ms->cache);
	if (sel >= nhdr) {
		sel = nhdr > 0 ? nhdr - 1 : 0;
	}
	if (ltop > sel) {
		ltop = sel;
	}
	return true;
}

Boolean
mail_active(void)
{
	return active;
}

void
mail_forget(void)
{
	if (ms != NULL) {
		MemSet(ms->acct.password, sizeof ms->acct.password, 0);
		MemSet(ms->acct.pair_key, sizeof ms->acct.pair_key, 0);
	}
}

/*
 * Before a sleep: IR goes down with the Dana, and a session closed after
 * the wake meets a link NetLib has opened again, which ends in a reset.
 * So close_notify and a FIN go now, without LOGOUT, and the far end's
 * close_notify and FIN are read, SLEEP_MS in all at most. Not in the
 * middle of network work (its own error ends it), or with the link
 * already down.
 */
void
mail_sleep(void)
{
	UInt32 t0;
	char s[40];

	if (ms == NULL || !sess.online || prog_busy() || !pm_plat_link_up()) {
		return;
	}
	t0 = pm_plat_msec();
	pm_conn_set_timeout(&ms->conn, SLEEP_MS);
	pm_palm_close_ms = SLEEP_MS;
	pm_palm_drain_ms = SLEEP_MS;
	session_close(false);
	pm_palm_drain_ms = 0;
	pm_palm_close_ms = 5000;
	StrPrintF(s, "Closed for sleep in %lu ms", (unsigned long)(pm_plat_msec() - t0));
	applog(s);
}

void
mail_locked(void)
{
	if (ms != NULL) {
		session_close(false);
		mail_forget();
	}
}

void
mail_drop_cache(void)
{
	if (ms != NULL && cache_ok) {
		pm_cache_close(&ms->cache);
		cache_ok = false;
	}
	nhdr = 0;
	sel = 0;
	ltop = 0;
}

void
mail_unlocked(void)
{
	pm_account *a;

	if (ms == NULL) {
		return;
	}
	a = (pm_account *)pm_palm_new(sizeof *a);
	if (a == NULL) {
		return;
	}
	if (account_load(acct_idx, a) == errNone
		&& StrCaselessCompare(a->address, ms->acct.address) == 0)
	{
		MemMove(ms->acct.password, a->password, sizeof a->password);
		MemMove(ms->acct.pair_key, a->pair_key, sizeof a->pair_key);
		ms->acct.stored = a->stored;
	}
	account_wipe(a);
	MemPtrFree(a);
}

UInt16
mail_account(void)
{
	return acct_idx;
}

Boolean
mail_start(UInt16 first)
{
	char s[100];
	UInt16 count;

	count = account_count();
	if (count == 0) {
		return false;
	}
	if (first >= count) {
		first = 0;
	}
	active = true;
	ready = false;
	exists = 0;
	cache_ok = false;
	acct_n = count;
	applog_open();
	screen = SCR_LOG;
	say_on_screen = true;
	drawn_for = -1;
	chrome(SCR_LOG);
	draw_head("", "Enter connects again");
	say_clear();
	pm_palm_status = net_status;

	ms = (mail_state *)pm_palm_new(sizeof *ms);
	text = (char *)pm_palm_new(TEXT_MAX);
	lines = (UInt16 *)pm_palm_new(LINES_MAX * sizeof *lines);
	if (ms == NULL || text == NULL || lines == NULL) {
		say("Not enough memory to start");
		draw_head("", "Not enough memory to start");
		return true;
	}
	MemSet(ms, sizeof *ms, 0);
	pm_sess_init(&sess, &ms->im, sess_open, sess_close, NULL);
	if (pm_palm_idle_ms != 0) {
		sess.idle_ms = pm_palm_idle_ms;
	}
	if (pm_palm_idle_ms != 0 || pm_plat_fail_after >= 0) {
		StrPrintF(s, "Debug: NOOP after %lu s idle, allocations fail after %ld",
			(unsigned long)(sess.idle_ms / 1000UL), pm_plat_fail_after);
		say(s);
	}
	StrPrintF(s, "pMail. Sizes: state %lu, text %lu, lines %lu",
		(unsigned long)sizeof *ms, (unsigned long)TEXT_MAX,
		(unsigned long)(LINES_MAX * sizeof *lines));
	say(s);

	if (!open_account(first)) {
		return true;
	}
	if (nhdr > 0) {
		/* Show the cached list at once, then sync. */
		back_to_list();
		applog("Showing cached list");
	}
	reload();
	return true;
}

void
mail_stop(void)
{
	if (!active) {
		return;
	}
	if (ms != NULL) {
		/*
		 * Leaving: LOGOUT waits at most EXIT_MS, and isn't sent on a
		 * session idle past the NOOP time, which may be gone.
		 */
		if (sess.online) {
			UInt32 t0;
			char s[48];
			Boolean logout;

			t0 = pm_plat_msec();
			logout = pm_plat_msec() - sess.last < sess.idle_ms;
			pm_conn_set_timeout(&ms->conn, EXIT_MS);
			pm_palm_close_ms = 1000;
			prog_begin("Logging out");
			session_close(logout);
			prog_end();
			pm_palm_close_ms = 5000;
			StrPrintF(s, "Closed %s in %lu ms", logout ? "with LOGOUT" : "without LOGOUT",
				(unsigned long)(pm_plat_msec() - t0));
			applog(s);
		}
		if (cache_ok) {
			pm_cache_close(&ms->cache);
			cache_ok = false;
		}
		MemSet(ms, sizeof *ms, 0);   /* the password */
		MemPtrFree(ms);
		ms = NULL;
	}
	if (text != NULL) {
		MemPtrFree(text);
	}
	if (lines != NULL) {
		MemPtrFree(lines);
	}
	tls_free();
	text = NULL;
	lines = NULL;
	if (pm_plat_fail_after >= 0) {
		applog("Stopped");   /* with what the memory test switch has left */
	}
	applog_close();
	active = false;
}

/* Login test */

int
mail_test_login(pm_account *a, char *server, UInt16 max)
{
	struct { pm_conn conn; pm_imap im; } *t;
	pm_conn_psk *ps;
	void (*old)(const char *);
	pm_conn_cfg cfg;
	pm_imap_io io;
	Boolean opened;
	int err;

	server[0] = 0;
	t = pm_palm_new(sizeof *t);
	if (t == NULL) {
		return PM_ERR_NOMEM;
	}
	MemSet(t, sizeof *t, 0);
	old = pm_palm_status;
	pm_palm_status = applog;
	err = PM_OK;
	ps = NULL;
	account_conn_cfg(a, &cfg);
	if (cfg.via == PM_VIA_DIRECT && tls == NULL) {
		err = tls_alloc();
	}
	if (err == PM_OK && cfg.pair.id[0] != 0) {
		ps = psk_new(&err);
	}
	if (err == PM_OK && pm_palm_net_open() != errNone) {
		err = PM_ERR_CONNECT;
	}
	opened = false;
	if (err == PM_OK) {
		tls_reset();
		pm_conn_init(&t->conn, &cfg, tls, rnd);
		pm_conn_set_psk(&t->conn, ps);
		err = pm_conn_open(&t->conn, a->imap_host[0] != 0 ? a->imap_host
			: ACCOUNT_IMAP_HOST, a->imap_port != 0 ? a->imap_port
			: ACCOUNT_IMAP_PORT, TIMEOUT_MS);
		opened = err == PM_OK;
		if (opened && t->conn.psk_full) {
			a->last_dhe = pm_plat_time();
		}
		if (!opened) {
			pm_conn_close(&t->conn);
		}
	}
	if (opened) {
		pm_imap_io_conn(&io, &t->conn);
		pm_imap_init(&t->im, &io);
		t->im.progress = progress;
		prog_stage("Logging in");
		err = pm_imap_greeting(&t->im);
		if (err == PM_OK) {
			err = pm_imap_login(&t->im, a->address, a->password);
		}
		if (err == PM_OK) {
			pm_imap_logout(&t->im);
		} else if (t->im.text[0] != 0 && err != PM_ERR_CANCEL) {
			StrNCopy(server, t->im.text, (Int16)(max - 1));
			server[max - 1] = 0;
		}
		pm_conn_close(&t->conn);
	}
	psk_free(&ps);
	MemSet(&cfg, sizeof cfg, 0);   /* the key */
	pm_palm_status = old;
	if (!active) {
		tls_free();
	}
	MemSet(t, sizeof *t, 0);
	MemPtrFree(t);
	return err;
}
