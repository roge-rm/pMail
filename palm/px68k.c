/*
 * The UI's calls into the mail engine (px.h) for the 68k build: each one
 * calls pm_eng in 68k.
 */
#define ALLOW_ACCESS_TO_INTERNALS_OF_LISTS   /* topItem below 4.0 */
#include <PalmOS.h>
#include "px.h"
#include "pMailRsc.h"
#include "pm_cache.h"

#define DANA_FTR_CREATOR  'WTAP'   /* AlphaSmart's feature creator (Dana SDK WideTallApp.h) */
#define DANA_FTR_SCREEN   2        /* its wide screen feature, ScrnFtrNum in Screen.h */

static UInt32
rom_version(void)
{
	UInt32 rom = 0;

	FtrGet(sysFtrCreator, sysFtrNumROMVersion, &rom);
	return rom;
}

static Boolean
os4(void)
{
	return rom_version() >= sysMakeROMVersion(4, 0, 0, 0, 0);
}

#ifdef PM_LOWRES
/*
 * Heap the rest takes at its peak, beyond the text, line table and reply
 * sized here: about 26 KB of pMail's own (the engine, cache, account,
 * state and forms, from the IIIxe's log) and about 48 KB that NetLib and
 * PPP take when pMail dials (the m100's largest chunk went from 61 KB to
 * 12 KB), with 6 KB to spare.
 */
#define HEAP_FIXED  80000UL
#define TEXT_MIN    4000UL    /* holds the largest body record's headers and some text */

UInt32 px_text_max = PM_ENG_TEXT_MAX, px_lines_max = 2000, px_reply_max = PM_REPLY_BODY_MAX;
static UInt32 budget_max = 0xFFFFFFFFUL;

/*
 * On a colour screen, draw at the OS's default depth (8 or 16 bits) so the
 * forms take the system's UI colours, as on OS 5. Grey and mono screens
 * keep the depth they have.
 */
static UInt32 screen_depth;
static Boolean screen_set;

static void
screen_colour(void)
{
	Boolean colour = false;

	if (WinScreenMode(winScreenModeGetSupportsColor, NULL, NULL, NULL,
	    &colour) == 0 && colour
	    && WinScreenMode(winScreenModeGet, NULL, NULL, &screen_depth, NULL) == 0) {
		WinScreenMode(winScreenModeSetToDefaults, NULL, NULL, NULL, NULL);
		screen_set = true;
	}
}

/* At exit: the depth screen_colour changed goes back as it was. */
void
px_screen_restore(void)
{
	if (screen_set) {
		WinScreenMode(winScreenModeSet, NULL, NULL, &screen_depth, NULL);
		screen_set = false;
	}
}

/*
 * Sizes the buffers from the largest free chunk of the dynamic heap: the
 * text, a line per 16 characters and a reply as big as the text (17/8 of
 * the text in all), in steps of 1000 so the sizes stay put from one
 * launch to the next. The cache budget is held to a quarter of the RAM.
 */
static UInt16
size_buffers(void)
{
	UInt32 freeb, maxb, t, store;
	Char need[12], have[12];

	MemHeapFreeBytes(0, &freeb, &maxb);
	t = maxb > HEAP_FIXED ? (maxb - HEAP_FIXED) / 17 * 8 / 1000 * 1000 : 0;
	if (t < TEXT_MIN) {
		StrIToA(need, (Int32)((HEAP_FIXED + TEXT_MIN / 8 * 17 + 1023) / 1024));
		StrIToA(have, (Int32)(maxb / 1024));
		FrmCustomAlert(NeedMemAlert, need, have, "");
		return PX_ALERT_SHOWN;
	}
	if (t > PM_ENG_TEXT_MAX) {
		t = PM_ENG_TEXT_MAX;
	}
	px_text_max = t;
	px_reply_max = t < PM_REPLY_BODY_MAX ? t : PM_REPLY_BODY_MAX;
	px_lines_max = t / 16 < 2000 ? t / 16 : 2000;
	pm_eng_text_max = t;
	pm_cache_body_buf = t;

	store = 0;
	MemCardInfo(0, NULL, NULL, NULL, NULL, NULL, &store, NULL);
	if (store > 0) {
		budget_max = store / 4;
	}
	return 0;
}

UInt32
px_budget(UInt32 budget)
{
	return budget < budget_max ? budget : budget_max;
}
#endif

UInt16
px_device_alert(void)
{
	UInt32 v;

	if (rom_version() < sysMakeROMVersion(3, 5, 0, 0, 0)) {
		return NeedOS35Alert;
	}
#ifdef PM_LOWRES
	/* The 160 x 160 build: anything but the Dana. */
	if (FtrGet(DANA_FTR_CREATOR, DANA_FTR_SCREEN, &v) == 0) {
		return NeedPalmAlert;
	}
	screen_colour();
	v = size_buffers();
	if (v != 0) {
		px_screen_restore();
	}
	return (UInt16)v;
#else
	if (FtrGet(DANA_FTR_CREATOR, DANA_FTR_SCREEN, &v) != 0) {
		return NeedDanaAlert;
	}
#endif
	return 0;
}

/*
 * Below 4.0 there's no prefTimeZone: prefMinutesWestOfGMT holds minutes
 * east (despite its name, per the 4.0 SDK), unsigned, so west zones wrap
 * past 720. Its daylight saving rule isn't applied.
 */
long
px_zone_minutes(void)
{
	long m;

	if (os4()) {
		return (long)PrefGetPreference(prefTimeZone)
			+ (long)PrefGetPreference(prefDaylightSavingAdjustment);
	}
	m = (long)(PrefGetPreference(prefMinutesWestOfGMT) % 1440UL);
	return m > 720 ? m - 1440 : m;
}

Int16
px_top_item(ListType *lp)
{
	return os4() ? LstGetTopItem(lp) : lp->topItem;
}

/* WinGetBounds is 4.0; below it, the window's bounds through the draw window. */
void
px_win_bounds(WinHandle w, RectangleType *r)
{
	WinHandle old;

	if (os4()) {
		WinGetBounds(w, r);
		return;
	}
	old = WinSetDrawWindow(w);
	WinGetWindowBounds(r);
	WinSetDrawWindow(old);
}

UInt16
px_obj_index(FormPtr f, UInt16 id)
{
	UInt16 i, n;

	if (os4()) {
		return FrmGetObjectIndex(f, id);
	}
	n = FrmGetNumberOfObjects(f);
	for (i = 0; i < n; i ++) {
		if (FrmGetObjectId(f, i) == id) {
			return i;
		}
	}
	return frmInvalidObjectId;
}

Boolean px_init(void) { return true; }
void px_quit(void) { pm_eng_quit(); }
Boolean px_arm(void) { return false; }
UInt32 px_stack(void) { return 0; }

int
px_start(char *text, UInt32 idle_ms)
{
	return pm_eng_start(text, idle_ms);
}

void
px_stop(int logout, UInt32 timeout_ms)
{
	pm_eng_stop(logout, timeout_ms);
}

int
px_account(const pm_eng_acct *a)
{
	return pm_eng_account(a);
}

void
px_secrets(const pm_eng_acct *a)
{
	pm_eng_secrets(a);
}

void
px_close(int logout, UInt32 timeout_ms)
{
	pm_eng_close(logout, timeout_ms);
}

void
px_cache_close(void)
{
	pm_eng_cache_close();
}

int
px_ready(void)
{
	return pm_eng_ready();
}

int
px_sync(void)
{
	return pm_eng_sync();
}

int
px_hdr(int i, pm_imap_hdr *h)
{
	return pm_eng_hdr(i, h);
}

Boolean
px_has_body(UInt32 uid)
{
	return pm_eng_has_body(uid);
}

int
px_open(int i)
{
	return pm_eng_open(i);
}

int
px_fetch(void)
{
	return pm_eng_fetch();
}

int
px_rest(void)
{
	return pm_eng_rest();
}

int
px_change(int op, UInt32 uid)
{
	return pm_eng_change(op, uid);
}

int
px_queue_now(UInt32 uid)
{
	return pm_eng_queue_now(uid);
}

int
px_label(UInt32 uid, const char *label)
{
	return pm_eng_label(uid, label);
}

int
px_labels(void)
{
	return pm_eng_labels();
}

int
px_folder(const char *name)
{
	return pm_eng_folder(name);
}

int
px_env(void)
{
	return pm_eng_env();
}

UInt32
px_reply(int kind, pm_eng_reply_out *out, char *body, UInt32 max)
{
	return pm_eng_reply(kind, out, body, max);
}

int
px_squeeze(UInt32 need)
{
	return pm_eng_squeeze(need);
}

int
px_send(const char *to, const char *cc, const char *subj, const char *body,
	const char *irt, const char *refs, long tz)
{
	return pm_eng_send(to, cc, subj, body, irt, refs, tz);
}

int
px_test(const pm_eng_acct *a, char *server, UInt32 max)
{
	return pm_eng_test(a, server, max);
}

int
px_cache_op(const char *name, int op, UInt32 budget, UInt32 cap, UInt32 *used,
	UInt32 *budget_out)
{
	UInt32 u = 0, b = 0;
	int err;

	{
		unsigned long lu = 0, lb = 0;

		err = pm_eng_cache_op(name, op, budget, cap, &lu, &lb);
		u = lu;
		b = lb;
	}
	if (used != NULL) {
		*used = u;
	}
	if (budget_out != NULL) {
		*budget_out = b;
	}
	return err;
}

int
px_convert(const char *cache, const char *labels, UInt32 budget, UInt32 cap,
	UInt8 *buf, int folders)
{
	return pm_eng_convert(cache, labels, budget, cap, buf, folders);
}

Boolean
px_rand(void)
{
	return pm_eng_rand() != 0;
}

int
px_unlock(const UInt8 *rec, const char *pass, UInt32 len, pm_lock_key *key)
{
	return pm_eng_unlock(rec, pass, len, key);
}

int
px_create(UInt8 *rec, UInt32 iter, const char *pass, UInt32 len, pm_lock_key *key)
{
	return pm_eng_create(rec, iter, pass, len, key);
}

int
px_seal(const pm_lock_key *key, int kind, UInt32 id, const void *plain, UInt32 len,
	UInt8 *out)
{
	return pm_eng_seal(key, kind, id, plain, len, out);
}

int
px_unseal(const pm_lock_key *key, int kind, UInt32 id, const UInt8 *in, UInt32 inlen,
	UInt8 *out, UInt32 *outlen)
{
	unsigned long n;
	int err;

	n = 0;
	err = pm_eng_unseal(key, kind, id, in, inlen, out, &n);
	*outlen = n;
	return err;
}

void
px_mac(const pm_lock_key *key, const UInt8 *data, UInt32 len, UInt8 *mac)
{
	pm_eng_mac(key, data, len, mac);
}

Boolean
px_mac_ok(const pm_lock_key *key, const UInt8 *data, UInt32 len, const UInt8 *mac)
{
	return pm_eng_mac_ok(key, data, len, mac) != 0;
}

void
px_stores(const pm_lock_key *secret, const pm_lock_key *cache, const pm_lock_key *open0,
	const pm_lock_key *open1, int strict)
{
	pm_eng_stores(secret, cache, open0, open1, strict);
}

int
px_reseal(const char *id, const UInt8 *key, const char *store, const pm_lock_key *from)
{
	return pm_eng_reseal(id, key, store, from);
}

int
px_pair_wipe(const char *store)
{
	pm_eng_pair_wipe(store);
	return PM_OK;
}
