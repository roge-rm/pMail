/*
 * Small crypto for the TLS 1.3 PSK link to Pollen, written in C89 for
 * gcc 2.95 on the Palm (no 64-bit types, no malloc, 16x16 multiplies).
 * int is 32 bits on every build, so pm_u32 is unsigned int.
 * Lengths are unsigned long. Errors are PM_ERR_* codes.
 */
#ifndef PM_CRYPTO_H
#define PM_CRYPTO_H

#include "pm_err.h"

typedef unsigned int pm_u32;

/* Overwrite a buffer in a way the compiler won't drop. */
void pm_wipe(void *p, unsigned long len);

/* 1 if the n bytes are equal, 0 if not; takes the same time either way. */
int pm_ct_equal(const void *a, const void *b, unsigned long n);

/* SHA-256 */
#define PM_SHA256_LEN  32

typedef struct pm_sha256 {
	pm_u32 h[8];
	pm_u32 total;               /* bytes so far, mod 2^32 */
	unsigned char buf[64];
	unsigned int used;
} pm_sha256;

void pm_sha256_init(pm_sha256 *c);
void pm_sha256_update(pm_sha256 *c, const void *data, unsigned long len);
void pm_sha256_final(pm_sha256 *c, unsigned char out[32]);
void pm_sha256_hash(const void *data, unsigned long len, unsigned char out[32]);

/* One compression of a 64-byte block into the 8-word state (for PBKDF2). */
void pm_sha256_block(pm_u32 st[8], const unsigned char block[64]);

/* HMAC-SHA256 */
typedef struct pm_hmac {
	pm_sha256 sha;
	unsigned char opad[64];
} pm_hmac;

void pm_hmac_init(pm_hmac *c, const void *key, unsigned long keylen);
void pm_hmac_update(pm_hmac *c, const void *data, unsigned long len);
void pm_hmac_final(pm_hmac *c, unsigned char out[32]);
void pm_hmac_sha256(const void *key, unsigned long keylen, const void *data,
	unsigned long len, unsigned char out[32]);

/* HKDF (RFC 5869) */
void pm_hkdf_extract(const void *salt, unsigned long saltlen,
	const void *ikm, unsigned long ikmlen, unsigned char prk[32]);
/* outlen at most 255 * 32, else PM_ERR_PARAM. */
int pm_hkdf_expand(const unsigned char *prk, unsigned long prklen,
	const void *info, unsigned long infolen, unsigned char *out,
	unsigned long outlen);

/*
 * TLS 1.3 HKDF-Expand-Label (RFC 8446 7.1): label is without the
 * "tls13 " prefix, at most 32 characters; context at most 64 bytes.
 */
int pm_hkdf_expand_label(const unsigned char secret[32], const char *label,
	const unsigned char *context, unsigned long ctxlen, unsigned char *out,
	unsigned long outlen);

/* Derive-Secret: expand-label with the transcript hash as context, 32 bytes out. */
int pm_derive_secret(const unsigned char secret[32], const char *label,
	const unsigned char hash[32], unsigned char out[32]);

/* ChaCha20 (RFC 8439). data and out may be the same buffer. */
void pm_chacha20_block(const unsigned char key[32], pm_u32 counter,
	const unsigned char nonce[12], unsigned char out[64]);
void pm_chacha20_xor(const unsigned char key[32], pm_u32 counter,
	const unsigned char nonce[12], const unsigned char *data,
	unsigned char *out, unsigned long len);

/* Poly1305 (RFC 8439), in pieces. */
/*
 * s holds 5 r1 .. 5 r9 then r0 .. r9, 13-bit limbs of r, so column i of
 * the product reads s[9 + i] down to s[i]. h is ten 13-bit limbs (a limb
 * may be a bit over after a block).
 */
typedef struct pm_poly1305 {
	unsigned short s[19];
	unsigned short h[10];
	pm_u32 pad[8];
	unsigned char buf[16];
	unsigned int used;
} pm_poly1305;

void pm_poly1305_init(pm_poly1305 *c, const unsigned char key[32]);
void pm_poly1305_update(pm_poly1305 *c, const void *data, unsigned long len);
void pm_poly1305_final(pm_poly1305 *c, unsigned char tag[16]);

/*
 * ChaCha20-Poly1305 AEAD (RFC 8439), in place. Seal encrypts data and
 * writes the tag; open checks the tag first and only then decrypts,
 * returning PM_OK or PM_ERR_TLS (data is left as it was).
 */
void pm_aead_seal(const unsigned char key[32], const unsigned char nonce[12],
	const unsigned char *aad, unsigned long aadlen, unsigned char *data,
	unsigned long len, unsigned char tag[16]);
int pm_aead_open(const unsigned char key[32], const unsigned char nonce[12],
	const unsigned char *aad, unsigned long aadlen, unsigned char *data,
	unsigned long len, const unsigned char tag[16]);

/*
 * X25519 (RFC 7748), constant time. Fills out with scalar * point.
 * Returns PM_OK, or PM_ERR_TLS if the result is all zero (a point of
 * small order), which TLS must refuse. PM_ERR_CANCEL (out all zero) if
 * pm_prog asked to stop.
 */
int pm_x25519(unsigned char out[32], const unsigned char scalar[32],
	const unsigned char point[32]);
/* The public key for a scalar: X25519 with the base point 9. */
int pm_x25519_base(unsigned char out[32], const unsigned char scalar[32]);

/*
 * Decode a pairing key: 26 base32 characters (RFC 4648 alphabet, no
 * padding) to 16 bytes. Case, spaces and '-' are ignored. PM_ERR_PARAM
 * if the length is wrong, another character is there, or the last 2
 * bits aren't zero.
 */
int pm_b32_key(const char *text, unsigned long len, unsigned char out[16]);

#endif
