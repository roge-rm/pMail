/*
 * mbedTLS build options for pMail (MBEDTLS_CONFIG_FILE). A TLS client
 * only: TLS 1.3 with session tickets, TLS 1.2 as fallback, X25519 then
 * P-256, ChaCha20-Poly1305 then AES-128-GCM, and the X.509 checks
 * Gmail's chains need (ECDSA P-256 and P-384, RSA PKCS#1 v1.5 and PSS).
 *
 * No files, sockets, threads or libc clock: time comes from pm_plat
 * and memory from a pool pm_tls hands to the buffer allocator.
 */
#ifndef PM_MBEDTLS_CONFIG_H
#define PM_MBEDTLS_CONFIG_H

/* Platform */
#define MBEDTLS_PLATFORM_C
#define MBEDTLS_PLATFORM_MEMORY
#define MBEDTLS_PLATFORM_NO_STD_FUNCTIONS
#define MBEDTLS_MEMORY_BUFFER_ALLOC_C
#define MBEDTLS_HAVE_TIME
#define MBEDTLS_HAVE_TIME_DATE
#define MBEDTLS_PLATFORM_TIME_TYPE_MACRO     long
#define MBEDTLS_PLATFORM_TIME_MACRO          pm_mbedtls_time
#define MBEDTLS_PLATFORM_MS_TIME_ALT
#define MBEDTLS_PLATFORM_GMTIME_R_ALT
#define MBEDTLS_PLATFORM_SNPRINTF_MACRO      pm_mbedtls_snprintf
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_PSA_CRYPTO_EXTERNAL_RNG

/* Before the pool is set up nothing should allocate. */
#define MBEDTLS_PLATFORM_STD_CALLOC          pm_mbedtls_no_calloc
#define MBEDTLS_PLATFORM_STD_FREE            pm_mbedtls_no_free

/* Big numbers and elliptic curves */
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_MPI_MAX_SIZE                 512  /* RSA-4096 roots */
#define MBEDTLS_MPI_WINDOW_SIZE              2
#define MBEDTLS_ECP_C
#define MBEDTLS_ECP_WINDOW_SIZE              2
#define MBEDTLS_ECP_FIXED_POINT_OPTIM        0
#define MBEDTLS_ECP_NIST_OPTIM
#define MBEDTLS_ECP_DP_CURVE25519_ENABLED
#define MBEDTLS_ECP_DP_SECP256R1_ENABLED
#define MBEDTLS_ECP_DP_SECP384R1_ENABLED
#define MBEDTLS_ECDH_C
#define MBEDTLS_ECDSA_C
#define MBEDTLS_RSA_C
/*
 * The ARM blob: libgcc's 64-bit divide is built with PIC (a GOT), so bignum does without it.
 * CE: SHCL's 64-bit divide is a slow helper call (ce/rt.c).
 */
#if defined(PM_ARM_BLOB) || defined(PM_CE)
#define MBEDTLS_NO_UDBL_DIVISION
#endif
#define MBEDTLS_PKCS1_V15
#define MBEDTLS_PKCS1_V21

/* Hashes, ciphers and the DRBG for pm_rand */
#define MBEDTLS_MD_C
/*
 * SHA-1 only so GlobalSign's root (self-signed with it) parses. The
 * default X.509 profile still refuses SHA-1 signatures in a chain.
 */
#define MBEDTLS_SHA1_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_SHA384_C
#define MBEDTLS_SHA512_C
#define MBEDTLS_SHA256_SMALLER
#define MBEDTLS_SHA512_SMALLER
#define MBEDTLS_CIPHER_C
#define MBEDTLS_AES_C
#define MBEDTLS_AES_ROM_TABLES
#define MBEDTLS_AES_FEWER_TABLES
#define MBEDTLS_BLOCK_CIPHER_NO_DECRYPT
#define MBEDTLS_GCM_C
#define MBEDTLS_HKDF_C   /* TLS 1.3 asks for it; PSA has its own HKDF */
#define MBEDTLS_CHACHA20_C
#define MBEDTLS_POLY1305_C
#define MBEDTLS_CHACHAPOLY_C
#define MBEDTLS_CTR_DRBG_C

/* PSA crypto, which TLS 1.3 runs on */
#define MBEDTLS_PSA_CRYPTO_C
#define MBEDTLS_PSA_KEY_SLOT_COUNT           8

/* Certificates */
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C
#define MBEDTLS_OID_C
#define MBEDTLS_PK_C
#define MBEDTLS_PK_PARSE_C
#define MBEDTLS_X509_USE_C
#define MBEDTLS_X509_CRT_PARSE_C
#define MBEDTLS_X509_RSASSA_PSS_SUPPORT
#define MBEDTLS_X509_REMOVE_INFO
#define MBEDTLS_X509_MAX_INTERMEDIATE_CA     4

/* TLS */
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_SSL_PROTO_TLS1_3
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED
#define MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_EPHEMERAL_ENABLED
#define MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_PSK_EPHEMERAL_ENABLED
#define MBEDTLS_SSL_TLS1_3_COMPATIBILITY_MODE
#define MBEDTLS_SSL_SESSION_TICKETS
#define MBEDTLS_SSL_SERVER_NAME_INDICATION
#define MBEDTLS_SSL_EXTENDED_MASTER_SECRET
#define MBEDTLS_SSL_KEEP_PEER_CERTIFICATE   /* TLS 1.3 needs it */
#define MBEDTLS_SSL_TLS1_3_DEFAULT_NEW_SESSION_TICKETS 1

/*
 * Records come in at up to 16 KB, so the input buffer can't be smaller.
 * pMail writes short commands and 512-byte SMTP chunks.
 */
#define MBEDTLS_SSL_IN_CONTENT_LEN           16384
#define MBEDTLS_SSL_OUT_CONTENT_LEN          4096

#define MBEDTLS_SSL_CIPHERSUITES \
	MBEDTLS_TLS1_3_CHACHA20_POLY1305_SHA256, \
	MBEDTLS_TLS1_3_AES_128_GCM_SHA256, \
	MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, \
	MBEDTLS_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256, \
	MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, \
	MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256

/* Pool statistics for the host's tlsprobe. */
#ifdef PM_TLS_MEMSTATS
#define MBEDTLS_MEMORY_DEBUG
#include <stdio.h>  /* it reports misuse on stderr */
#endif

/* The calls named above, in core/pm_tls.c. */
#ifndef PM_MBEDTLS_NO_PROTOS
#include <stddef.h>
long pm_mbedtls_time(long *t);
void *pm_mbedtls_no_calloc(size_t n, size_t size);
void pm_mbedtls_no_free(void *p);
int pm_mbedtls_snprintf(char *s, size_t n, const char *fmt, ...);
#endif

#endif
