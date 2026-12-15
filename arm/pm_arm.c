/*
 * The ARM blob's entry, called from palm/armlet.c through PceNativeCall
 * on Palm OS 5. Built with arm-palmos-gcc -fno-pic and loaded by
 * armlet.c, which copies the image into one heap chunk and adds its
 * address to every absolute word, so globals and pointers work as usual.
 * The entry has to be the first thing in the image (arm/blob.ld).
 * r9 is left alone (-ffixed-r9), as Palm OS keeps its own value there.
 * Each op runs on the blob's own stack (arm/stack.s), so a TLS handshake
 * doesn't depend on how much of the OS's native stack is free. A call
 * that comes in while one is running (from a 68k callback) runs on the
 * stack it's on, so it doesn't overwrite the one below it.
 *
 * The engine's ops (core/pm_eng.h) take numbers and byte pointers as
 * they come; its structs come and go through pm_wire.
 */
#include <string.h>
#include "pm_crypto.h"
#include "pm_eng.h"
#include "pm_lock.h"
#include "pm_prog.h"
#include "pm_plat.h"
#include "pm_wire.h"
#include "pm_arm.h"
#include "arm68k.h"

/*
 * The blob's stack; .bss starts zeroed, so the deepest non-zero word
 * shows the most used. On Frond's T|X the real ops peaked at 4600 bytes
 * (a sync, an open, a full TLS 1.3 handshake to Gmail), PACE's callbacks
 * included; 8 KB leaves room for the ops not measured there.
 */
#define STACK_LEN  8192UL
static unsigned long stack[STACK_LEN / 4] __attribute__((aligned(8)));

unsigned long pm_arm_on_stack(unsigned long (*fn)(void *), void *arg, void *top);

typedef unsigned long call68k_fn(const void *emul, unsigned long fn,
	const void *args, unsigned long size);

/* Set for the length of one call. */
static const void *emul;
static call68k_fn *call68k;
static unsigned long prog68k, plat68k;

/* Checked by PM_ARM_OP_HELLO: one in .bss, one in .data, pointers to relocate. */
static unsigned long calls;
static int depth;           /* calls running, more than 1 when one came in from a callback */
static unsigned long seed = 0x5eed1234UL;
static const char *const names[] = { "sha256", "chacha20", "pbkdf2" };

static unsigned long
rd32(const unsigned char *p)
{
	return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16)
		| ((unsigned long)p[2] << 8) | p[3];
}

static void
wr32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

/* pm_prog on the ARM side: the 68k function gets three 32-bit arguments on its stack. */
static int
prog_68k(int what, unsigned long n, unsigned long total)
{
	unsigned char args[12];

	wr32(args, (unsigned long)what);
	wr32(args + 4, n);
	wr32(args + 8, total);
	return (int)call68k(emul, prog68k, args, sizeof args);
}

unsigned long
pm_arm_68k(unsigned long cb, unsigned long a1, unsigned long a2,
	unsigned long a3, unsigned long a4, unsigned long a5, unsigned long a6)
{
	unsigned char args[4 * (1 + PM_ARM_CB_ARGS)];

	wr32(args, cb);
	wr32(args + 4, a1);
	wr32(args + 8, a2);
	wr32(args + 12, a3);
	wr32(args + 16, a4);
	wr32(args + 20, a5);
	wr32(args + 24, a6);
	return call68k(emul, plat68k, args, sizeof args);
}

void
pm_arm_fatal(const char *msg)
{
	for (;;) {
		pm_arm_68k(PM_ARM_CB_FATAL, (unsigned long)msg, 0, 0, 0, 0, 0);
	}
}

/* The most of the blob's stack used so far, from the zeroed words left at its bottom. */
static unsigned long
stack_used(void)
{
	unsigned long i;

	for (i = 0; i < STACK_LEN / 4 && stack[i] == 0; i ++) {
	}
	return STACK_LEN - 4 * i;
}

static unsigned long
hello(void)
{
	if (seed != 0x5eed1234UL || strcmp(names[2], "pbkdf2") != 0
		|| strlen(names[0]) != 6) {
		return PM_ARM_BAD;
	}
	return PM_ARM_HELLO | (calls & 0xff);
}

/*
 * The engine's memory: one arena in .bss, first fit, with a header
 * before each block. Sizes are rounded to 8 so everything stays aligned.
 */
#define ARENA_LEN  (160UL * 1024UL)
static unsigned long arena[ARENA_LEN / 4] __attribute__((aligned(8)));
static int arena_ready;

typedef struct blk {
	unsigned long size;   /* bytes after the header */
	unsigned long used;
} blk;

#define BLK_HDR  8UL

static void
arena_init(void)
{
	blk *b = (blk *)arena;

	b->size = ARENA_LEN - BLK_HDR;
	b->used = 0;
	arena_ready = 1;
}

static blk *
blk_next(blk *b)
{
	unsigned char *n = (unsigned char *)b + BLK_HDR + b->size;

	return n < (unsigned char *)arena + ARENA_LEN ? (blk *)n : 0;
}

void *
pm_eng_mem(unsigned long n)
{
	blk *b, *rest;

	if (!arena_ready) {
		arena_init();
	}
	if (pm_plat_alloc_fails()) {
		return 0;
	}
	n = (n + 7) & ~7UL;
	for (b = (blk *)arena; b != 0; b = blk_next(b)) {
		if (b->used || b->size < n) {
			continue;
		}
		if (b->size >= n + BLK_HDR + 64) {
			rest = (blk *)((unsigned char *)b + BLK_HDR + n);
			rest->size = b->size - n - BLK_HDR;
			rest->used = 0;
			b->size = n;
		}
		b->used = 1;
		return (unsigned char *)b + BLK_HDR;
	}
	return 0;
}

void
pm_eng_mem_free(void *p)
{
	blk *b, *n;

	if (p == 0) {
		return;
	}
	b = (blk *)((unsigned char *)p - BLK_HDR);
	b->used = 0;
	/* Free neighbours join up, from the start. */
	for (b = (blk *)arena; b != 0; b = blk_next(b)) {
		while (!b->used && (n = blk_next(b)) != 0 && !n->used) {
			b->size += BLK_HDR + n->size;
		}
	}
}

/* An account or view through pm_wire. */
static pm_eng_acct acct;

static int
acct_in(const void *buf, unsigned long len)
{
	pm_wire w;

	memset(&acct, 0, sizeof acct);
	pm_wire_start(&w, (void *)buf, len, 0);
	pm_wire_acct(&w, &acct);
	return !w.over;
}

static unsigned long
view_out(void *buf, unsigned long max)
{
	pm_wire w;

	pm_wire_start(&w, buf, max, 1);
	pm_wire_view(&w, &pm_eng_v);
	return w.over ? 0 : w.len;
}

#define I(x)   ((int)(long)(x))
#define P(x)   ((void *)(x))
#define S(x)   ((const char *)(x))
#define K(x)   ((pm_lock_key *)(x))
#define R(x)   ((unsigned long)(long)(x))

static unsigned long
eng(unsigned long op, unsigned long *a)
{
	pm_imap_hdr h;
	pm_wire w;
	unsigned long r, n1, n2;

	switch (op) {
	case PM_ARM_OP_ENG_VIEW:
		return view_out(P(a[0]), a[1]);
	case PM_ARM_OP_ENG_START:
		return R(pm_eng_start((char *)a[0], a[1]));
	case PM_ARM_OP_ENG_STOP:
		pm_eng_stop(I(a[0]), a[1]);
		return 0;
	case PM_ARM_OP_ENG_ACCOUNT:
		r = acct_in(P(a[0]), a[1]) ? R(pm_eng_account(&acct)) : R(PM_ERR_PARAM);
		memset(&acct, 0, sizeof acct);
		return r;
	case PM_ARM_OP_ENG_SECRETS:
		if (a[0] == 0) {
			pm_eng_secrets(0);
		} else if (acct_in(P(a[0]), a[1])) {
			pm_eng_secrets(&acct);
		}
		memset(&acct, 0, sizeof acct);
		return 0;
	case PM_ARM_OP_ENG_CLOSE:
		pm_eng_close(I(a[0]), a[1]);
		return 0;
	case PM_ARM_OP_ENG_CACHE_CLOSE:
		pm_eng_cache_close();
		return 0;
	case PM_ARM_OP_ENG_READY:
		return R(pm_eng_ready());
	case PM_ARM_OP_ENG_SYNC:
		return R(pm_eng_sync());
	case PM_ARM_OP_ENG_HDR:
		r = R(pm_eng_hdr(I(a[0]), &h));
		if (r == R(PM_OK)) {
			pm_wire_start(&w, P(a[1]), a[2], 1);
			pm_wire_hdr(&w, &h);
			if (w.over) {
				r = R(PM_ERR_PARAM);
			}
		}
		return r;
	case PM_ARM_OP_ENG_HAS_BODY:
		return R(pm_eng_has_body(a[0]));
	case PM_ARM_OP_ENG_OPEN:
		return R(pm_eng_open(I(a[0])));
	case PM_ARM_OP_ENG_FETCH:
		return R(pm_eng_fetch());
	case PM_ARM_OP_ENG_REST:
		return R(pm_eng_rest());
	case PM_ARM_OP_ENG_CHANGE:
		return R(pm_eng_change(I(a[0]), a[1]));
	case PM_ARM_OP_ENG_QUEUE_NOW:
		return R(pm_eng_queue_now(a[0]));
	case PM_ARM_OP_ENG_LABEL:
		return R(pm_eng_label(a[0], S(a[1])));
	case PM_ARM_OP_ENG_LABELS:
		return R(pm_eng_labels());
	case PM_ARM_OP_ENG_FOLDER:
		return R(pm_eng_folder(S(a[0])));
	case PM_ARM_OP_ENG_ENV:
		return R(pm_eng_env());
	case PM_ARM_OP_ENG_REPLY:
		return pm_eng_reply(I(a[0]), (pm_eng_reply_out *)a[1], (char *)a[2], a[3]);
	case PM_ARM_OP_ENG_SQUEEZE:
		return R(pm_eng_squeeze(a[0]));
	case PM_ARM_OP_ENG_SEND:
		return R(pm_eng_send(S(a[0]), S(a[1]), S(a[2]), S(a[3]), S(a[4]), S(a[5]),
			(long)a[6]));
	case PM_ARM_OP_ENG_TEST:
		r = acct_in(P(a[0]), a[1]) ? R(pm_eng_test(&acct, (char *)a[2], a[3]))
			: R(PM_ERR_PARAM);
		memset(&acct, 0, sizeof acct);
		return r;
	case PM_ARM_OP_ENG_CACHE_OP:
		n1 = n2 = 0;
		r = R(pm_eng_cache_op(S(a[0]), I(a[1]), a[2], a[3], &n1, &n2));
		wr32((unsigned char *)a[4], n1);
		wr32((unsigned char *)a[5], n2);
		return r;
	case PM_ARM_OP_ENG_CONVERT:
		return R(pm_eng_convert(S(a[0]), S(a[1]), a[2], a[3], (unsigned char *)a[4],
			I(a[5])));
	case PM_ARM_OP_ENG_RAND:
		return R(pm_eng_rand());
	case PM_ARM_OP_ENG_UNLOCK:
		return R(pm_eng_unlock((const unsigned char *)a[0], S(a[1]), a[2], K(a[3])));
	case PM_ARM_OP_ENG_CREATE:
		return R(pm_eng_create((unsigned char *)a[0], a[1], S(a[2]), a[3], K(a[4])));
	case PM_ARM_OP_ENG_SEAL:
		return R(pm_eng_seal(K(a[0]), I(a[1]), a[2], P(a[3]), a[4], (unsigned char *)a[5]));
	case PM_ARM_OP_ENG_UNSEAL:
		n1 = 0;
		r = R(pm_eng_unseal(K(a[0]), I(a[1]), a[2], (const unsigned char *)a[3], a[4],
			(unsigned char *)a[5], &n1));
		wr32((unsigned char *)a[6], n1);
		return r;
	case PM_ARM_OP_ENG_MAC:
		pm_eng_mac(K(a[0]), (const unsigned char *)a[1], a[2], (unsigned char *)a[3]);
		return 0;
	case PM_ARM_OP_ENG_MAC_OK:
		return R(pm_eng_mac_ok(K(a[0]), (const unsigned char *)a[1], a[2],
			(const unsigned char *)a[3]));
	case PM_ARM_OP_ENG_STORES:
		pm_eng_stores(K(a[0]), K(a[1]), K(a[2]), K(a[3]), I(a[4]));
		return 0;
	case PM_ARM_OP_ENG_RESEAL:
		return R(pm_eng_reseal(S(a[0]), (const unsigned char *)a[1], S(a[2]), K(a[3])));
	case PM_ARM_OP_ENG_QUIT:
		pm_eng_quit();
		return 0;
	case PM_ARM_OP_ENG_PAIR_WIPE:
		pm_eng_pair_wipe(S(a[0]));
		return 0;
	}
	return PM_ARM_BAD;
}

typedef struct {
	unsigned long op;
	unsigned long a[PM_ARM_ARGS];
} req;

static unsigned long
run(void *v)
{
	req *q = (req *)v;
	unsigned long *a = q->a, r;

	switch (q->op) {
	case PM_ARM_OP_HELLO:
		r = hello();
		break;
	case PM_ARM_OP_STACK:
		r = stack_used();
		break;
	default:
		r = eng(q->op, a);
		break;
	}
	return r;
}

unsigned long pm_arm_entry(const void *e, void *ud, call68k_fn *cb)
	__attribute__((section(".text.entry")));

unsigned long
pm_arm_entry(const void *e, void *ud, call68k_fn *cb)
{
	const unsigned char *c = (const unsigned char *)ud;
	int (*old_prog)(int, unsigned long, unsigned long);
	const void *old_emul;
	call68k_fn *old_call;
	unsigned long old_p68, old_plat, r;
	req q;
	unsigned int i;

	old_emul = emul;
	old_call = call68k;
	old_p68 = prog68k;
	old_plat = plat68k;
	old_prog = pm_prog_fn;
	emul = e;
	call68k = cb;
	prog68k = rd32(c + 4 + 4 * PM_ARM_ARGS);
	plat68k = rd32(c + 8 + 4 * PM_ARM_ARGS);
	pm_prog_fn = prog68k != 0 ? prog_68k : 0;
	q.op = rd32(c);
	for (i = 0; i < PM_ARM_ARGS; i ++) {
		q.a[i] = rd32(c + 4 + 4 * i);
	}
	calls ++;
	if (depth == 0) {
		depth ++;
		r = pm_arm_on_stack(run, &q, stack + STACK_LEN / 4);
		depth --;
	} else {
		depth ++;
		r = run(&q);
		depth --;
	}
	emul = old_emul;
	call68k = old_call;
	prog68k = old_p68;
	plat68k = old_plat;
	pm_prog_fn = old_prog;
	return r;
}
