/*
 * The ARM blob's entry, called from palm/armlet.c through PceNativeCall
 * on Palm OS 5. Built with arm-palmos-gcc -fno-pic and loaded by
 * armlet.c, which copies the image into one heap chunk and adds its
 * address to every absolute word, so globals and pointers work as usual.
 * The entry has to be the first thing in the image (arm/blob.ld).
 * r9 is left alone (-ffixed-r9), as Palm OS keeps its own value there.
 */
#include <string.h>
#include "pm_crypto.h"
#include "pm_lock.h"
#include "pm_prog.h"
#include "pm_arm.h"

typedef unsigned long call68k_fn(const void *emul, unsigned long fn,
	const void *args, unsigned long size);

/* Set for the length of one call. */
static const void *emul;
static call68k_fn *call68k;
static unsigned long prog68k;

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

unsigned long pm_arm_entry(const void *e, void *ud, call68k_fn *cb)
	__attribute__((section(".text.entry")));

unsigned long
pm_arm_entry(const void *e, void *ud, call68k_fn *cb)
{
	const unsigned char *c = (const unsigned char *)ud;
	unsigned long a[PM_ARM_ARGS], r, n;
	unsigned int i;

	emul = e;
	call68k = cb;
	prog68k = rd32(c + 4 + 4 * PM_ARM_ARGS);
	pm_prog_fn = prog68k != 0 ? prog_68k : 0;
	for (i = 0; i < PM_ARM_ARGS; i ++) {
		a[i] = rd32(c + 4 + 4 * i);
	}
	calls ++;
	switch (rd32(c)) {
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
	default:
		r = PM_ARM_BAD;
		break;
	}
	pm_prog_fn = 0;
	return r;
}
