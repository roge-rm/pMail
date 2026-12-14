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
	/* 68k unsigned long fn(unsigned long cb, a1 to a6) for the PM_ARM_CB_* calls below. */
	unsigned long plat;
} pm_arm_call;

/* Ops and their arguments. */
#define PM_ARM_OP_HELLO   1  /* -> PM_ARM_HELLO + the number of calls so far, globals checked */
#define PM_ARM_OP_PBKDF2  2  /* pass, passlen, salt, saltlen, iter, out, outlen -> pm_pbkdf2_sha256's result */
#define PM_ARM_OP_CHACHA  3  /* key, counter, nonce, in, out, len, times -> 0; pm_chacha20_xor times over */
#define PM_ARM_OP_BIG     4  /* -> the sum of the filler table, or 0 without one */
#define PM_ARM_OP_TLS     5  /* host, port, out, outlen, res, flags -> PM_OK or an error; see below */
#define PM_ARM_OP_STACK   6  /* -> the most of the blob's own stack any call has used, in bytes */

/*
 * PM_ARM_OP_TLS, a test: TLS to host:port, read one line (the IMAP
 * greeting), LOGOUT and close. out gets "version suite group" and the
 * line after a newline, NUL-terminated. res gets PM_ARM_TLS_WORDS
 * big-endian words. The session is kept in the blob and offered the
 * next time unless flags has PM_ARM_TLS_NEW.
 */
#define PM_ARM_TLS_NEW    1
#define PM_ARM_TLS_ERR       0   /* PM_ERR_* (as unsigned) */
#define PM_ARM_TLS_CONNECT   1   /* ms, TCP connect */
#define PM_ARM_TLS_HANDSHAKE 2   /* ms */
#define PM_ARM_TLS_TOTAL     3   /* ms, from before the connect to the line read */
#define PM_ARM_TLS_RESUMED   4
#define PM_ARM_TLS_TICKETS   5
#define PM_ARM_TLS_SESSION   6   /* saved session bytes, 0 if none */
#define PM_ARM_TLS_MBEDTLS   7   /* last mbedTLS error, negative */
#define PM_ARM_TLS_VFLAGS    8   /* certificate check flags */
#define PM_ARM_TLS_RAND      9   /* ms for pm_rand_init, 0 if it was ready */
#define PM_ARM_TLS_WORDS     10

/*
 * Calls from the ARM blob to the 68k side (arm/plat_arm.c to
 * palm/armlet.c), each with 6 arguments after the number. Pointers are
 * the ARM's own memory, read and written as bytes; a 32-bit value the
 * 68k side writes back is big-endian.
 */
#define PM_ARM_CB_CONNECT     1   /* host, port, timeout */
#define PM_ARM_CB_SEND        2   /* sock, buf, len, timeout */
#define PM_ARM_CB_RECV        3   /* sock, buf, len, timeout */
#define PM_ARM_CB_CLOSE       4   /* sock */
#define PM_ARM_CB_TIME        5
#define PM_ARM_CB_MSEC        6
#define PM_ARM_CB_LINK_UP     7
#define PM_ARM_CB_ENTROPY     8   /* buf, len */
#define PM_ARM_CB_SEED_LOAD   9   /* buf, len */
#define PM_ARM_CB_SEED_SAVE   10  /* buf, len */
#define PM_ARM_CB_STORE_OPEN  11  /* name */
#define PM_ARM_CB_STORE_CLOSE 12  /* h */
#define PM_ARM_CB_STORE_COUNT 13  /* h */
#define PM_ARM_CB_STORE_GET   14  /* h, idx, buf, max, the length's 4 bytes */
#define PM_ARM_CB_STORE_PUT   15  /* h, idx, a, alen, b, blen */
#define PM_ARM_CB_STORE_WRITE 16  /* h, idx, off, data, len */
#define PM_ARM_CB_STORE_CUT   17  /* h, n */
#define PM_ARM_CB_ALLOC_FAILS 18
#define PM_ARM_CB_FATAL       19  /* message; doesn't come back */
#define PM_ARM_CB_ARGS        6

#define PM_ARM_HELLO      0x41524d00UL  /* "ARM\0", the call count in the low byte */
#define PM_ARM_BAD        0xffffffffUL  /* an op the blob doesn't know, or globals not right */

/* The blob's resources, made by tools/armblob.py. */
#define PM_ARM_HDR_TYPE   'armh'   /* id 0: the header below, big-endian */
#define PM_ARM_CODE_TYPE  'armc'   /* ids 1 to chunks: the image */
#define PM_ARM_REL_TYPE   'armr'   /* ids 1 to relchunks: offsets of words to add the base to */
#define PM_ARM_MAGIC      0x706d4131UL  /* "pmA1" */
#define PM_ARM_FLUSH_TYPE 'armf'   /* id 0: arm/cacheflush.s, run before the image's first call */

/* Filler for the over-64 KB test build: byte i of the table is PM_ARM_BIG_BYTE(i). */
#define PM_ARM_BIG_LEN    80000UL
#define PM_ARM_BIG_BYTE(i) ((unsigned char)(((i) * 7 + ((i) >> 8)) & 0xff))

#endif
