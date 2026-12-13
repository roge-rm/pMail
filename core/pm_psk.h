/*
 * TLS 1.3 client with a pre-shared key (RFC 8446), for the IR link to
 * Pollen on port 4444. One suite (TLS_CHACHA20_POLY1305_SHA256), X25519
 * for the optional psk_dhe_ke mode, no certificates, no early data.
 *
 * Runs over a pm_psk_io given by the caller, so it can sit under
 * pm_conn. No malloc: the caller owns the pm_psk struct. C89 for gcc
 * 2.95, int is 32 bits.
 *
 * Use: pm_psk_init, pm_psk_set_key, optionally pm_psk_set_ticket and
 * pm_psk_set_mode, then pm_psk_handshake, pm_psk_read, pm_psk_write and
 * pm_psk_flush, and pm_psk_close. Tickets the server sends land in
 * tickets[] as they are read (usually on the first read).
 */
#ifndef PM_PSK_H
#define PM_PSK_H

#include "pm_err.h"
#include "pm_crypto.h"
#include "pm_rand.h"

#define PM_PSK_ID_MAX      32    /* identity length; Pollen's are 16 at most */
#define PM_PSK_KEY_LEN     16    /* the paired key, base32 decoded */
#define PM_PSK_TICKET_MAX  512   /* ticket bytes kept; Pollen's are about 200 */
#define PM_PSK_TICKETS     2     /* tickets kept from one connection */
#define PM_PSK_PLAIN_MAX   2048  /* largest record read; Pollen sends 2000 */
#define PM_PSK_SEND_MAX    1024  /* plaintext per record sent */
#define PM_PSK_HS_MAX      1024  /* largest handshake message read */

/* Record sizes: header 5, inner type 1, tag 16, and room for padding. */
#define PM_PSK_PAD_MAX     32
#define PM_PSK_RBUF  (5 + PM_PSK_PLAIN_MAX + 1 + PM_PSK_PAD_MAX + 16)
#define PM_PSK_SBUF  (5 + PM_PSK_SEND_MAX + 1 + 16)

/* Key exchange modes offered (pm_psk_set_mode), as bits. */
#define PM_PSK_KE      1   /* psk_ke: the key alone, fast */
#define PM_PSK_DHE     2   /* psk_dhe_ke: X25519 too, forward secrecy */

/*
 * Byte stream under the client. recv returns bytes read (> 0),
 * PM_ERR_CLOSED at end of stream, or another error. send sends all len
 * bytes or returns an error.
 */
typedef struct {
	long (*recv)(void *ctx, void *buf, unsigned long len);
	int (*send)(void *ctx, const void *buf, unsigned long len);
	void *ctx;
} pm_psk_io;

/*
 * A resumption ticket: what the server sent and the PSK worked out from
 * it. received is pm_plat_time() seconds when it came, used for
 * obfuscated_ticket_age. Wipe it after use; each one is good once.
 */
typedef struct {
	unsigned char psk[32];
	pm_u32 lifetime;        /* seconds, at most 604800 */
	pm_u32 age_add;
	unsigned long received;
	unsigned int len;       /* 0: empty slot */
	unsigned char data[PM_PSK_TICKET_MAX];
} pm_psk_ticket;

/* One direction's record protection. */
typedef struct {
	unsigned char secret[32];   /* traffic secret, for KeyUpdate */
	unsigned char key[32];
	unsigned char iv[12];
	pm_u32 seq_hi, seq_lo;
	int on;
} pm_psk_dir;

typedef struct pm_psk {
	pm_psk_io io;
	pm_rand *rnd;

	/* Settings */
	char id[PM_PSK_ID_MAX];
	unsigned int id_len;
	unsigned char key[PM_PSK_KEY_LEN];
	const pm_psk_ticket *offer;   /* caller's ticket, NULL if none */
	int modes;                    /* PM_PSK_KE and/or PM_PSK_DHE */
	int compat;                   /* 1: session id and ChangeCipherSpec */

	/* Results */
	int open;               /* handshake done, not closed */
	int err;                /* sticky PM_ERR_* once failed */
	int used_ticket;        /* 1 if the server took the ticket */
	int dhe;                /* 1 if X25519 was done */
	int alert;              /* last alert from the server, -1 if none */
	const char *why;        /* short reason for the log on failure */
	int eof;                /* close_notify seen */
	int ntickets;           /* tickets in tickets[] */
	int tickets_seen;       /* tickets the server sent on this connection */
	pm_psk_ticket tickets[PM_PSK_TICKETS];

	/* Handshake and key schedule */
	pm_sha256 tr;                 /* running transcript hash */
	unsigned char secret[32];     /* early, then handshake, then master */
	unsigned char res_master[32];
	unsigned char x_priv[32];
	unsigned char sid[32];
	int offered;                  /* identities offered: 1 or 2 */

	pm_psk_dir rd, wr;

	/* Records in: the current record, decrypted in place. */
	unsigned char rbuf[PM_PSK_RBUF];
	unsigned int rpos, rlen;      /* unread plaintext in rbuf */
	int rtype;
	/* Handshake bytes waiting to make up whole messages. */
	unsigned char hbuf[PM_PSK_HS_MAX];
	unsigned int hlen;

	/* Records out: plaintext queued at sbuf + 5. */
	unsigned char sbuf[PM_PSK_SBUF];
	unsigned int slen;
} pm_psk;

/* Set up a client on io, with a seeded rnd. */
void pm_psk_init(pm_psk *t, const pm_psk_io *io, pm_rand *rnd);

/* The paired identity and 16-byte key. PM_ERR_PARAM if the identity is too long or empty. */
int pm_psk_set_key(pm_psk *t, const char *identity, const unsigned char key[16]);

/*
 * Offer this ticket first (NULL for none). It's read during
 * pm_psk_handshake and must stay put until then. An expired one isn't
 * offered.
 */
void pm_psk_set_ticket(pm_psk *t, const pm_psk_ticket *tk);

/*
 * Which modes to offer, PM_PSK_KE, PM_PSK_DHE or both (the default).
 * An mbedTLS server picks DHE when both are offered, and its tickets
 * allow resumption only in the modes offered on the connection that
 * got them, so offer both to have psk_ke resumption later. It also
 * takes a ticket allowing only psk_ke in psk_ke even with both offered,
 * so a handshake meant to be DHE offers no ticket.
 */
void pm_psk_set_mode(pm_psk *t, int modes);

/* Run the handshake. PM_OK, PM_ERR_PAIR if the server refused the key, or another error. */
int pm_psk_handshake(pm_psk *t);

/*
 * Read up to len bytes of application data. Returns bytes read (> 0),
 * PM_ERR_CLOSED after close_notify, or an error. Tickets and KeyUpdate
 * are handled on the way.
 */
long pm_psk_read(pm_psk *t, void *buf, unsigned long len);

/* Queue len bytes; a full record goes out at PM_PSK_SEND_MAX. */
int pm_psk_write(pm_psk *t, const void *buf, unsigned long len);

/* Send what's queued. */
int pm_psk_flush(pm_psk *t);

/* Send close_notify if open and wipe every secret. Tickets stay. */
void pm_psk_close(pm_psk *t);

/* Exposed for tests. */

/* Early secret from a PSK (HKDF-Extract with a zero salt). */
void pm_psk_early_secret(const unsigned char *psk, unsigned long psklen,
	unsigned char out[32]);

/* A PSK binder: label "ext binder" or "res binder", hash of the truncated ClientHello. */
int pm_psk_binder(const unsigned char early[32], const char *label,
	const unsigned char hash[32], unsigned char out[32]);

#endif
