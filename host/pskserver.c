/*
 * A Linux stand-in for Pollen's port 4444: TLS 1.3 with a pre-shared
 * key on mbedTLS, set up as Pollen is (TLS 1.3 server only, external
 * PSK by identity with a 16-byte key, ChaCha20-Poly1305, X25519, psk_ke
 * and psk_dhe_ke, 2 session tickets per handshake for 604800 s, no
 * early data). Inside the TLS it speaks the TLS1 protocol.
 *
 * Usage: pskserver --pair ID:KEY [--pair ...] [--listen ADDR] [--port N]
 *                  [--helper HOST:PORT] [--echo] [--close-delay MS] [--debug N]
 *
 * KEY is the 26-character base32 pairing key. --port 0 picks a free
 * port; either way it prints "listening on ADDR:PORT". By default the
 * TLS1 request is passed on to a TLS helper (tools/tls-helper.py,
 * 127.0.0.1:4443), which makes the real TLS connection, and the bytes
 * are relayed both ways. --echo answers OK itself and sends back what
 * comes, for tests; with --echo the request "TLS1 flood N" sends N
 * bytes of a pattern in 2000-byte records and closes, "TLS1 close 1"
 * closes at once with close_notify and "TLS1 err 1" answers ERR DNS. Each connection runs in its own
 * process; ticket keys are made before the first one, so tickets work
 * across connections. --close-delay waits MS before the closing
 * close_notify, as Pollen's answer takes that long to cross IR. Each
 * session logs how it ended: close_notify from the PDA or not, and
 * whether the PDA then sent a FIN or a reset.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <unistd.h>

#include "mbedtls/ssl.h"
#include "mbedtls/ssl_ticket.h"
#include "mbedtls/debug.h"
#include "psa/crypto.h"
#include "pm_crypto.h"

#define MAX_PAIRS     8
#define REC_MAX       2000      /* Pollen's largest record on this leg */
#define LINE_MAX_     300
#define TICKET_LIFE   604800

static struct {
	char id[33];
	unsigned char key[16];
} pairs[MAX_PAIRS];
static int npairs;

static int echo_mode;
static long close_delay_ms;
static const char *helper_host = "127.0.0.1";
static const char *helper_port = "4443";

/* What the PSK callback saw on this connection. */
static char last_id[64];
static int matched;

/* The last recv error on the PDA's socket, to tell a reset from the rest. */
static int recv_errno;

static void
logf_(const char *fmt, const char *a, const char *b)
{
	fprintf(stderr, "pskserver[%d]: ", (int)getpid());
	fprintf(stderr, fmt, a, b);
	fputc('\n', stderr);
}

static int
rng(void *p, unsigned char *out, size_t len)
{
	size_t got = 0;
	ssize_t n;

	(void)p;
	while (got < len) {
		n = getrandom(out + got, len - got, 0);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -1;
		}
		got += (size_t)n;
	}
	return 0;
}

psa_status_t
mbedtls_psa_external_get_random(mbedtls_psa_external_random_context_t *ctx,
	uint8_t *out, size_t len, size_t *out_len)
{
	(void)ctx;
	if (rng(NULL, out, len) != 0) {
		return PSA_ERROR_INSUFFICIENT_ENTROPY;
	}
	*out_len = len;
	return PSA_SUCCESS;
}

static void
debug_cb(void *ctx, int level, const char *file, int line, const char *str)
{
	(void)ctx;
	(void)level;
	fprintf(stderr, "%s:%04d: %s", file, line, str);
}

/* Look the identity up and set its key; unknown ones are logged as Pollen does. */
static int
psk_cb(void *p, mbedtls_ssl_context *ssl, const unsigned char *id, size_t len)
{
	int i;
	char shown[33];
	size_t k;

	(void)p;
	for (i = 0; i < npairs; i ++) {
		if (strlen(pairs[i].id) == len && memcmp(pairs[i].id, id, len) == 0) {
			strcpy(last_id, pairs[i].id);
			matched = 1;
			return mbedtls_ssl_set_hs_psk(ssl, pairs[i].key, 16);
		}
	}
	for (k = 0; k < len && k < 32; k ++) {
		shown[k] = id[k] >= 32 && id[k] < 127 ? (char)id[k] : '?';
	}
	shown[k] = 0;
	logf_("unknown device %s%s", shown, len > 32 ? "..." : "");
	return -1;
}

static int
net_send(void *ctx, const unsigned char *buf, size_t len)
{
	int fd = *(int *)ctx;
	ssize_t n;

	n = send(fd, buf, len, MSG_NOSIGNAL);
	if (n < 0) {
		return errno == EPIPE || errno == ECONNRESET ?
			MBEDTLS_ERR_SSL_INTERNAL_ERROR : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
	return (int)n;
}

static int
net_recv(void *ctx, unsigned char *buf, size_t len)
{
	int fd = *(int *)ctx;
	ssize_t n;

	n = recv(fd, buf, len, 0);
	if (n < 0) {
		recv_errno = errno;
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
	return (int)n;
}

/* Write all of buf in records of at most REC_MAX bytes. */
static int
ssl_write_all(mbedtls_ssl_context *ssl, const unsigned char *buf, size_t len)
{
	int n;

	while (len > 0) {
		n = mbedtls_ssl_write(ssl, buf, len > REC_MAX ? REC_MAX : len);
		if (n < 0) {
			return n;
		}
		buf += n;
		len -= (size_t)n;
	}
	return 0;
}

/* Read the request line, up to LF. 0 on success. */
static int
read_line(mbedtls_ssl_context *ssl, char *line, size_t max)
{
	size_t n = 0;
	unsigned char c;
	int rc;

	while (n + 1 < max) {
		rc = mbedtls_ssl_read(ssl, &c, 1);
		if (rc <= 0) {
			return -1;
		}
		line[n ++] = (char)c;
		if (c == '\n') {
			line[n] = 0;
			return 0;
		}
	}
	return -1;
}

static void
echo_session(mbedtls_ssl_context *ssl, const char *host, long port)
{
	unsigned char buf[4096];
	long i;
	int n;

	if (strcmp(host, "flood") == 0) {
		static unsigned char big[1 << 20];

		if (port > (long)sizeof big) {
			port = sizeof big;
		}
		for (i = 0; i < port; i ++) {
			big[i] = (unsigned char)(i * 7 + (i >> 8));
		}
		ssl_write_all(ssl, big, (size_t)port);
		return;
	}
	if (strcmp(host, "close") == 0) {
		return;
	}
	for (;;) {
		n = mbedtls_ssl_read(ssl, buf, sizeof buf);
		if (n <= 0) {
			return;
		}
		if (ssl_write_all(ssl, buf, (size_t)n) != 0) {
			return;
		}
	}
}

/* How the PDA's side read ended: close_notify, a FIN alone, a reset or another error. */
static const char *
pda_end(int n)
{
	if (n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
		return "pda close_notify";
	}
	if (n == 0 || n == MBEDTLS_ERR_SSL_CONN_EOF) {
		return "pda FIN without close_notify";
	}
	if (recv_errno == ECONNRESET) {
		return "pda reset";
	}
	return "pda error";
}

/* Pass the request to the helper and relay both ways until either side ends. Returns which ended first. */
static const char *
forward_session(mbedtls_ssl_context *ssl, int fd, const char *line)
{
	struct addrinfo hints, *ai;
	unsigned char buf[4096];
	struct pollfd pf[2];
	const char *how;
	int up, n;

	memset(&hints, 0, sizeof hints);
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(helper_host, helper_port, &hints, &ai) != 0) {
		ssl_write_all(ssl, (const unsigned char *)"ERR CONNECT no helper\r\n", 23);
		return "no helper";
	}
	up = socket(ai->ai_family, SOCK_STREAM, 0);
	if (up < 0 || connect(up, ai->ai_addr, ai->ai_addrlen) != 0) {
		freeaddrinfo(ai);
		logf_("can't reach the helper at %s:%s", helper_host, helper_port);
		ssl_write_all(ssl, (const unsigned char *)"ERR CONNECT no helper\r\n", 23);
		return "no helper";
	}
	freeaddrinfo(ai);
	send(up, line, strlen(line), MSG_NOSIGNAL);
	how = "poll failed";
	for (;;) {
		if (mbedtls_ssl_get_bytes_avail(ssl) == 0) {
			pf[0].fd = fd;
			pf[0].events = POLLIN;
			pf[1].fd = up;
			pf[1].events = POLLIN;
			if (poll(pf, 2, -1) < 0) {
				break;
			}
			if (pf[1].revents & (POLLIN | POLLHUP | POLLERR)) {
				n = (int)recv(up, buf, sizeof buf, 0);
				if (n <= 0) {
					how = "helper closed";
					break;
				}
				if (ssl_write_all(ssl, buf, (size_t)n) != 0) {
					how = "pda write failed";
					break;
				}
			}
			if (!(pf[0].revents & (POLLIN | POLLHUP | POLLERR))) {
				continue;
			}
		}
		n = mbedtls_ssl_read(ssl, buf, sizeof buf);
		if (n <= 0) {
			how = pda_end(n);
			break;
		}
		if (send(up, buf, (size_t)n, MSG_NOSIGNAL) != n) {
			how = "helper write failed";
			break;
		}
	}
	close(up);
	return how;
}

/*
 * After our close_notify: FIN, then what the PDA does within 3 s,
 * read off the socket (a reset through Frond's slirp shows as a FIN).
 */
static const char *
pda_after(int fd)
{
	unsigned char buf[512];
	struct pollfd pf;
	ssize_t n;

	shutdown(fd, SHUT_WR);
	pf.fd = fd;
	pf.events = POLLIN;
	for (;;) {
		if (poll(&pf, 1, 3000) <= 0) {
			return "nothing in 3 s";
		}
		n = recv(fd, buf, sizeof buf, 0);
		if (n == 0) {
			return "FIN";
		}
		if (n < 0) {
			return errno == ECONNRESET ? "reset" : "error";
		}
	}
}

static void
session(mbedtls_ssl_config *conf, int fd)
{
	mbedtls_ssl_context ssl;
	char line[LINE_MAX_ + 2], host[LINE_MAX_];
	const char *how;
	long port;
	int rc;

	mbedtls_ssl_init(&ssl);
	if (mbedtls_ssl_setup(&ssl, conf) != 0) {
		return;
	}
	mbedtls_ssl_set_bio(&ssl, &fd, net_send, net_recv, NULL);
	matched = 0;
	last_id[0] = 0;
	rc = mbedtls_ssl_handshake(&ssl);
	if (rc != 0) {
		char code[16];

		snprintf(code, sizeof code, "-0x%04x", (unsigned)-rc);
		logf_("handshake failed %s%s", code, "");
		mbedtls_ssl_free(&ssl);
		return;
	}
	logf_("handshake done, %s%s", matched ? "paired " : "ticket", last_id);
	how = "echo";
	if (read_line(&ssl, line, sizeof line) != 0 ||
			sscanf(line, "TLS1 %299s %ld", host, &port) != 2) {
		ssl_write_all(&ssl, (const unsigned char *)"ERR BADREQ expected TLS1 host port\r\n", 37);
	} else if (echo_mode && strcmp(host, "err") == 0) {
		ssl_write_all(&ssl, (const unsigned char *)"ERR DNS no such host\r\n", 22);
	} else if (echo_mode) {
		ssl_write_all(&ssl, (const unsigned char *)"OK\r\n", 4);
		echo_session(&ssl, host, port);
	} else {
		how = forward_session(&ssl, fd, line);
	}
	if (close_delay_ms > 0) {
		poll(NULL, 0, (int)close_delay_ms);
	}
	mbedtls_ssl_close_notify(&ssl);
	mbedtls_ssl_free(&ssl);
	logf_("ended: %s, then the pda: %s", how, pda_after(fd));
}

static void
usage(void)
{
	fprintf(stderr, "usage: pskserver --pair ID:KEY [--pair ...] [--listen ADDR] "
		"[--port N] [--helper HOST:PORT] [--echo] [--close-delay MS] [--debug N]\n");
	exit(2);
}

int
main(int argc, char **argv)
{
	static const int suites[] = { MBEDTLS_TLS1_3_CHACHA20_POLY1305_SHA256, 0 };
	static const uint16_t groups[] = { MBEDTLS_SSL_IANA_TLS_GROUP_X25519, 0 };
	static char helper_buf[300];
	mbedtls_ssl_config conf;
	mbedtls_ssl_ticket_context tickets;
	struct sockaddr_in sa;
	socklen_t salen;
	const char *listen_addr = "127.0.0.1";
	int port = 4444, debug = 0, ls, fd, one = 1, i;
	char *colon;

	for (i = 1; i < argc; i ++) {
		if (strcmp(argv[i], "--pair") == 0 && i + 1 < argc) {
			colon = strchr(argv[++ i], ':');
			if (colon == NULL || npairs == MAX_PAIRS ||
					colon - argv[i] > 32 || colon == argv[i]) {
				usage();
			}
			memcpy(pairs[npairs].id, argv[i], (size_t)(colon - argv[i]));
			pairs[npairs].id[colon - argv[i]] = 0;
			if (pm_b32_key(colon + 1, strlen(colon + 1), pairs[npairs].key) != PM_OK) {
				fprintf(stderr, "pskserver: bad key for %s\n", pairs[npairs].id);
				return 2;
			}
			npairs ++;
		} else if (strcmp(argv[i], "--listen") == 0 && i + 1 < argc) {
			listen_addr = argv[++ i];
		} else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
			port = atoi(argv[++ i]);
		} else if (strcmp(argv[i], "--helper") == 0 && i + 1 < argc) {
			snprintf(helper_buf, sizeof helper_buf, "%s", argv[++ i]);
			colon = strrchr(helper_buf, ':');
			if (colon == NULL) {
				usage();
			}
			*colon = 0;
			helper_host = helper_buf;
			helper_port = colon + 1;
		} else if (strcmp(argv[i], "--close-delay") == 0 && i + 1 < argc) {
			close_delay_ms = atol(argv[++ i]);
		} else if (strcmp(argv[i], "--echo") == 0) {
			echo_mode = 1;
		} else if (strcmp(argv[i], "--debug") == 0 && i + 1 < argc) {
			debug = atoi(argv[++ i]);
		} else {
			usage();
		}
	}
	if (npairs == 0) {
		usage();
	}

	if (psa_crypto_init() != PSA_SUCCESS) {
		fprintf(stderr, "pskserver: psa_crypto_init failed\n");
		return 1;
	}
	mbedtls_ssl_ticket_init(&tickets);
	if (mbedtls_ssl_ticket_setup(&tickets, rng, NULL,
			MBEDTLS_CIPHER_CHACHA20_POLY1305, TICKET_LIFE) != 0) {
		fprintf(stderr, "pskserver: ticket setup failed\n");
		return 1;
	}
	mbedtls_ssl_config_init(&conf);
	if (mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_SERVER,
			MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
		fprintf(stderr, "pskserver: config failed\n");
		return 1;
	}
	mbedtls_ssl_conf_min_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_3);
	mbedtls_ssl_conf_max_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_3);
	mbedtls_ssl_conf_ciphersuites(&conf, suites);
	mbedtls_ssl_conf_groups(&conf, groups);
	mbedtls_ssl_conf_tls13_key_exchange_modes(&conf,
		MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_PSK_ALL);
	mbedtls_ssl_conf_psk_cb(&conf, psk_cb, NULL);
	mbedtls_ssl_conf_session_tickets_cb(&conf, mbedtls_ssl_ticket_write,
		mbedtls_ssl_ticket_parse, &tickets);
	mbedtls_ssl_conf_new_session_tickets(&conf, 2);
	mbedtls_ssl_conf_rng(&conf, rng, NULL);
	if (debug > 0) {
		mbedtls_ssl_conf_dbg(&conf, debug_cb, NULL);
		mbedtls_debug_set_threshold(debug);
	}

	ls = socket(AF_INET, SOCK_STREAM, 0);
	setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	memset(&sa, 0, sizeof sa);
	sa.sin_family = AF_INET;
	sa.sin_port = htons((unsigned short)port);
	if (inet_pton(AF_INET, listen_addr, &sa.sin_addr) != 1 ||
			bind(ls, (struct sockaddr *)&sa, sizeof sa) != 0 ||
			listen(ls, 8) != 0) {
		fprintf(stderr, "pskserver: can't listen on %s:%d\n", listen_addr, port);
		return 1;
	}
	salen = sizeof sa;
	getsockname(ls, (struct sockaddr *)&sa, &salen);
	printf("listening on %s:%d\n", listen_addr, ntohs(sa.sin_port));
	fflush(stdout);

	signal(SIGCHLD, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
	for (;;) {
		fd = accept(ls, NULL, NULL);
		if (fd < 0) {
			if (errno == EINTR) {
				continue;
			}
			return 1;
		}
		setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
		if (fork() == 0) {
			close(ls);
			session(&conf, fd);
			close(fd);
			_exit(0);
		}
		close(fd);
	}
}
