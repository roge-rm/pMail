/*
 * A pairing with Pollen for the secure IR link: identity, key and the
 * forward secrecy setting, and the session tickets kept between
 * connections.
 *
 * Tickets live in a record store of their own per account, one record
 * of PM_PAIR_REC bytes (always that size, so a rewrite lands in place):
 *   0  "pMT1"
 *   4  8 bytes, the first of HMAC-SHA256(key, identity); tickets from
 *      another identity or key don't match and are dropped
 *  12  count of tickets, then 3 bytes of padding
 *  16  each ticket: PSK 32, lifetime 4, age_add 4, received 4, length 2,
 *      then the ticket bytes, in a PM_PAIR_SLOT-byte slot
 * Numbers are big-endian. A ticket is taken out when offered (one use).
 *
 * With a lock key (seal) the record is "pMT2" and the same header, then
 * everything from byte 16 on sealed with pm_lock_seal (kind
 * PM_LOCK_KIND_TICKETS, id the first 4 check bytes), PM_PAIR_SEALED_REC
 * bytes in all. A plain record still loads with a key and is sealed on
 * the next write; a sealed one without the key loads as no tickets.
 */
#ifndef PM_PAIR_H
#define PM_PAIR_H

#include "pm_psk.h"
#include "pm_lock.h"

#define PM_PAIR_ID_MAX   16     /* a-z, 0-9 and '-' */
#define PM_PAIR_TICKETS  2      /* kept at once, the newest */
#define PM_PAIR_STORE_MAX 32
#define PM_PAIR_AGE_MAX  604800UL   /* 7 days, the TLS 1.3 cap */
#define PM_PAIR_SLOT     (46 + PM_PSK_TICKET_MAX)
#define PM_PAIR_REC      (16 + PM_PAIR_TICKETS * PM_PAIR_SLOT)
#define PM_PAIR_SEALED_REC (PM_PAIR_REC + PM_LOCK_OVERHEAD)

/* Forward secrecy: how often a full handshake (psk_dhe_ke with the paired key) is done. */
#define PM_FS_OFF     0   /* psk_ke with the paired key, no tickets */
#define PM_FS_EVERY   1
#define PM_FS_DAILY   2
#define PM_FS_WEEKLY  3

typedef struct {
	char id[PM_PAIR_ID_MAX + 1];   /* "" when not paired */
	unsigned char key[PM_PSK_KEY_LEN];
	int fs;                        /* PM_FS_* */
	unsigned long last_dhe;        /* pm_plat_time of the last full handshake, 0 never */
	char store[PM_PAIR_STORE_MAX]; /* ticket store name, "" for none */
	const pm_lock_key *seal;       /* NULL to keep tickets plain */
	pm_rand *rnd;                  /* for sealing, with seal */
} pm_pair;

/* 1 if id is a pairing identity: 1 to 16 of a-z, 0-9 and '-'. */
int pm_pair_id_ok(const char *id);

/* 1 if a full handshake is due at now (seconds), going by fs and last_dhe alone. */
int pm_pair_due(const pm_pair *p, unsigned long now);

/*
 * Take the newest usable ticket out of the store into tk: 1 if there
 * was one, 0 if not. Expired ones and ones for another key are dropped
 * on the way.
 */
int pm_pair_take(const pm_pair *p, pm_psk_ticket *tk, unsigned long now);

/* Add n tickets to the store; the oldest go when it's full. PM_OK or an error. */
int pm_pair_keep(const pm_pair *p, const pm_psk_ticket *tk, int n,
	unsigned long now);

/* Usable tickets in the store, for tests and the log. */
int pm_pair_count(const pm_pair *p, unsigned long now);

/*
 * Rewrite the store of from (read with from's seal, or plain) with to's
 * seal, or plain if to has none. Tickets that can't be read are dropped.
 * PM_OK or an error.
 */
int pm_pair_reseal(const pm_pair *from, const pm_pair *to, unsigned long now);

/* Wipe every ticket in the named store. */
void pm_pair_wipe(const char *store);

#endif
