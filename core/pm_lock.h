/*
 * App lock: a passphrase becomes a key with PBKDF2-HMAC-SHA256, and the
 * key seals small secrets (passwords, pairing keys, tickets) with
 * ChaCha20-Poly1305. The lock record holds what is needed to check a
 * passphrase without trying a login. Errors are PM_ERR_* codes.
 */
#ifndef PM_LOCK_H
#define PM_LOCK_H

#include "pm_crypto.h"
#include "pm_rand.h"

#define PM_LOCK_VERSION   1
#define PM_LOCK_SALT_LEN  16
#define PM_LOCK_CHECK_LEN 16
#define PM_LOCK_REC_LEN   37      /* version 1, salt 16, count 4, check 16 */
#define PM_LOCK_ITER_MAX  2000000UL

/* PBKDF2 iterations for a new lock: about 3.1 ms each on the Dana, so 1.5 s. A lock keeps its own count. */
#define PM_LOCK_ITER      480UL

/* A sealed secret is nonce 12 + the secret + tag 16. */
#define PM_LOCK_OVERHEAD  28
#define PM_LOCK_MAX_PLAIN 1200    /* a ticket store's two slots fit */

/* Kinds of sealed secret, for the associated data. */
#define PM_LOCK_KIND_ACCOUNT 1    /* password and pairing key, id the address hash */
#define PM_LOCK_KIND_TICKETS 2    /* a ticket store, id from its check value */
#define PM_LOCK_KIND_KEY     3    /* the old key while a change finishes, id 0 */
#define PM_LOCK_KIND_META    4    /* the cache's meta record, id 0 */
#define PM_LOCK_KIND_HDR     5    /* a cached header, id its record number */
#define PM_LOCK_KIND_BODY    6    /* a cached body, id its record number */
#define PM_LOCK_KIND_FOLDERS 7    /* the label list store, id its record number */

typedef struct pm_lock {
	unsigned char version;
	unsigned char salt[PM_LOCK_SALT_LEN];
	pm_u32 iter;
	unsigned char check[PM_LOCK_CHECK_LEN];
} pm_lock;

/*
 * The sealing key and the record's MAC key, only in memory while
 * unlocked. Wipe it with pm_lock_key_wipe. A key opened from a sealed
 * copy (the old key while a change finishes) has only key, mac is zero.
 */
typedef struct pm_lock_key {
	unsigned char key[32];
	unsigned char mac[32];
} pm_lock_key;

/* The record's settings MAC, see pm_lock_mac. */
#define PM_LOCK_MAC_LEN   16

/*
 * PBKDF2-HMAC-SHA256 (RFC 8018), any output length. Each iteration is two
 * compressions. Calls pm_prog(PM_PROG_COUNT, done, iter) now and then;
 * PM_ERR_CANCEL if it asks to stop (out is wiped).
 */
int pm_pbkdf2_sha256(const void *pass, unsigned long passlen,
	const void *salt, unsigned long saltlen, unsigned long iter,
	unsigned char *out, unsigned long outlen);

/*
 * Make a lock record for a passphrase: a random salt from rnd, iter
 * iterations. Fills rec and the sealing key. PM_ERR_PARAM for a bad count
 * or an empty passphrase, PM_ERR_RANDOM if rnd isn't seeded.
 */
int pm_lock_create(pm_lock *rec, pm_rand *rnd, unsigned long iter,
	const char *pass, unsigned long passlen, pm_lock_key *key);

/* The sealing key for a passphrase, or PM_ERR_PASSPHRASE if it is wrong. */
int pm_lock_unlock(const pm_lock *rec, const char *pass,
	unsigned long passlen, pm_lock_key *key);

/* The record as 37 bytes (the count big-endian), and back. */
void pm_lock_write(const pm_lock *rec, unsigned char out[PM_LOCK_REC_LEN]);
int pm_lock_read(pm_lock *rec, const unsigned char *in, unsigned long len);

void pm_lock_key_wipe(pm_lock_key *key);

/*
 * The MAC over the lock record and the settings stored with it (len
 * bytes at data): HMAC-SHA256 with key->mac, cut to PM_LOCK_MAC_LEN.
 * pm_lock_mac_ok says whether mac is right, in constant time; 0 when
 * key has no MAC key.
 */
void pm_lock_mac(const pm_lock_key *key, const unsigned char *data,
	unsigned long len, unsigned char mac[PM_LOCK_MAC_LEN]);
int pm_lock_mac_ok(const pm_lock_key *key, const unsigned char *data,
	unsigned long len, const unsigned char *mac);

/* 1 if key holds a key (not all zero, as after a wipe). */
int pm_lock_key_ok(const pm_lock_key *key);

/*
 * Seal len bytes (at most PM_LOCK_MAX_PLAIN) into out, len +
 * PM_LOCK_OVERHEAD bytes: random nonce, ciphertext, tag. kind and id
 * (say the record type and number) are authenticated but not stored; open
 * needs the same ones. PM_ERR_RANDOM if rnd isn't seeded.
 */
int pm_lock_seal(const pm_lock_key *key, unsigned char kind, pm_u32 id,
	pm_rand *rnd, const void *plain, unsigned long len, unsigned char *out);

/*
 * Open a sealed secret into out, which needs inlen - PM_LOCK_OVERHEAD
 * bytes and must not overlap in. PM_ERR_CORRUPT if anything is changed or
 * kind or id differ (out is cleared).
 */
int pm_lock_open(const pm_lock_key *key, unsigned char kind, pm_u32 id,
	const unsigned char *in, unsigned long inlen, unsigned char *out,
	unsigned long *outlen);

/*
 * Sealed records in a store (the cache, the label list): a marker byte,
 * the nonce, the ciphertext and the tag, any length. The plain text sits
 * at PM_LOCK_REC_HEAD in the same buffer, so nothing is copied.
 */
#define PM_LOCK_MARK         0xA5
#define PM_LOCK_REC_HEAD     13
#define PM_LOCK_REC_OVERHEAD 29

/*
 * The keys stores are sealed and opened with, set by the app. seal NULL
 * writes records plain; open[0] and open[1] (NULL if none) are tried in
 * turn to open one. The keys may be wiped while pointed to (locked):
 * then sealing and opening give PM_ERR_LOCKED. With strict set, a plain
 * record where a sealed one belongs is refused and reads as missing (set
 * once a store is known to be all sealed).
 */
typedef struct pm_lock_ctx {
	const pm_lock_key *seal;
	const pm_lock_key *open[2];
	pm_rand *rnd;
	int strict;
} pm_lock_ctx;

extern pm_lock_ctx pm_lock_stores;

/* 1 if the len bytes at rec start like a sealed record. */
int pm_lock_rec_sealed(const unsigned char *rec, unsigned long len);

/*
 * Seal the len plain bytes at buf + PM_LOCK_REC_HEAD in place with
 * ctx->seal; the record is buf, len + PM_LOCK_REC_OVERHEAD bytes.
 */
int pm_lock_rec_seal(const pm_lock_ctx *ctx, unsigned char kind, pm_u32 id,
	unsigned char *buf, unsigned long len);

/*
 * Open a sealed record of len bytes in place: the plain text is at
 * buf + PM_LOCK_REC_HEAD, len - PM_LOCK_REC_OVERHEAD bytes. *which (may be
 * NULL) gets the index in ctx->open of the key that opened it.
 * PM_ERR_LOCKED if no key is there to try, PM_ERR_CORRUPT if none opens it
 * (buf is left as it was).
 */
int pm_lock_rec_open(const pm_lock_ctx *ctx, unsigned char kind, pm_u32 id,
	unsigned char *buf, unsigned long len, int *which);

/*
 * Sealing a record in pieces, for one too big to have twice in memory:
 * start writes the PM_LOCK_REC_HEAD bytes that begin the record, data
 * encrypts each piece in place (any sizes, in order), end gives the tag
 * that ends it and wipes the state. The result opens with pm_lock_rec_open.
 */
typedef struct pm_lock_stream {
	unsigned char key[32];
	unsigned char nonce[12];
	unsigned char ks[64];
	pm_u32 ctr;
	unsigned int used;       /* bytes of ks used, 64 for none left */
	unsigned long len;
	pm_poly1305 mac;
} pm_lock_stream;

int pm_lock_stream_start(pm_lock_stream *s, const pm_lock_ctx *ctx,
	unsigned char kind, pm_u32 id, unsigned char head[PM_LOCK_REC_HEAD]);
void pm_lock_stream_data(pm_lock_stream *s, unsigned char *data,
	unsigned long len);
void pm_lock_stream_end(pm_lock_stream *s, unsigned char tag[16]);

#ifdef PM_CACHE_PART
/*
 * A sealed record too big to read whole: rd reads n bytes of it from off.
 * pm_lock_rec_check checks the tag of the len-byte record in pieces with
 * each open key and gives the one that opened it in *which (same errors as
 * pm_lock_rec_open). pm_lock_rec_xor then decrypts n bytes of its plain
 * text from offset off (a multiple of 64) in place, with key which.
 */
typedef int (*pm_lock_reader)(void *arg, unsigned long off, unsigned char *b,
	unsigned long n);

int pm_lock_rec_check(const pm_lock_ctx *ctx, unsigned char kind, pm_u32 id,
	pm_lock_reader rd, void *arg, unsigned long len, int *which);
void pm_lock_rec_xor(const pm_lock_ctx *ctx, int which,
	const unsigned char nonce[12], unsigned long off, unsigned char *data,
	unsigned long n);
#endif

#endif
