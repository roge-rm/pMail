/*
 * A connection to "host port" that hides how TLS is done: on the device
 * with pm_tls, or by a TLS helper (Pollen) the app reaches over plain TCP.
 *
 * Helper protocol: send "TLS1 host port\r\n" (300 bytes at most), read
 * "OK\r\n" or "ERR <code> <text>\r\n", then raw bytes both ways. The
 * helper checks the certificate and sends SNI. FIN is a clean close,
 * RST an error.
 *
 * With a pairing (cfg.pair.id set) the helper is reached on its PSK
 * port (4444) through TLS 1.3 with the paired key (pm_psk), and the
 * same protocol runs inside it. The caller gives a pm_conn_psk with
 * pm_conn_set_psk and a seeded pm_rand to pm_conn_init.
 */
#ifndef PM_CONN_H
#define PM_CONN_H

#include "pm_err.h"
#include "pm_pair.h"

#ifdef PM_NO_DIRECT_TLS
/* No TLS on the device in this build (68k Palm): the helper path only. */
#define PM_TLS_HOST_MAX  64
typedef struct pm_tls pm_tls;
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

/* Pollen's port for the secure link with a paired key. */
#ifndef PM_HELPER_PSK_PORT
#define PM_HELPER_PSK_PORT  4444
#endif

#define PM_HELPER_LINE_MAX  300
/* How long to wait for the helper's OK or ERR line: longer than its own
   limit for the lookup, connect and handshake, so its ERR arrives. */
#define PM_HELPER_REPLY_MS  60000UL
/* Wait for each reply in the PSK handshake: Pollen's own limit for the
   whole handshake, which X25519 on a Dana (seconds) has to fit in. */
#define PM_PSK_HS_MS        30000UL
#define PM_CONN_RBUF        256

typedef struct {
	int via;
	char helper_host[PM_TLS_HOST_MAX];
	unsigned short helper_port;   /* PM_HELPER_PSK_PORT when paired */
	pm_pair pair;                 /* pair.id "" for the plain helper path */
} pm_conn_cfg;

/* The PSK client and the ticket being offered: about 6.5 KB, given by the caller. */
typedef struct {
	pm_psk psk;
	pm_psk_ticket offer;
} pm_conn_psk;

typedef struct {
	pm_conn_cfg cfg;
	pm_tls *tls;            /* direct path only */
	pm_rand *rnd;           /* direct and paired paths */
	long sock;              /* helper path */
	unsigned long timeout_ms;
	int open;
	int err;                /* sticky error on the helper path */
	unsigned long connect_ms;  /* TCP connect (to the helper or the server) */
	unsigned long ready_ms;    /* then until OK, or the TLS handshake */
	unsigned long hs_ms;       /* paired path: the PSK handshake, part of ready_ms */
	unsigned char rbuf[PM_CONN_RBUF];  /* helper path read buffer */
	unsigned rpos, rlen;

	/* Paired path */
	pm_conn_psk *ps;        /* NULL unless set */
	int psk_on;             /* the PSK link is up */
	unsigned long wait_ms;  /* wait for the next socket read under pm_psk */
	unsigned long got;      /* bytes the helper sent during the handshake */
	int psk_full;           /* 1: this connection did a full DHE handshake with the paired key */
	int psk_resumed;        /* 1: the server took the ticket */
	int psk_offered;        /* 1: a ticket was offered */

	/* Direct path */
	void *tls_sess;         /* a pm_tls_session to offer and keep, or NULL */
	int tls_resumed;        /* 1: the server resumed it */
} pm_conn;

/* Default settings: through the helper at PM_HELPER_HOST:PM_HELPER_PORT. */
void pm_conn_cfg_default(pm_conn_cfg *cfg);

/*
 * Set up a connection. tls (with its buffer set by pm_tls_init) is only
 * used on the direct path, rnd on the direct and paired paths; either
 * may be NULL where it isn't used.
 */
void pm_conn_init(pm_conn *c, const pm_conn_cfg *cfg, pm_tls *tls,
	pm_rand *rnd);

/*
 * The PSK state for a paired connection, owned by the caller until
 * pm_conn_close, which wipes it.
 */
void pm_conn_set_psk(pm_conn *c, pm_conn_psk *ps);

/* Direct path: the last session with the host (a pm_tls_session), offered and kept; NULL for none. */
void pm_conn_set_session(pm_conn *c, void *sess);

/*
 * Open a connection to host port. On the paired path, a full handshake
 * sets psk_full; the caller keeps that time as pair.last_dhe.
 * PM_ERR_PAIR if Pollen refused the key with an alert (the tickets are
 * wiped then); PM_ERR_H_BUSY if it closed with nothing sent back.
 */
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

/* Wait at most ms for each read and write from now on, e.g. for a quick LOGOUT. */
void pm_conn_set_timeout(pm_conn *c, unsigned long ms);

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
