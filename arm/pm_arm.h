/*
 * The call from the 68k side (palm/armlet.c) into the ARM blob
 * (arm/pm_arm.c) through PceNativeCall. The 68k side fills a pm_arm_call
 * in its own byte order (big-endian) and the ARM side reads it a byte at
 * a time, as the 68k only aligns it to 2 bytes. Pointers are passed as
 * they are: PACE's 68k addresses are the ARM's.
 */
#ifndef PM_ARM_H
#define PM_ARM_H

#define PM_ARM_ARGS 7

typedef struct pm_arm_call {
	unsigned long op;
	unsigned long a[PM_ARM_ARGS];
	/* 68k int fn(int what, unsigned long n, unsigned long total) for pm_prog, or 0. */
	unsigned long prog;
} pm_arm_call;

/* Ops and their arguments. */
#define PM_ARM_OP_HELLO   1  /* -> PM_ARM_HELLO + the number of calls so far, globals checked */
#define PM_ARM_OP_PBKDF2  2  /* pass, passlen, salt, saltlen, iter, out, outlen -> pm_pbkdf2_sha256's result */
#define PM_ARM_OP_CHACHA  3  /* key, counter, nonce, in, out, len, times -> 0; pm_chacha20_xor times over */
#define PM_ARM_OP_BIG     4  /* -> the sum of the filler table, or 0 without one */

#define PM_ARM_HELLO      0x41524d00UL  /* "ARM\0", the call count in the low byte */
#define PM_ARM_BAD        0xffffffffUL  /* an op the blob doesn't know, or globals not right */

/* The blob's resources, made by tools/armblob.py. */
#define PM_ARM_HDR_TYPE   'armh'   /* id 0: the header below, big-endian */
#define PM_ARM_CODE_TYPE  'armc'   /* ids 1 to chunks: the image */
#define PM_ARM_REL_TYPE   'armr'   /* ids 1 to relchunks: offsets of words to add the base to */
#define PM_ARM_MAGIC      0x706d4131UL  /* "pmA1" */

/* Filler for the over-64 KB test build: byte i of the table is PM_ARM_BIG_BYTE(i). */
#define PM_ARM_BIG_LEN    80000UL
#define PM_ARM_BIG_BYTE(i) ((unsigned char)(((i) * 7 + ((i) >> 8)) & 0xff))

#endif
