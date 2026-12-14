/*
 * ARM blob check and timings at launch, in builds made with ARM=bench
 * (PM_ARM_BENCH): loads the blob, checks its globals and the table over
 * 64 KB, then times PBKDF2-HMAC-SHA256 at pm_lock's count and ChaCha20
 * in the 68k code (under PACE on Palm OS 5) and in the ARM blob, with a
 * 68k progress callback called from the ARM side. Before those, on-device
 * TLS from the ARM blob to imap.gmail.com:993, a full handshake and then
 * a resumption with its ticket. Lines go to the log for
 * tools/frond-run.py --tx --arm.
 */
#ifdef PM_ARM_BENCH

#include <PalmOS.h>
#include "applog.h"
#include "armlet.h"
#include "plat_palm.h"
#include "pm_crypto.h"
#include "pm_lock.h"
#include "pm_prog.h"
#include "armbench.h"

#define PASS      "correct horse battery staple"
#define BUF_LEN   16384UL
#define ARM_ITER  48000UL
#define TLS_HOST  "imap.gmail.com"
#define TLS_PORT  993

static UInt32 cb_calls, cb_last;

static UInt32
be32(const UInt8 *p)
{
	return ((UInt32)p[0] << 24) | ((UInt32)p[1] << 16) | ((UInt32)p[2] << 8) | p[3];
}

/* pm_prog for the ARM side's PBKDF2, run as 68k code through PACE. */
static int
bench_prog(int what, unsigned long n, unsigned long total)
{
	if (what == PM_PROG_COUNT) {
		cb_calls ++;
		cb_last = n;
	}
	return 0;
}

static UInt32
since(UInt32 t0)
{
	return (TimGetTicks() - t0) * 1000UL / SysTicksPerSecond();
}

/* The first 8 bytes of p as 16 hex digits and a NUL, built by hand as
   StrPrintF's %x reads 16-bit arguments and -mnoshort passes 32. */
static void
hex8(char *s, const UInt8 *p)
{
	static const char dig[] = "0123456789abcdef";
	UInt16 i;

	for (i = 0; i < 8; i ++) {
		*s ++ = dig[p[i] >> 4];
		*s ++ = dig[p[i] & 15];
	}
	*s = 0;
}

static void
pbkdf2(Boolean arm)
{
	UInt8 salt[16], out68[32], outarm[32];
	UInt32 args[7], t0, ms, i;
	char s[120], h[17];

	for (i = 0; i < 16; i ++) {
		salt[i] = (UInt8)(i * 3 + 1);
	}
	if (arm) {
		args[0] = (UInt32)PASS;
		args[1] = StrLen(PASS);
		args[2] = (UInt32)salt;
		args[3] = 16;
		args[4] = PM_LOCK_ITER;
		args[5] = (UInt32)outarm;
		args[6] = 32;
		t0 = TimGetTicks();
		armlet_call(PM_ARM_OP_PBKDF2, args, 7, NULL);
		ms = since(t0);
		hex8(h, outarm);
		StrPrintF(s, "PBKDF2 %lu ARM: %lu ms, %s", PM_LOCK_ITER, ms, h);
		applog(s);
		/* Keep outarm for the 68k comparison below. */
		args[5] = (UInt32)out68;
		args[4] = ARM_ITER;
		t0 = TimGetTicks();
		armlet_call(PM_ARM_OP_PBKDF2, args, 7, NULL);
		ms = since(t0);
		StrPrintF(s, "PBKDF2 %lu ARM: %lu ms", ARM_ITER, ms);
		applog(s);
		args[4] = 40;
		cb_calls = cb_last = 0;
		armlet_call(PM_ARM_OP_PBKDF2, args, 7, bench_prog);
		StrPrintF(s, "PBKDF2 40 ARM: 68k callback %lu times, last %lu", cb_calls, cb_last);
		applog(s);
	}
	t0 = TimGetTicks();
	for (i = 0; i < PM_LOCK_ITER / 40; i ++) {
		pm_pbkdf2_sha256(PASS, StrLen(PASS), salt, 16, 40, out68, 32);
	}
	ms = since(t0);
	StrPrintF(s, "PBKDF2 68k: %lu runs of 40 in %lu ms", PM_LOCK_ITER / 40, ms);
	applog(s);
	t0 = TimGetTicks();
	pm_pbkdf2_sha256(PASS, StrLen(PASS), salt, 16, PM_LOCK_ITER, out68, 32);
	ms = since(t0);
	hex8(h, out68);
	StrPrintF(s, "PBKDF2 %lu 68k: %lu ms, %s, %s", PM_LOCK_ITER, ms, h,
		!arm ? "no ARM" : MemCmp(out68, outarm, 32) == 0 ? "same as ARM" : "DIFFERENT");
	applog(s);
}

/* One PM_ARM_OP_TLS run; what is the log's name for it. */
static void
tls_run(const char *what, UInt32 flags)
{
	UInt8 res[4 * PM_ARM_TLS_WORDS];
	UInt32 args[6], w[PM_ARM_TLS_WORDS], i, ms, t0;
	char out[200], s[200], *nl;

	args[0] = (UInt32)TLS_HOST;
	args[1] = TLS_PORT;
	args[2] = (UInt32)out;
	args[3] = sizeof out;
	args[4] = (UInt32)res;
	args[5] = flags;
	MemSet(res, sizeof res, 0);
	out[0] = 0;
	t0 = TimGetTicks();
	armlet_call(PM_ARM_OP_TLS, args, 6, NULL);
	ms = since(t0);
	for (i = 0; i < PM_ARM_TLS_WORDS; i ++) {
		w[i] = be32(res + 4 * i);
	}
	StrPrintF(s, "TLS %s: error %ld, rand %lu ms, connect %lu ms, handshake %lu ms, to the greeting %lu ms, call %lu ms",
		what, (long)w[PM_ARM_TLS_ERR], w[PM_ARM_TLS_RAND], w[PM_ARM_TLS_CONNECT],
		w[PM_ARM_TLS_HANDSHAKE], w[PM_ARM_TLS_TOTAL], ms);
	applog(s);
	StrPrintF(s, "TLS %s: %s, %lu tickets, session %lu bytes, mbedTLS %ld, cert flags %lx",
		what, w[PM_ARM_TLS_RESUMED] ? "resumed" : "full", w[PM_ARM_TLS_TICKETS],
		w[PM_ARM_TLS_SESSION], (long)w[PM_ARM_TLS_MBEDTLS], w[PM_ARM_TLS_VFLAGS]);
	applog(s);
	nl = StrChr(out, '\n');
	if (nl != NULL) {
		*nl = 0;
		StrPrintF(s, "TLS %s: %s", what, out);
		applog(s);
		StrNCopy(s, nl + 1, 120);
		s[120] = 0;
		applog(s);
	}
}

static void
tls(void)
{
	UInt32 t0, ms;
	Err err;
	char s[80];

	t0 = TimGetTicks();
	err = pm_palm_net_open();
	ms = since(t0);
	StrPrintF(s, "NetLib open: %lu ms, error %lx", ms, (UInt32)err);
	applog(s);
	tls_run("full", PM_ARM_TLS_NEW);
	tls_run("again", 0);
	StrPrintF(s, "ARM stack: %lu of 24576 bytes used", armlet_call(PM_ARM_OP_STACK, NULL, 0, NULL));
	applog(s);
}

static UInt32
kbs(UInt32 bytes, UInt32 ms)
{
	return ms == 0 ? 0 : bytes / ms * 1000UL / 1024UL;
}

static void
chacha(Boolean arm)
{
	UInt8 key[32], nonce[12], *a, *b;
	UInt32 args[7], t0, ms68, msarm, i, n68, narm;
	Boolean same;
	char s[120];

	a = (UInt8 *)MemPtrNew(BUF_LEN);
	b = (UInt8 *)MemPtrNew(BUF_LEN);
	if (a == NULL || b == NULL) {
		applog("ChaCha20 bench: no memory");
		if (a != NULL) {
			MemPtrFree(a);
		}
		if (b != NULL) {
			MemPtrFree(b);
		}
		return;
	}
	for (i = 0; i < 32; i ++) {
		key[i] = (UInt8)(i * 5 + 2);
	}
	for (i = 0; i < 12; i ++) {
		nonce[i] = (UInt8)(i + 9);
	}
	for (i = 0; i < BUF_LEN; i ++) {
		a[i] = b[i] = (UInt8)(i * 13);
	}
	n68 = 8;
	t0 = TimGetTicks();
	for (i = 0; i < n68; i ++) {
		pm_chacha20_xor(key, 1, nonce, a, a, BUF_LEN);
	}
	ms68 = since(t0);
	StrPrintF(s, "ChaCha20 68k: %lu KB in %lu ms, %lu KB/s", n68 * BUF_LEN / 1024, ms68,
		kbs(n68 * BUF_LEN, ms68));
	applog(s);
	if (arm) {
		/* The same 8 passes in ARM must give the same bytes. */
		args[0] = (UInt32)key;
		args[1] = 1;
		args[2] = (UInt32)nonce;
		args[3] = (UInt32)b;
		args[4] = (UInt32)b;
		args[5] = BUF_LEN;
		args[6] = n68;
		armlet_call(PM_ARM_OP_CHACHA, args, 7, NULL);
		same = MemCmp(a, b, BUF_LEN) == 0;
		narm = 256;
		args[6] = narm;
		t0 = TimGetTicks();
		armlet_call(PM_ARM_OP_CHACHA, args, 7, NULL);
		msarm = since(t0);
		StrPrintF(s, "ChaCha20 ARM: %lu KB in %lu ms, %lu KB/s, %s", narm * BUF_LEN / 1024, msarm,
			kbs(narm * BUF_LEN, msarm), same ? "same" : "DIFFERENT");
		applog(s);
	}
	MemPtrFree(a);
	MemPtrFree(b);
}

void
armbench_run(void)
{
	UInt32 t0, ms, r1, r2, want, i;
	Boolean arm;
	Err err;
	char s[160];

	StrPrintF(s, "ARM bench, %lu ticks a second", (UInt32)SysTicksPerSecond());
	applog(s);
	arm = armlet_have();
	if (!arm) {
		applog("ARM: not an ARM Palm, 68k only");
	} else {
		t0 = TimGetTicks();
		err = armlet_load();
		ms = since(t0);
		if (err != 0) {
			StrPrintF(s, "ARM blob: load failed, error %lx", (UInt32)err);
			applog(s);
			arm = false;
		} else {
			StrPrintF(s, "ARM blob at %lx loaded in %lu ms: image %lu bytes in %lu pieces, bss %lu, %lu relocations, cache flush %lu",
				armlet_base(), ms, armlet_image(), (UInt32)armlet_pieces(), armlet_bss(), armlet_relocs(),
				armlet_flushed());
			applog(s);
			r1 = armlet_call(PM_ARM_OP_HELLO, NULL, 0, NULL);
			r2 = armlet_call(PM_ARM_OP_HELLO, NULL, 0, NULL);
			StrPrintF(s, "ARM hello %lx then %lx: %s", r1, r2,
				r1 == (PM_ARM_HELLO | 1) && r2 == (PM_ARM_HELLO | 2) ? "globals ok" : "WRONG");
			applog(s);
			want = 0;
			for (i = 0; i < PM_ARM_BIG_LEN; i ++) {
				want += PM_ARM_BIG_BYTE(i);
			}
			r1 = armlet_call(PM_ARM_OP_BIG, NULL, 0, NULL);
			StrPrintF(s, "ARM table over 64 KB: sum %lu, %s", r1, r1 == want ? "ok" : "WRONG");
			applog(s);
			tls();
		}
	}
	pbkdf2(arm);
	chacha(arm);
	armlet_free();
	applog("ARM bench done");
}

#endif
