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
#define PM_ARM_OP_STACK   6  /* -> the most of the blob's own stack any call has used, in bytes */

/*
 * The engine (core/pm_eng.h), called by palm/px.c. Numbers go as they
 * are, structs through pm_wire in a 68k buffer (buffer, length). A
 * value the blob writes back through a pointer is 4 bytes big-endian.
 */
#define PM_ARM_OP_ENG_VIEW        16  /* buf, max -> bytes of pm_eng_v written, 0 if it didn't fit */
#define PM_ARM_OP_ENG_START       17  /* text, idle_ms */
#define PM_ARM_OP_ENG_STOP        18  /* logout, timeout_ms */
#define PM_ARM_OP_ENG_ACCOUNT     19  /* acct buf, len */
#define PM_ARM_OP_ENG_SECRETS     20  /* acct buf or 0, len */
#define PM_ARM_OP_ENG_CLOSE       21  /* logout, timeout_ms */
#define PM_ARM_OP_ENG_CACHE_CLOSE 22
#define PM_ARM_OP_ENG_READY       23
#define PM_ARM_OP_ENG_SYNC        24
#define PM_ARM_OP_ENG_HDR         25  /* i, buf, max: the header through pm_wire */
#define PM_ARM_OP_ENG_HAS_BODY    26  /* uid */
#define PM_ARM_OP_ENG_OPEN        27  /* i */
#define PM_ARM_OP_ENG_FETCH       28
#define PM_ARM_OP_ENG_REST        29
#define PM_ARM_OP_ENG_CHANGE      30  /* op, uid */
#define PM_ARM_OP_ENG_QUEUE_NOW   31  /* uid */
#define PM_ARM_OP_ENG_LABELS      32
#define PM_ARM_OP_ENG_FOLDER      33  /* name */
#define PM_ARM_OP_ENG_ENV         34
#define PM_ARM_OP_ENG_REPLY       35  /* kind, out, body, max */
#define PM_ARM_OP_ENG_SQUEEZE     36  /* need */
#define PM_ARM_OP_ENG_SEND        37  /* to, cc, subj, body, irt, refs, tz */
#define PM_ARM_OP_ENG_TEST        38  /* acct buf, len, server, max */
#define PM_ARM_OP_ENG_CACHE_OP    39  /* name, op, budget, cap, &used, &budget */
#define PM_ARM_OP_ENG_CONVERT     40  /* cache, labels, budget, cap, buf, folders */
#define PM_ARM_OP_ENG_RAND        41
#define PM_ARM_OP_ENG_UNLOCK      42  /* rec, pass, len, key */
#define PM_ARM_OP_ENG_CREATE      43  /* rec, iter, pass, len, key */
#define PM_ARM_OP_ENG_SEAL        44  /* key, kind, id, plain, len, out */
#define PM_ARM_OP_ENG_UNSEAL      45  /* key, kind, id, in, inlen, out, &outlen */
#define PM_ARM_OP_ENG_MAC         46  /* key, data, len, mac */
#define PM_ARM_OP_ENG_MAC_OK      47  /* key, data, len, mac */
#define PM_ARM_OP_ENG_STORES      48  /* secret, cache, open0, open1, strict */
#define PM_ARM_OP_ENG_RESEAL      49  /* id, key, store, from */
#define PM_ARM_OP_ENG_QUIT        50
#define PM_ARM_OP_ENG_PAIR_WIPE   51  /* store */
#define PM_ARM_OP_ENG_LABEL       52  /* uid, label */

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
#define PM_ARM_CB_LOG         20  /* show, line: pm_eng_log */
#define PM_ARM_CB_STAGE       21  /* text: pm_eng_stage */
#define PM_ARM_CB_ALIVE       22  /* sending, bytes: pm_eng_alive */
#define PM_ARM_CB_NET_OPEN    23  /* pm_eng_net_open */
#define PM_ARM_CB_DHE         24  /* t: pm_eng_dhe */
#define PM_ARM_CB_ARGS        6

#define PM_ARM_HELLO      0x41524d00UL  /* "ARM\0", the call count in the low byte */
#define PM_ARM_BAD        0xffffffffUL  /* an op the blob doesn't know, or globals not right */

/* The blob's resources, made by tools/armblob.py. */
#define PM_ARM_HDR_TYPE   'armh'   /* id 0: the header below, big-endian */
#define PM_ARM_CODE_TYPE  'armc'   /* ids 1 to chunks: the image */
#define PM_ARM_REL_TYPE   'armr'   /* ids 1 to relchunks: offsets of words to add the base to */
#define PM_ARM_MAGIC      0x706d4131UL  /* "pmA1" */
#define PM_ARM_FLUSH_TYPE 'armf'   /* id 0: arm/cacheflush.s, run before the image's first call */

#endif
