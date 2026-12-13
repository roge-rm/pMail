/*
 * mbedTLS build options for host/pskserver, the stand-in for Pollen's
 * port 4444 (MBEDTLS_CONFIG_FILE). A TLS 1.3 server only, external PSK
 * with psk_ke and psk_dhe_ke, X25519, ChaCha20-Poly1305 and session
 * tickets, as Pollen's mbedTLS is set up. Built into its own library
 * under build/host/pskmb, apart from pMail's own client config.
 */
#ifndef PSKSERVER_CONFIG_H
#define PSKSERVER_CONFIG_H

/* Platform: libc calloc, time and clock; random numbers from pskserver.c */
#define MBEDTLS_PLATFORM_C
#define MBEDTLS_HAVE_TIME
#define MBEDTLS_HAVE_TIME_DATE
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_PSA_CRYPTO_EXTERNAL_RNG

/* X25519 */
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_ECP_C
#define MBEDTLS_ECP_DP_CURVE25519_ENABLED
#define MBEDTLS_ECDH_C

/* Hashes and ciphers */
#define MBEDTLS_MD_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_CIPHER_C
#define MBEDTLS_HKDF_C
#define MBEDTLS_CHACHA20_C
#define MBEDTLS_POLY1305_C
#define MBEDTLS_CHACHAPOLY_C

#define MBEDTLS_PSA_CRYPTO_C
#define MBEDTLS_PSA_KEY_SLOT_COUNT           32

/* TLS 1.3 server with PSK and tickets */
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_SSL_SRV_C
#define MBEDTLS_SSL_PROTO_TLS1_3
#define MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_PSK_ENABLED
#define MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_PSK_EPHEMERAL_ENABLED
#define MBEDTLS_SSL_TLS1_3_COMPATIBILITY_MODE
#define MBEDTLS_SSL_SESSION_TICKETS
#define MBEDTLS_SSL_TICKET_C
#define MBEDTLS_SSL_KEEP_PEER_CERTIFICATE   /* TLS 1.3 needs it */

/* pskserver --debug */
#define MBEDTLS_DEBUG_C

#define MBEDTLS_SSL_CIPHERSUITES MBEDTLS_TLS1_3_CHACHA20_POLY1305_SHA256

#endif
