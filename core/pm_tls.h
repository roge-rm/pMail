/*
 * TLS 1.2 client on BearSSL over the pm_plat socket calls.
 * Suites: ECDHE_ECDSA/RSA with ChaCha20-Poly1305, then AES-128-GCM.
 * Curves: X25519, then P-256 (P-384 and P-521 are also offered, last).
 */
#ifndef PM_TLS_H
#define PM_TLS_H

#include "bearssl.h"
#include "pm_err.h"
#include "pm_rand.h"

/*
 * I/O buffer size. BR_SSL_BUFSIZE_BIDI (33178) holds a full 16 KB
 * record each way. Anything from BR_SSL_BUFSIZE_INPUT + 597 (17306) up
 * also works: input keeps 16 KB records, output gets what's left.
 */
#ifndef PM_TLS_BUFSIZE
#define PM_TLS_BUFSIZE  BR_SSL_BUFSIZE_BIDI
#endif

/* Seconds since 1970 when this was built; set by the Makefile. */
#ifndef PM_BUILD_TIME
#define PM_BUILD_TIME  1796083200UL  /* 2026-12-01 */
#endif

#define PM_TLS_HOST_MAX  64

/* Parameters of the last session with a host, offered on reconnect. */
typedef struct {
	br_ssl_session_parameters params;
	char host[PM_TLS_HOST_MAX];
	int valid;
} pm_tls_session;

typedef struct {
	br_ssl_client_context cc;
	br_x509_minimal_context xc;
	unsigned char *buf;
	unsigned long buf_len;
	long sock;
	unsigned long timeout_ms;
	int net_err;            /* last error from pm_plat, if any */
	int err;                /* sticky PM_ERR_* once failed */
	int open;
	int resumed;            /* 1 if the last handshake resumed a session */
	unsigned long connect_ms;
	unsigned long handshake_ms;
	const br_ec_impl *ec;   /* EC code to use; NULL for br_ec_all_m15 */
} pm_tls;

/* Set up a context with its I/O buffer (PM_TLS_BUFSIZE bytes). */
void pm_tls_init(pm_tls *t, unsigned char *buf, unsigned long buf_len);

/*
 * Connect and run the handshake. sess may be NULL; if it holds a
 * session for the same host, it's offered for reuse, and it's updated
 * after the handshake.
 */
int pm_tls_open(pm_tls *t, pm_rand *r, const char *host,
	unsigned short port, pm_tls_session *sess, unsigned long timeout_ms);

/* Read up to len bytes. Returns bytes read (> 0) or an error. */
long pm_tls_read(pm_tls *t, void *buf, unsigned long len);

/* Queue len bytes for sending. Returns PM_OK or an error. */
int pm_tls_write(pm_tls *t, const void *buf, unsigned long len);

/* Send everything queued. */
int pm_tls_flush(pm_tls *t);

/* Send close_notify and close the socket. */
void pm_tls_close(pm_tls *t);

/* Negotiated suite and curve, as numbers and short names. */
unsigned pm_tls_suite(const pm_tls *t);
int pm_tls_curve(pm_tls *t);
const char *pm_tls_suite_name(unsigned suite);
const char *pm_tls_curve_name(int curve);

/*
 * Turn a BearSSL error and the last platform error into a PM_ERR_*
 * code. now is the clock in seconds since 1970, used to tell a wrong
 * clock from a bad certificate.
 */
int pm_tls_map_error(int br_err, int net_err, unsigned long now);

#endif
