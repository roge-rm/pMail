/*
 * The ARM blob's entry, called from palm/armlet.c through PceNativeCall
 * on Palm OS 5. Built with arm-palmos-gcc -fno-pic and loaded by
 * armlet.c, which copies the image into one heap chunk and adds its
 * address to every absolute word, so globals and pointers work as usual.
 * The entry has to be the first thing in the image (arm/blob.ld).
 * r9 is left alone (-ffixed-r9), as Palm OS keeps its own value there.
 * Each op runs on the blob's own stack (arm/stack.s), so a TLS handshake
 * doesn't depend on how much of the OS's native stack is free.
 */
#include <string.h>
#include "pm_crypto.h"
#include "pm_lock.h"
#include "pm_prog.h"
#include "pm_tls.h"
#include "pm_plat.h"
#include "pm_arm.h"
#include "arm68k.h"

/* The blob's stack; .bss starts zeroed, so the deepest non-zero word shows the most used. */
#define STACK_LEN  24576UL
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
static unsigned long seed = 0x5eed1234UL;
static const char *const names[] = { "sha256", "chacha20", "pbkdf2" };

#ifdef PM_ARM_BIG
extern const unsigned char pm_arm_big[];
extern const unsigned char *const pm_arm_big_at[3];
#endif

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

/* The TLS test's state, kept between calls so the second can resume. */
static pm_tls tls;
static pm_rand rnd;
static pm_tls_session sess;
static unsigned char pool[PM_TLS_BUFSIZE];

static char *
add(char *p, char *end, const char *s)
{
	while (*s != 0 && p < end) {
		*p++ = *s++;
	}
	return p;
}

/* Reads one line into p (CR and LF dropped); its length or an error. */
static long
read_line(char *p, unsigned long max)
{
	unsigned long n;
	long r;
	char c;

	n = 0;
	for (;;) {
		r = pm_tls_read(&tls, &c, 1);
		if (r < 0) {
			return r;
		}
		if (c == '\n') {
			break;
		}
		if (c != '\r' && n + 1 < max) {
			p[n++] = c;
		}
	}
	p[n] = 0;
	return (long)n;
}

static unsigned long
tls_test(const char *host, unsigned long port, char *out, unsigned long outlen,
	unsigned char *res, unsigned long flags)
{
	unsigned long w[PM_ARM_TLS_WORDS], t0, i;
	char *p, *end;
	long r;
	int err;

	memset(w, 0, sizeof w);
	if (outlen < 2) {
		return (unsigned long)PM_ERR_PARAM;
	}
	out[0] = 0;
	if (flags & PM_ARM_TLS_NEW) {
		memset(&sess, 0, sizeof sess);
	}
	err = PM_OK;
	if (!rnd.ready) {
		t0 = pm_plat_msec();
		err = pm_rand_init(&rnd);
		w[PM_ARM_TLS_RAND] = pm_plat_msec() - t0;
	}
	if (err == PM_OK) {
		pm_tls_init(&tls, pool, sizeof pool);
		t0 = pm_plat_msec();
		err = pm_tls_open(&tls, &rnd, host, (unsigned short)port, &sess, 20000);
		w[PM_ARM_TLS_CONNECT] = tls.connect_ms;
		w[PM_ARM_TLS_HANDSHAKE] = tls.handshake_ms;
		w[PM_ARM_TLS_MBEDTLS] = (unsigned long)tls.tls_err;
		w[PM_ARM_TLS_VFLAGS] = tls.vflags;
	}
	if (err == PM_OK) {
		end = out + outlen - 1;
		p = add(out, end, pm_tls_version(&tls));
		p = add(p, end, " ");
		p = add(p, end, pm_tls_suite_name(pm_tls_suite(&tls)));
		p = add(p, end, " ");
		p = add(p, end, pm_tls_curve_name(pm_tls_curve(&tls)));
		p = add(p, end, "\n");
		*p = 0;
		r = read_line(p, (unsigned long)(end - p) + 1);
		w[PM_ARM_TLS_TOTAL] = pm_plat_msec() - t0;
		if (r < 0) {
			err = (int)r;
		} else {
			pm_tls_write(&tls, "a1 LOGOUT\r\n", 11);
			pm_tls_flush(&tls);
		}
		w[PM_ARM_TLS_RESUMED] = (unsigned long)tls.resumed;
		w[PM_ARM_TLS_TICKETS] = (unsigned long)tls.tickets;
		w[PM_ARM_TLS_MBEDTLS] = (unsigned long)tls.tls_err;
		pm_tls_close(&tls);
	}
	w[PM_ARM_TLS_ERR] = (unsigned long)err;
	w[PM_ARM_TLS_SESSION] = sess.valid ? sess.len : 0;
	for (i = 0; i < PM_ARM_TLS_WORDS; i ++) {
		wr32(res + 4 * i, w[i]);
	}
	return (unsigned long)err;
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

static unsigned long
big(void)
{
#ifdef PM_ARM_BIG
	unsigned long i, sum;

	if (pm_arm_big_at[0][0] != PM_ARM_BIG_BYTE(0UL)
		|| pm_arm_big_at[1][0] != PM_ARM_BIG_BYTE(40000UL)
		|| pm_arm_big_at[2][0] != PM_ARM_BIG_BYTE(PM_ARM_BIG_LEN - 1)) {
		return PM_ARM_BAD;
	}
	sum = 0;
	for (i = 0; i < PM_ARM_BIG_LEN; i ++) {
		sum += pm_arm_big[i];
	}
	return sum;
#else
	return 0;
#endif
}

typedef struct {
	unsigned long op;
	unsigned long a[PM_ARM_ARGS];
} req;

static unsigned long
run(void *v)
{
	req *q = (req *)v;
	unsigned long *a = q->a, r, n;

	switch (q->op) {
	case PM_ARM_OP_HELLO:
		r = hello();
		break;
	case PM_ARM_OP_PBKDF2:
		r = (unsigned long)pm_pbkdf2_sha256((const void *)a[0], a[1],
			(const void *)a[2], a[3], a[4], (unsigned char *)a[5], a[6]);
		break;
	case PM_ARM_OP_CHACHA:
		for (n = 0; n < a[6]; n ++) {
			pm_chacha20_xor((const unsigned char *)a[0], (pm_u32)a[1],
				(const unsigned char *)a[2], (const unsigned char *)a[3],
				(unsigned char *)a[4], a[5]);
		}
		r = 0;
		break;
	case PM_ARM_OP_BIG:
		r = big();
		break;
	case PM_ARM_OP_TLS:
		r = tls_test((const char *)a[0], a[1], (char *)a[2], a[3],
			(unsigned char *)a[4], a[5]);
		break;
	case PM_ARM_OP_STACK:
		r = stack_used();
		break;
	default:
		r = PM_ARM_BAD;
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
	req q;
	unsigned long r;
	unsigned int i;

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
	r = pm_arm_on_stack(run, &q, stack + STACK_LEN / 4);
	pm_prog_fn = 0;
	return r;
}
