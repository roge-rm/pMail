/*
 * A connection to "host port" that hides how TLS is done: on the device
 * with pm_tls, or by a TLS helper (Pollen) the app reaches over plain TCP.
 *
 * Helper protocol: send "TLS1 host port\r\n" (300 bytes at most), read
 * "OK\r\n" or "ERR <code> <text>\r\n", then raw bytes both ways. The
 * helper checks the certificate and sends SNI. FIN is a clean close,
 * RST an error.
 */
#ifndef PM_CONN_H
#define PM_CONN_H

#include "pm_err.h"

#ifdef PM_NO_DIRECT_TLS
/* No TLS on the device in this build (68k Palm): the helper path only. */
#define PM_TLS_HOST_MAX  64
typedef struct pm_tls pm_tls;
typedef struct pm_rand pm_rand;
#else
#include "pm_tls.h"
#endif

#define PM_VIA_DIRECT  0   /* TLS on the device */
#define PM_VIA_HELPER  1   /* TLS by the helper */

/* Pollen's end of the PPP link; a build can set others. */
#ifndef PM_HELPER_HOST
#define PM_HELPER_HOST  "192.168.250.1"
#endif
#ifndef PM_HELPER_PORT
#define PM_HELPER_PORT  4443
#endif

#define PM_HELPER_LINE_MAX  300
/* How long to wait for the helper's OK or ERR line: longer than its own
   limit for the lookup, connect and handshake, so its ERR arrives. */
#define PM_HELPER_REPLY_MS  60000UL
#define PM_CONN_RBUF        256

typedef struct {
	int via;
	char helper_host[PM_TLS_HOST_MAX];
	unsigned short helper_port;
} pm_conn_cfg;

typedef struct {
	pm_conn_cfg cfg;
	pm_tls *tls;            /* direct path only */
	pm_rand *rnd;           /* direct path only */
	long sock;              /* helper path */
	unsigned long timeout_ms;
	int open;
	int err;                /* sticky error on the helper path */
	unsigned long connect_ms;  /* TCP connect (to the helper or the server) */
	unsigned long ready_ms;    /* then until OK, or the TLS handshake */
	unsigned char rbuf[PM_CONN_RBUF];  /* helper path read buffer */
	unsigned rpos, rlen;
} pm_conn;

/* Default settings: through the helper at PM_HELPER_HOST:PM_HELPER_PORT. */
void pm_conn_cfg_default(pm_conn_cfg *cfg);

/*
 * Set up a connection. tls (with its buffer set by pm_tls_init) and rnd
 * are only used on the direct path and may be NULL for the helper.
 */
void pm_conn_init(pm_conn *c, const pm_conn_cfg *cfg, pm_tls *tls,
	pm_rand *rnd);

int pm_conn_open(pm_conn *c, const char *host, unsigned short port,
	unsigned long timeout_ms);

/* Read up to len bytes. Returns bytes read (> 0) or an error. */
long pm_conn_read(pm_conn *c, void *buf, unsigned long len);

/* One line up to LF, CR and LF dropped, cut to max - 1. Returns length. */
long pm_conn_read_line(pm_conn *c, char *line, unsigned long max);

/* Write len bytes (queued on the direct path until pm_conn_flush). */
int pm_conn_write(pm_conn *c, const void *buf, unsigned long len);
int pm_conn_flush(pm_conn *c);

void pm_conn_close(pm_conn *c);

/* Exposed for tests. */

/* Build "TLS1 host port\r\n" into out. Returns its length or PM_ERR_PARAM. */
long pm_helper_request(char *out, unsigned long max, const char *host,
	unsigned short port);

/* Reply line without CR LF: PM_OK for OK, else a PM_ERR_H_* code. */
int pm_helper_parse_reply(const char *line);

/*
 * Turn a pm_plat error on the helper socket into what to show: before
 * the reply (ok 0) or after OK (ok 1).
 */
int pm_helper_map_net(int err, int ok);

#endif
