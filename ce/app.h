/*
 * pMail for Windows CE 2.0 (the HP 360LX): what the app's files share.
 * ce/pmail.c is the main window (the labels, the list and the message),
 * ce/compose_ce.c writing mail, ce/setup_ce.c the account form, ce/prog_ce.c the progress dialog,
 * ce/acct_ce.c the accounts, ce/prefs_ce.c Preferences, ce/help_ce.c the keys
 * and About, and ce/applog.c the log.
 */
#ifndef APP_H
#define APP_H

#include <windows.h>
#include "pm_eng.h"

/* The work area: the screen above the taskbar. */
extern RECT app_area;
extern HINSTANCE app_inst;
extern HWND app_main;

/* The system font, which every control uses. */
extern HFONT app_ui;

/* Bitmaps in build/ce/pmail.res, from ce/bitmaps.txt. */
#define IDI_APP   100   /* the app's icon, 16 and 32 */
#define IDB_TOOLS 101   /* the command bar's buttons, BMP_* */
#define IDB_LIST  102   /* the list's unread and read icons */
#define BMP_GET     0
#define BMP_REPLY   1
#define BMP_REPLYALL 2
#define BMP_FORWARD 3
#define BMP_REST    4
#define BMP_PREV    5
#define BMP_NEXT    6
#define BMP_ARCHIVE 7
#define BMP_LABEL   8
#define BMP_DELETE  9
#define BMP_SEND    10
#define BMP_SAVE    11
#define BMP_COUNT   12

/* ---- accounts (acct_ce.c) ---- */

/*
 * The "pMail Accounts" store, one record per account in the order they're
 * listed. A record is the Palm's (palm/account.h) up to version 6, with
 * version 7 adding the Remote Networking entry to dial, ending in a NUL,
 * after the signature. Anything past what a version knows is skipped and
 * older versions load with the defaults (no entry to dial).
 */
#define ACCT_VERSION  7
#define ACCT_DIAL_MAX 21          /* RAS_MaxEntryName + 1 on CE */

#define ACCT_IMAP_HOST  "imap.gmail.com"
#define ACCT_IMAP_PORT  993
#define ACCT_SMTP_HOST  "smtp.gmail.com"
#define ACCT_SMTP_PORT  465
#define ACCT_BODY_KB    4
#define ACCT_CACHE_KB   300

typedef struct {
	int via;                                 /* PM_VIA_* */
	unsigned imap_port, smtp_port, helper_port;   /* helper 0: the usual */
	unsigned flags;
	unsigned body_kb, cache_kb;
	char address[PM_IMAP_USER_MAX + 1];
	char password[PM_IMAP_USER_MAX + 1];
	char imap_host[PM_TLS_HOST_MAX];
	char smtp_host[PM_TLS_HOST_MAX];
	char helper_host[PM_TLS_HOST_MAX];       /* "" the usual */
	char pair_id[PM_PAIR_ID_MAX + 1];
	unsigned char pair_key[PM_PSK_KEY_LEN];
	char name[PM_NAME_MAX + 1];
	char sig[PM_SIG_MAX + 1];
	char dial[ACCT_DIAL_MAX];                /* "" dials nothing */
	int fs;                                  /* PM_FS_* */
	unsigned long last_dhe;
} ce_acct;

#define acct_paired(a)  ((a)->via == PM_VIA_HELPER && (a)->pair_id[0] != 0)

int acct_count(void);
/* The account with this address (case aside), -1 if none. */
int acct_find(const char *address);
/* Takes account i out, the ones after it moving up. PM_OK or the store's error. */
int acct_delete(int i);
/* Deletes the address's cache, queue, labels, tickets and drafts. None may be open. */
void acct_cache_delete(const char *address);
/* PM_OK, PM_ERR_NOENT or PM_ERR_STORE (a record that can't be read). */
int acct_load(int i, ce_acct *a);
/* i == acct_count() adds one. PM_OK or the store's error. */
int acct_save(int i, const ce_acct *a);
void acct_defaults(ce_acct *a);
void acct_eng(const ce_acct *a, pm_eng_acct *e);
int acct_ready(const ce_acct *a);
void acct_wipe(ce_acct *a);
/* Notes a full handshake at time t on account i if it still has this address. */
void acct_note_dhe(int i, const char *address, unsigned long t);
void acct_tickets_name(const char *address, char *name);

/* ---- the log (applog.c) ---- */

/* \pMail\log.txt, or pmail-log.txt beside the exe when that file is there (for tests). */
void applog_open(void);
void applog(const char *s);
void applog_close(void);
/* A file of this name beside the exe (a test's card)? */
int applog_beside(const WCHAR *name);

/* ---- the progress dialog (prog_ce.c) ---- */

/*
 * Over the screen while pMail waits on the network: what it's doing, the
 * seconds so far and Cancel. Escape or Cancel stops the work (core gets
 * PM_ERR_CANCEL through pm_prog). It shows once the work has taken half a
 * second. Keys and taps for other windows are dropped while it's up.
 * Calls nest: only the outermost begin and end count.
 */
void prog_begin(const char *title);
void prog_end(void);
void prog_stage(const char *what);
void prog_count(unsigned long n, unsigned long total);
int prog_alive(void);          /* nonzero once stopped */
int prog_busy(void);
/* Shows msg with OK and waits for OK, Enter or Escape. Only while busy. */
void prog_fail(const char *msg);

/* ---- the account form (setup_ce.c) ---- */

/* Account i (i == acct_count() for a new one): IDOK once saved, IDCANCEL if not. */
int setup_run(HWND owner, int i, int first_run);

/* Account list (File > Accounts): New, Edit and Delete; i is the one to select. */
void setup_list(HWND owner, int i);

/* ---- Preferences (prefs_ce.c) ---- */

/*
 * The Palm's app preferences record (palm/prefs.h), byte for byte, as
 * record 0 of the "pMail Prefs" store: the version, then the fields. Only
 * added at the end with 0 the default, so a shorter record reads with the
 * defaults past its end. List rows and Action buttons are kept but unused
 * here. Record 1 is the address of the account last shown.
 */
#define PREFS_VERSION     3
#define PREFS_FONT_NORMAL 0
#define PREFS_FONT_LARGE  1

typedef struct {
	unsigned char list_one;   /* List rows (OS 5) */
	unsigned char pad;
	unsigned char no_launch;  /* Get mail at launch: 1 off */
	unsigned char no_mark;    /* Mark as read when opened: 1 off */
	unsigned char confirm;    /* Confirm before delete: 1 on */
	unsigned char font;       /* Message font, PREFS_FONT_* */
	unsigned char check_min;  /* Check for mail: minutes, 0 off */
	unsigned char pad2;
	unsigned char action;     /* Action buttons (Palm only) */
} ce_prefs;

extern ce_prefs prefs;

void prefs_load(void);
void prefs_save(void);
/* The account last shown, "" for none; and setting it. */
void prefs_acct_get(char *address, int max);
void prefs_acct_set(const char *address);
/* The Preferences dialog: IDOK once saved. */
int prefs_run(HWND owner);
/* Check for mail's time in ms (minutes, or seconds with pmail-fast.txt beside the exe), 0 off. */
unsigned long prefs_check_ms(void);

/* ---- the keys and About (help_ce.c) ---- */

void help_keys(HWND owner);
void help_about(HWND owner);

/* ---- the main window (pmail.c) ---- */

/* Connect, log in and out with a, for setup; server gets the server's words. */
int mail_test_login(ce_acct *a, char *server, unsigned long max);

/* The account open, for compose's From and signature. */
const ce_acct *mail_acct(void);
/* The progress dialog for title, with the last dial failure cleared. */
void mail_busy(const char *title);
void mail_modal(int on);
/* What the last dial said when it failed, "" if it didn't. */
const char *mail_net_fail(void);
/* The main window's controls hidden while compose covers it (on), or back (off). */
void mail_cover(int on);
/* Compose has closed (or didn't open): the list or message again, with note in the status bar. */
void mail_compose_done(const char *note, int err);
/* The keys dialog. */
void mail_help(HWND owner);

/* ---- writing mail (compose_ce.c) ---- */

/*
 * A window over the main one with its own command bar: To, Cc, Subject and
 * the body in edits, Send and Save Draft. Drafts are the Palm's "pMail
 * Drafts" records. One compose at a time; the calls do nothing while one is open.
 */
void compose_new(void);
/* A reply, reply all or forward (PM_ENG_RE_*) of the message open in the engine. */
void compose_reply(int kind);
/* The account's newest draft (G then D). */
void compose_draft(void);
int compose_active(void);
/* The focus back in compose's field. */
void compose_focus(void);
/* Leaving the app: unsaved text kept as a draft, and the window gone. */
void compose_stop(void);
/* Drafts kept for the account at address. */
int compose_drafts(const char *address);
/* Deletes the drafts of the account at address. */
void compose_drafts_delete(const char *address);

/* ---- text helpers (pmail.c) ---- */

/* Latin-1 to wide into out (max WCHARs with the NUL); tabs become spaces, CRs go. Its length. */
int app_wide(WCHAR *out, int max, const char *s, int len);
/* Wide to Latin-1, others as '?'. */
void app_narrow(char *out, int max, const WCHAR *w);

#endif
