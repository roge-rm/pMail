/*
 * The UI's calls into the mail engine (px.h) for the Palm OS 5 build:
 * each one runs in the ARM blob through armlet_call. Structs with ints go
 * across through pm_wire; byte buffers and pm_lock_key go as plain
 * pointers, as PACE shares the address space. pm_eng_v is read back from
 * the blob after any call that may change it.
 */
#include <PalmOS.h>
#include "px.h"
#include "applog.h"
#include "armlet.h"
#include "pm_arm.h"
#include "pm_prog.h"
#include "pm_wire.h"

pm_eng_view pm_eng_v;

static Boolean arm;
static UInt32 peak;         /* the blob stack use last logged */
static UInt8 wbuf[PM_WIRE_MAX];   /* structs on their way across */

#define A(x) ((UInt32)(x))

/* An op in the blob with its arguments; its result. */
static UInt32
call(UInt32 op, UInt16 n, UInt32 a0, UInt32 a1, UInt32 a2, UInt32 a3, UInt32 a4,
	UInt32 a5, UInt32 a6)
{
	UInt32 a[PM_ARM_ARGS], r, used;
	char s[40];

	a[0] = a0;
	a[1] = a1;
	a[2] = a2;
	a[3] = a3;
	a[4] = a4;
	a[5] = a5;
	a[6] = a6;
	r = armlet_call(op, a, n, pm_prog_fn);
	if (op != PM_ARM_OP_ENG_VIEW && op != PM_ARM_OP_STACK) {
		/* The blob's stack peak, logged each time it has grown by 256 bytes. */
		used = armlet_call(PM_ARM_OP_STACK, a, 0, NULL);
		if (used >= peak + 256) {
			peak = used;
			StrPrintF(s, "Blob stack: %lu bytes at most", (unsigned long)used);
			applog(s);
		}
	}
	return r;
}

#define C0(op)                   call(op, 0, 0, 0, 0, 0, 0, 0, 0)
#define C1(op, a)                call(op, 1, A(a), 0, 0, 0, 0, 0, 0)
#define C2(op, a, b)             call(op, 2, A(a), A(b), 0, 0, 0, 0, 0)
#define C4(op, a, b, c, d)       call(op, 4, A(a), A(b), A(c), A(d), 0, 0, 0)
#define C5(op, a, b, c, d, e)    call(op, 5, A(a), A(b), A(c), A(d), A(e), 0, 0)
#define C6(op, a, b, c, d, e, f) call(op, 6, A(a), A(b), A(c), A(d), A(e), A(f), 0)
#define C7(op, a, b, c, d, e, f, g) call(op, 7, A(a), A(b), A(c), A(d), A(e), A(f), A(g))

/* pm_eng_v from the blob's, after a call that may have changed it. */
static void
view(void)
{
	pm_wire w;
	UInt32 n;

	n = C2(PM_ARM_OP_ENG_VIEW, wbuf, sizeof wbuf);
	if (n == 0 || n > sizeof wbuf) {
		return;
	}
	pm_wire_start(&w, wbuf, n, 0);
	pm_wire_view(&w, &pm_eng_v);
}

static int
ret(UInt32 r)
{
	view();
	return (int)(Int32)r;
}

/* The account in wbuf; its length. */
static UInt32
acct_out(const pm_eng_acct *a)
{
	pm_wire w;

	pm_wire_start(&w, wbuf, sizeof wbuf, 1);
	pm_wire_acct(&w, (pm_eng_acct *)a);
	return w.len;
}

/* The blob check in px_init covers the device; PACE means OS 5. */
UInt16 px_device_alert(void) { return 0; }

long
px_zone_minutes(void)
{
	return (long)PrefGetPreference(prefTimeZone)
		+ (long)PrefGetPreference(prefDaylightSavingAdjustment);
}

Int16 px_top_item(ListType *lp) { return LstGetTopItem(lp); }
void px_win_bounds(WinHandle w, RectangleType *r) { WinGetBounds(w, r); }
UInt16 px_obj_index(FormPtr f, UInt16 id) { return FrmGetObjectIndex(f, id); }

Boolean
px_init(void)
{
	Err err;
	char s[72];

	arm = false;
	if (!armlet_have()) {
		return false;
	}
	err = armlet_load();
	if (err != 0) {
		StrPrintF(s, "ARM blob not loaded (0x%lx)", (unsigned long)err);
		applog(s);
		return false;
	}
	if (C0(PM_ARM_OP_HELLO) != (PM_ARM_HELLO | 1)) {
		applog("ARM blob didn't answer");
		armlet_free();
		return false;
	}
	arm = true;
	StrPrintF(s, "ARM blob: %lu bytes and %lu bss at 0x%lx, cache flush %lu",
		armlet_image(), armlet_bss(), armlet_base(), armlet_flushed());
	applog(s);
	return true;
}

void
px_quit(void)
{
	if (arm) {
		C0(PM_ARM_OP_ENG_QUIT);
		arm = false;
	}
	armlet_free();
}

Boolean
px_arm(void)
{
	return true;
}

UInt32
px_stack(void)
{
	return arm ? C0(PM_ARM_OP_STACK) : 0;
}

int
px_start(char *text, UInt32 idle_ms)
{
	return ret(C2(PM_ARM_OP_ENG_START, text, idle_ms));
}

void
px_stop(int logout, UInt32 timeout_ms)
{
	if (arm) {
		C2(PM_ARM_OP_ENG_STOP, logout, timeout_ms);
		view();
	}
}

int
px_account(const pm_eng_acct *a)
{
	UInt32 n = acct_out(a);
	int err = ret(C2(PM_ARM_OP_ENG_ACCOUNT, wbuf, n));

	MemSet(wbuf, sizeof wbuf, 0);   /* the password */
	return err;
}

void
px_secrets(const pm_eng_acct *a)
{
	UInt32 n = a != NULL ? acct_out(a) : 0;

	C2(PM_ARM_OP_ENG_SECRETS, a != NULL ? wbuf : NULL, n);
	MemSet(wbuf, sizeof wbuf, 0);
}

void
px_close(int logout, UInt32 timeout_ms)
{
	C2(PM_ARM_OP_ENG_CLOSE, logout, timeout_ms);
	view();
}

void
px_cache_close(void)
{
	C0(PM_ARM_OP_ENG_CACHE_CLOSE);
	view();
}

int
px_ready(void)
{
	return ret(C0(PM_ARM_OP_ENG_READY));
}

int
px_sync(void)
{
	return ret(C0(PM_ARM_OP_ENG_SYNC));
}

int
px_hdr(int i, pm_imap_hdr *h)
{
	UInt8 b[4 + sizeof *h + 16];
	pm_wire w;
	int err;

	err = (int)(Int32)C4(PM_ARM_OP_ENG_HDR, i, b, sizeof b, 0);
	if (err == PM_OK) {
		pm_wire_start(&w, b, sizeof b, 0);
		pm_wire_hdr(&w, h);
	}
	return err;
}

Boolean
px_has_body(UInt32 uid)
{
	return C1(PM_ARM_OP_ENG_HAS_BODY, uid) != 0;
}

int
px_open(int i)
{
	return ret(C1(PM_ARM_OP_ENG_OPEN, i));
}

int
px_fetch(void)
{
	return ret(C0(PM_ARM_OP_ENG_FETCH));
}

int
px_rest(void)
{
	return ret(C0(PM_ARM_OP_ENG_REST));
}

int
px_change(int op, UInt32 uid)
{
	return ret(C2(PM_ARM_OP_ENG_CHANGE, op, uid));
}

int
px_queue_now(UInt32 uid)
{
	return ret(C1(PM_ARM_OP_ENG_QUEUE_NOW, uid));
}

int
px_label(UInt32 uid, const char *label)
{
	return ret(C2(PM_ARM_OP_ENG_LABEL, uid, label));
}

int
px_labels(void)
{
	return ret(C0(PM_ARM_OP_ENG_LABELS));
}

int
px_folder(const char *name)
{
	return ret(C1(PM_ARM_OP_ENG_FOLDER, name));
}

int
px_env(void)
{
	return ret(C0(PM_ARM_OP_ENG_ENV));
}

UInt32
px_reply(int kind, pm_eng_reply_out *out, char *body, UInt32 max)
{
	return C4(PM_ARM_OP_ENG_REPLY, kind, out, body, max);
}

int
px_squeeze(UInt32 need)
{
	return ret(C1(PM_ARM_OP_ENG_SQUEEZE, need));
}

int
px_send(const char *to, const char *cc, const char *subj, const char *body,
	const char *irt, const char *refs, long tz)
{
	return ret(C7(PM_ARM_OP_ENG_SEND, to, cc, subj, body, irt, refs, tz));
}

int
px_test(const pm_eng_acct *a, char *server, UInt32 max)
{
	UInt32 n = acct_out(a);
	int err = ret(C4(PM_ARM_OP_ENG_TEST, wbuf, n, server, max));

	MemSet(wbuf, sizeof wbuf, 0);
	return err;
}

int
px_cache_op(const char *name, int op, UInt32 budget, UInt32 cap, UInt32 *used,
	UInt32 *budget_out)
{
	UInt32 u = 0, b = 0;
	int err;

	/* The blob writes them big-endian, which is a 68k UInt32. */
	err = (int)(Int32)C6(PM_ARM_OP_ENG_CACHE_OP, name, op, budget, cap, &u, &b);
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
	return (int)(Int32)C6(PM_ARM_OP_ENG_CONVERT, cache, labels, budget, cap, buf, folders);
}

Boolean
px_rand(void)
{
	return C0(PM_ARM_OP_ENG_RAND) != 0;
}

int
px_unlock(const UInt8 *rec, const char *pass, UInt32 len, pm_lock_key *key)
{
	return (int)(Int32)C4(PM_ARM_OP_ENG_UNLOCK, rec, pass, len, key);
}

int
px_create(UInt8 *rec, UInt32 iter, const char *pass, UInt32 len, pm_lock_key *key)
{
	return (int)(Int32)C5(PM_ARM_OP_ENG_CREATE, rec, iter, pass, len, key);
}

int
px_seal(const pm_lock_key *key, int kind, UInt32 id, const void *plain, UInt32 len,
	UInt8 *out)
{
	return (int)(Int32)C6(PM_ARM_OP_ENG_SEAL, key, kind, id, plain, len, out);
}

int
px_unseal(const pm_lock_key *key, int kind, UInt32 id, const UInt8 *in, UInt32 inlen,
	UInt8 *out, UInt32 *outlen)
{
	return (int)(Int32)C7(PM_ARM_OP_ENG_UNSEAL, key, kind, id, in, inlen, out, outlen);
}

void
px_mac(const pm_lock_key *key, const UInt8 *data, UInt32 len, UInt8 *mac)
{
	C4(PM_ARM_OP_ENG_MAC, key, data, len, mac);
}

Boolean
px_mac_ok(const pm_lock_key *key, const UInt8 *data, UInt32 len, const UInt8 *mac)
{
	return C4(PM_ARM_OP_ENG_MAC_OK, key, data, len, mac) != 0;
}

void
px_stores(const pm_lock_key *secret, const pm_lock_key *cache, const pm_lock_key *open0,
	const pm_lock_key *open1, int strict)
{
	C5(PM_ARM_OP_ENG_STORES, secret, cache, open0, open1, strict);
}

int
px_reseal(const char *id, const UInt8 *key, const char *store, const pm_lock_key *from)
{
	return (int)(Int32)C4(PM_ARM_OP_ENG_RESEAL, id, key, store, from);
}

int
px_pair_wipe(const char *store)
{
	return (int)(Int32)C1(PM_ARM_OP_ENG_PAIR_WIPE, store);
}
