/*
 * TLS client on mbedTLS over the pm_plat socket calls.
 * TLS 1.3, then TLS 1.2. Suites: ChaCha20-Poly1305, then AES-128-GCM
 * (ECDHE_ECDSA and ECDHE_RSA in TLS 1.2). Groups: X25519, then P-256.
 *
 * mbedTLS allocates from the buffer given to pm_tls_init, as a pool for
 * its buffer allocator. The allocator and mbedTLS's PSA state are
 * global, so only one pm_tls can be open at a time.
 */
#ifndef PM_TLS_H
#define PM_TLS_H

#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "pm_err.h"
#include "pm_rand.h"

/*
 * Pool size. It holds the 16 KB input buffer and 4 KB output buffer,
 * the parsed roots and server chain, and the handshake's big numbers.
 * Gmail's handshakes peak at about 36 KB on the host (64-bit); see the
 * PLAN notes for 7a.
 */
#ifndef PM_TLS_BUFSIZE
#define PM_TLS_BUFSIZE  49152UL
#endif

/* Seconds since 1970 when this was built; set by the Makefile. */
#ifndef PM_BUILD_TIME
#define PM_BUILD_TIME  1796083200UL  /* 2026-12-01 */
#endif

#define PM_TLS_HOST_MAX     64
#define PM_TLS_SESSION_MAX  2048   /* a saved session: Gmail 301 (TLS 1.3), 1235 (TLS 1.2) */
#define PM_TLS_OUT_MAX      512    /* bytes queued before a record goes */

/* The last session with a host, saved by mbedTLS, offered on reconnect. */
typedef struct {
	unsigned char data[PM_TLS_SESSION_MAX];
	unsigned long len;
	char host[PM_TLS_HOST_MAX];
	int valid;
} pm_tls_session;

/* What the receive side picks out of the server's plain handshake. */
typedef struct {
	unsigned char hdr[5];
	unsigned hdr_got;
	unsigned long rec_left;
	unsigned char mhdr[4];
	unsigned mhdr_got;
	unsigned long msg_left;
	unsigned char cap[160];
	unsigned cap_len;
	int done;
} pm_tls_sniff;

typedef struct pm_tls {
	mbedtls_ssl_context ssl;
	mbedtls_ssl_config conf;
	mbedtls_x509_crt ca;
	unsigned char *buf;         /* mbedTLS's memory pool */
	unsigned long buf_len;
	pm_tls_session *sess;       /* updated when a ticket arrives */
	pm_tls_sniff sniff;
	unsigned char out[PM_TLS_OUT_MAX];
	unsigned long out_len;
	long sock;
	unsigned long timeout_ms;
	int net_err;            /* last error from pm_plat, if any */
	int err;                /* sticky PM_ERR_* once failed */
	int tls_err;            /* last mbedTLS error, for logs */
	unsigned long vflags;   /* certificate check flags from mbedTLS */
	int live;               /* mbedTLS state set up in the pool */
	int open;
	int offered;            /* a saved session was offered */
	int certs_seen;         /* the server sent a chain (no resumption) */
	int resumed;            /* 1 if the last handshake resumed a session */
	int group;              /* key exchange group, IANA number */
	int tickets;            /* tickets received on this connection */
	int tls12_only;         /* test switch: offer TLS 1.2 only */
	unsigned long connect_ms;
	unsigned long handshake_ms;
	unsigned long heap_peak;   /* pool use, with PM_TLS_MEMSTATS only */
} pm_tls;

/* Set up a context with its pool (PM_TLS_BUFSIZE bytes). */
void pm_tls_init(pm_tls *t, unsigned char *buf, unsigned long buf_len);

/*
 * Connect and run the handshake. sess may be NULL; if it holds a
 * session for the same host, it's offered for reuse, and it's updated
 * when the server sends a ticket (in TLS 1.3 that's after the
 * handshake, so on the first read). A session for another host is
 * dropped. If the handshake fails with a session offered, the session
 * is dropped and, unless the network or certificate failed, the
 * connect is tried once more without it.
 */
int pm_tls_open(pm_tls *t, pm_rand *r, const char *host,
	unsigned short port, pm_tls_session *sess, unsigned long timeout_ms);

/* Read up to len bytes. Returns bytes read (> 0) or an error. */
long pm_tls_read(pm_tls *t, void *buf, unsigned long len);

/* Queue len bytes for sending. Returns PM_OK or an error. */
int pm_tls_write(pm_tls *t, const void *buf, unsigned long len);

/* Send everything queued. */
int pm_tls_flush(pm_tls *t);

/* Send close_notify, close the socket and free mbedTLS's state. */
void pm_tls_close(pm_tls *t);

/* Negotiated version, suite and group, as numbers and short names. */
const char *pm_tls_version(pm_tls *t);
unsigned pm_tls_suite(pm_tls *t);
int pm_tls_curve(pm_tls *t);
const char *pm_tls_suite_name(unsigned suite);
const char *pm_tls_curve_name(int curve);

/*
 * Turn an mbedTLS error, its certificate flags and the last platform
 * error into a PM_ERR_* code. now is the clock in seconds since 1970,
 * used to tell a wrong clock from a bad certificate.
 */
int pm_tls_map_error(int tls_err, unsigned long vflags, int net_err,
	unsigned long now);

/* The trust anchors parsed into chain; for the tests. PM_OK or an error. */
int pm_tls_load_anchors(mbedtls_x509_crt *chain);

#endif
