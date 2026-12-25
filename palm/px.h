/*
 * The UI's way to the mail engine (core/pm_eng.h). The build picks the
 * side: in the 68k build (the Dana, any 68k Palm) px68k.c calls pm_eng
 * in 68k; in the Palm OS 5 build (make OS5=1) pxarm.c runs each call in
 * the ARM blob, with the structs passed through pm_wire and pm_eng_v read
 * back after any call that changes it. The UI reads pm_eng_v either way.
 */
#ifndef PX_H
#define PX_H

#include <PalmOS.h>
#include "pm_eng.h"
#include "pm_reply.h"

/* At launch. False if the engine can't run here (the OS 5 build off Palm OS 5, or the blob won't load). */
Boolean px_init(void);

/* Before anything else at launch: 0 if pMail runs here, or the alert that says why not. */
UInt16 px_device_alert(void);

/* OS calls newer than Palm OS 3.5, with a stand-in below 4.0 in the 68k build. */
long px_zone_minutes(void);   /* minutes east of UTC, daylight saving included */
Int16 px_top_item(ListType *lp);
void px_win_bounds(WinHandle w, RectangleType *r);
/* An object's index, frmInvalidObjectId if f hasn't got it (3.5's FrmGetObjectIndex stops with a fatal alert). */
UInt16 px_obj_index(FormPtr f, UInt16 id);

/*
 * Buffer sizes: the message text (and the cache's body reader), the line
 * table, the reply being built, and the cache budget's ceiling. The
 * lowres build sizes them in px_device_alert from the free heap and
 * storage, the Dana and OS 5 builds keep the fixed ones.
 */
#ifdef PM_LOWRES
extern UInt32 px_text_max, px_lines_max, px_reply_max;
UInt32 px_budget(UInt32 budget);
#define PX_ALERT_SHOWN 0xFFFF   /* px_device_alert showed its own alert */
void px_screen_restore(void);   /* at exit, the screen depth as it was before launch */
#else
#define px_text_max   PM_ENG_TEXT_MAX
#define px_lines_max  2000
#define px_reply_max  PM_REPLY_BODY_MAX
#define px_budget(b)  (b)
#endif

/* At exit, on every path: the engine's state goes and the blob is freed. */
void px_quit(void);

/* The OS 5 build: the blob runs the engine and TLS on the device can be offered. */
Boolean px_arm(void);

/* The most of the blob's stack used so far, 0 without the blob. */
UInt32 px_stack(void);

int px_start(char *text, UInt32 idle_ms);
void px_stop(int logout, UInt32 timeout_ms);
int px_account(const pm_eng_acct *a);
void px_secrets(const pm_eng_acct *a);
void px_close(int logout, UInt32 timeout_ms);
void px_cache_close(void);
int px_ready(void);
int px_sync(void);
int px_hdr(int i, pm_imap_hdr *h);
Boolean px_has_body(UInt32 uid);
int px_open(int i);
int px_fetch(void);
int px_rest(void);
int px_change(int op, UInt32 uid);
int px_queue_now(UInt32 uid);
int px_label(UInt32 uid, const char *label);
int px_labels(void);
int px_folder(const char *name);
int px_env(void);
UInt32 px_reply(int kind, pm_eng_reply_out *out, char *body, UInt32 max);
int px_squeeze(UInt32 need);
int px_send(const char *to, const char *cc, const char *subj, const char *body,
	const char *irt, const char *refs, long tz);
int px_test(const pm_eng_acct *a, char *server, UInt32 max);
int px_cache_op(const char *name, int op, UInt32 budget, UInt32 cap, UInt32 *used,
	UInt32 *budget_out);
int px_convert(const char *cache, const char *labels, UInt32 budget, UInt32 cap,
	UInt8 *buf, int folders);

Boolean px_rand(void);
int px_unlock(const UInt8 *rec, const char *pass, UInt32 len, pm_lock_key *key);
int px_create(UInt8 *rec, UInt32 iter, const char *pass, UInt32 len, pm_lock_key *key);
int px_seal(const pm_lock_key *key, int kind, UInt32 id, const void *plain, UInt32 len,
	UInt8 *out);
int px_unseal(const pm_lock_key *key, int kind, UInt32 id, const UInt8 *in, UInt32 inlen,
	UInt8 *out, UInt32 *outlen);
void px_mac(const pm_lock_key *key, const UInt8 *data, UInt32 len, UInt8 *mac);
Boolean px_mac_ok(const pm_lock_key *key, const UInt8 *data, UInt32 len, const UInt8 *mac);
void px_stores(const pm_lock_key *secret, const pm_lock_key *cache, const pm_lock_key *open0,
	const pm_lock_key *open1, int strict);
int px_reseal(const char *id, const UInt8 *key, const char *store, const pm_lock_key *from);

int px_pair_wipe(const char *store);

/* Small helpers on the 68k side in both builds (palm/px.c). */
Boolean px_key_ok(const pm_lock_key *key);
void px_key_wipe(pm_lock_key *key);
Boolean px_rec_sealed(const UInt8 *rec, UInt32 len);

#endif
