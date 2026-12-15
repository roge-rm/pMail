/*
 * DNS A lookups as bytes: the query to send over UDP and the reply's
 * address. No sockets here; the platform layer sends and waits, so the
 * wait can be stopped.
 */
#ifndef PM_DNS_H
#define PM_DNS_H

/* Largest UDP reply read (no EDNS). */
#define PM_DNS_MSG_MAX  512

/* Query bytes for a host name of hlen characters. */
#define PM_DNS_QUERY_MAX(hlen)  (12 + (hlen) + 2 + 4)

/* pm_dns_reply: not the answer to this query, keep waiting. */
#define PM_DNS_SKIP  1
/* pm_dns_reply: the server failed (SERVFAIL, REFUSED, etc.), try another. */
#define PM_DNS_FAIL  2

/*
 * 1 and the 4 bytes in addr if host is a dotted IPv4 address
 * ("192.168.250.1"), 0 if it isn't.
 */
int pm_dns_ipv4(const char *host, unsigned char addr[4]);

/*
 * Writes a recursive query for host's A record with the given id to buf.
 * Returns its length, or PM_ERR_PARAM if host isn't a usable name or
 * doesn't fit in max.
 */
int pm_dns_query(unsigned char *buf, unsigned long max, const char *host,
	unsigned int id);

/*
 * Reads a reply of len bytes to the query for host with id. PM_OK with
 * the first IN A address for host (following CNAMEs in the answer) in
 * addr; PM_ERR_DNS when the name doesn't exist or has no A record;
 * PM_DNS_FAIL when the server failed; PM_DNS_SKIP when it isn't a reply
 * to this query or can't be read. Never reads outside msg[0..len).
 */
int pm_dns_reply(const unsigned char *msg, unsigned long len,
	const char *host, unsigned int id, unsigned char addr[4]);

#endif
