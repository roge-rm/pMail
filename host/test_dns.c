/*
 * Host tests for core/pm_dns: the query bytes, A and CNAME answers,
 * NXDOMAIN, replies that aren't ours, and cut or hostile replies (built
 * with AddressSanitizer, so a read past the end fails the run).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pm_dns.h"
#include "pm_err.h"

static int failures;

#define CHECK(cond) check((cond), #cond, __LINE__)

static void
check(int ok, const char *what, int line)
{
	if (!ok) {
		printf("FAIL line %d: %s\n", line, what);
		failures ++;
	}
}

/* A reply being built. */
static unsigned char msg[PM_DNS_MSG_MAX];
static unsigned long mlen;

static void
b8(unsigned int v)
{
	msg[mlen ++] = (unsigned char)v;
}

static void
b16(unsigned int v)
{
	b8(v >> 8);
	b8(v);
}

static void
b32(unsigned long v)
{
	b16((unsigned int)(v >> 16));
	b16((unsigned int)v);
}

/* Labels as "\4imap\5gmail\3com" with the final 0 added. */
static void
bname(const char *labels)
{
	unsigned long n = strlen(labels);

	memcpy(msg + mlen, labels, n);
	mlen += n;
	b8(0);
}

static void
bptr(unsigned int off)
{
	b16(0xC000 | off);
}

/* Header and the question for imap.gmail.com A IN. */
static void
reply_start(unsigned int id, unsigned int flags, unsigned int an)
{
	mlen = 0;
	b16(id);
	b16(flags);
	b16(1);
	b16(an);
	b16(0);
	b16(0);
	bname("\4imap\5gmail\3com");
	b16(1);
	b16(1);
}

/* The record head after its name; rdlength follows. */
static void
rr_head(unsigned int type)
{
	b16(type);
	b16(1);
	b32(300);
}

static void
rr_a(unsigned int a0, unsigned int a1, unsigned int a2, unsigned int a3)
{
	rr_head(1);
	b16(4);
	b8(a0);
	b8(a1);
	b8(a2);
	b8(a3);
}

/* pm_dns_reply on an exact-size copy, so ASan sees any read past it. */
static int
parse(unsigned long len, unsigned int id, unsigned char addr[4])
{
	unsigned char *c;
	int r;

	c = malloc(len ? len : 1);
	memcpy(c, msg, len);
	r = pm_dns_reply(c, len, "imap.gmail.com", id, addr);
	free(c);
	return r;
}

static void
test_ipv4(void)
{
	unsigned char a[4];

	CHECK(pm_dns_ipv4("192.168.250.1", a) == 1);
	CHECK(a[0] == 192 && a[1] == 168 && a[2] == 250 && a[3] == 1);
	CHECK(pm_dns_ipv4("10.0.2.2", a) == 1 && a[3] == 2);
	CHECK(pm_dns_ipv4("0.0.0.0", a) == 1);
	CHECK(pm_dns_ipv4("256.1.1.1", a) == 0);
	CHECK(pm_dns_ipv4("1.2.3", a) == 0);
	CHECK(pm_dns_ipv4("1.2.3.4.5", a) == 0);
	CHECK(pm_dns_ipv4("1.2.3.", a) == 0);
	CHECK(pm_dns_ipv4("1..3.4", a) == 0);
	CHECK(pm_dns_ipv4("0001.2.3.4", a) == 0);
	CHECK(pm_dns_ipv4("imap.gmail.com", a) == 0);
	CHECK(pm_dns_ipv4("1.2.3.4a", a) == 0);
	CHECK(pm_dns_ipv4("", a) == 0);
}

static void
test_query(void)
{
	static const unsigned char want[] = {
		0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0,
		4, 'i', 'm', 'a', 'p', 5, 'g', 'm', 'a', 'i', 'l', 3, 'c', 'o', 'm', 0,
		0, 1, 0, 1
	};
	unsigned char q[PM_DNS_QUERY_MAX(64)];
	char longl[80];
	int n;

	n = pm_dns_query(q, sizeof q, "imap.gmail.com", 0x1234);
	CHECK(n == (int)sizeof want);
	CHECK(n == (int)sizeof want && memcmp(q, want, sizeof want) == 0);
	/* A final dot and upper case give the same bytes; the id keeps 16 bits. */
	n = pm_dns_query(q, sizeof q, "IMAP.Gmail.com.", 0x51234);
	CHECK(n == (int)sizeof want && memcmp(q, want, sizeof want) == 0);
	/* Exactly the room it needs, and one byte less. */
	CHECK(pm_dns_query(q, sizeof want, "imap.gmail.com", 1) == (int)sizeof want);
	CHECK(pm_dns_query(q, sizeof want - 1, "imap.gmail.com", 1) == PM_ERR_PARAM);
	CHECK(pm_dns_query(q, sizeof q, "", 1) == PM_ERR_PARAM);
	CHECK(pm_dns_query(q, sizeof q, ".", 1) == PM_ERR_PARAM);
	CHECK(pm_dns_query(q, sizeof q, "a..b", 1) == PM_ERR_PARAM);
	CHECK(pm_dns_query(q, sizeof q, ".a", 1) == PM_ERR_PARAM);
	CHECK(pm_dns_query(q, sizeof q, "a b", 1) == PM_ERR_PARAM);
	memset(longl, 'a', 64);
	longl[64] = 0;
	CHECK(pm_dns_query(q, sizeof q, longl, 1) == PM_ERR_PARAM);    /* label over 63 */
	longl[63] = 0;
	CHECK(pm_dns_query(q, sizeof q, longl, 1) == 12 + 65 + 4);
}

static void
test_a(void)
{
	unsigned char a[4];

	reply_start(0x1234, 0x8180, 1);
	bptr(12);
	rr_a(142, 250, 1, 108);
	memset(a, 0, 4);
	CHECK(parse(mlen, 0x1234, a) == PM_OK);
	CHECK(a[0] == 142 && a[1] == 250 && a[2] == 1 && a[3] == 108);

	/* The owner spelled out in other case. */
	reply_start(7, 0x8180, 1);
	bname("\4IMAP\5Gmail\3COM");
	rr_a(1, 2, 3, 4);
	CHECK(parse(mlen, 7, a) == PM_OK && a[3] == 4);

	/* A records for another name and of another size are passed over. */
	reply_start(7, 0x8180, 3);
	bname("\5other\3com");
	rr_a(9, 9, 9, 9);
	bptr(12);
	rr_head(1);
	b16(3);
	b8(1);
	b8(1);
	b8(1);
	bptr(12);
	rr_a(5, 6, 7, 8);
	CHECK(parse(mlen, 7, a) == PM_OK && a[0] == 5 && a[3] == 8);
}

static void
test_cname(void)
{
	unsigned char a[4];
	unsigned long tgt, tgt2;

	/* imap.gmail.com CNAME imap.l.google.com, then its A. */
	reply_start(0xBEEF, 0x8180, 2);
	bptr(12);
	rr_head(5);
	b16(16);
	tgt = mlen;
	b8(4);
	memcpy(msg + mlen, "imap", 4);
	mlen += 4;
	b8(1);
	b8('l');
	b8(6);
	memcpy(msg + mlen, "google", 6);
	mlen += 6;
	bptr(23);       /* "com" in the question */
	bptr(tgt);
	rr_a(74, 125, 0, 1);
	CHECK(parse(mlen, 0xBEEF, a) == PM_OK && a[0] == 74 && a[3] == 1);

	/* A chain of two in the wrong order: the A first, then the CNAMEs. */
	reply_start(3, 0x8180, 3);
	bname("\1z\3net");
	rr_a(10, 0, 0, 9);
	tgt = 12 + 16 + 4;              /* the A's owner, z.net */
	bname("\1y\3net");
	tgt2 = mlen - 7;
	rr_head(5);
	b16(2);
	bptr(tgt);
	bptr(12);
	rr_head(5);
	b16(2);
	bptr(tgt2);
	CHECK(parse(mlen, 3, a) == PM_OK && a[0] == 10 && a[3] == 9);

	/* A CNAME with no A after it is no address. */
	reply_start(3, 0x8180, 1);
	bptr(12);
	rr_head(5);
	b16(7);
	bname("\1x\3net");
	CHECK(parse(mlen, 3, a) == PM_ERR_DNS);

	/* Two CNAMEs pointing at each other end at the hop limit. */
	reply_start(3, 0x8180, 2);
	bptr(12);
	rr_head(5);
	b16(7);
	tgt = mlen;
	bname("\1x\3net");
	bptr(tgt);
	rr_head(5);
	b16(2);
	bptr(12);
	CHECK(parse(mlen, 3, a) == PM_ERR_DNS);
}

static void
test_errors(void)
{
	unsigned char a[4];

	reply_start(9, 0x8183, 0);      /* NXDOMAIN */
	CHECK(parse(mlen, 9, a) == PM_ERR_DNS);
	reply_start(9, 0x8180, 0);      /* the name, but no A */
	CHECK(parse(mlen, 9, a) == PM_ERR_DNS);
	reply_start(9, 0x8182, 0);      /* SERVFAIL */
	CHECK(parse(mlen, 9, a) == PM_DNS_FAIL);
	reply_start(9, 0x8185, 0);      /* REFUSED */
	CHECK(parse(mlen, 9, a) == PM_DNS_FAIL);
	reply_start(9, 0x8380, 0);      /* truncated with no A */
	CHECK(parse(mlen, 9, a) == PM_DNS_FAIL);

	/* An error without the question. */
	mlen = 0;
	b16(9);
	b16(0x8182);
	b16(0);
	b16(0);
	b16(0);
	b16(0);
	CHECK(parse(mlen, 9, a) == PM_DNS_FAIL);
	msg[3] = 0x80;
	CHECK(parse(mlen, 9, a) == PM_DNS_SKIP);
}

static void
test_not_ours(void)
{
	unsigned char a[4];

	reply_start(0x1234, 0x8180, 1);
	bptr(12);
	rr_a(1, 2, 3, 4);
	CHECK(parse(mlen, 0x1235, a) == PM_DNS_SKIP);       /* another id */
	CHECK(parse(mlen, 0x11234, a) == PM_OK);            /* only 16 bits count */
	msg[2] = 0x01;                                      /* a query, not a reply */
	CHECK(parse(mlen, 0x1234, a) == PM_DNS_SKIP);
	msg[2] = 0x81;
	CHECK(pm_dns_reply(msg, mlen, "imap.gmail.co", 0x1234, a) == PM_DNS_SKIP);
	CHECK(pm_dns_reply(msg, mlen, "smtp.gmail.com", 0x1234, a) == PM_DNS_SKIP);
	CHECK(pm_dns_reply(msg, mlen, "imap.gmail.com.x", 0x1234, a) == PM_DNS_SKIP);
	msg[12 + 16 + 1] = 28;                              /* asked for AAAA */
	CHECK(parse(mlen, 0x1234, a) == PM_DNS_SKIP);
	msg[12 + 16 + 1] = 1;
	msg[5] = 2;                                         /* two questions */
	CHECK(parse(mlen, 0x1234, a) == PM_DNS_SKIP);
}

static void
test_hostile(void)
{
	unsigned char a[4];
	unsigned long n, full, at, i;
	unsigned int seed;
	int r;

	/* Every cut of a good reply: never an address, never a read past it. */
	reply_start(1, 0x8180, 1);
	bptr(12);
	rr_a(1, 2, 3, 4);
	full = mlen;
	CHECK(parse(full, 1, a) == PM_OK);
	for (n = 0; n < full; n ++) {
		r = parse(n, 1, a);
		CHECK(r == PM_DNS_SKIP);
	}

	/* A pointer to itself, as the owner. */
	reply_start(1, 0x8180, 1);
	at = mlen;
	bptr(at);
	rr_a(1, 2, 3, 4);
	CHECK(parse(mlen, 1, a) == PM_DNS_SKIP);

	/* A label then a pointer back to that label. */
	reply_start(1, 0x8180, 1);
	at = mlen;
	b8(1);
	b8('a');
	bptr(at);
	rr_a(1, 2, 3, 4);
	CHECK(parse(mlen, 1, a) == PM_DNS_SKIP);

	/* Pointers forward, past the end and with a reserved label type. */
	reply_start(1, 0x8180, 1);
	bptr(mlen + 2);
	bptr(12);
	rr_a(1, 2, 3, 4);
	CHECK(parse(mlen, 1, a) == PM_DNS_SKIP);
	reply_start(1, 0x8180, 1);
	bptr(0x3FFF);
	rr_a(1, 2, 3, 4);
	CHECK(parse(mlen, 1, a) == PM_DNS_SKIP);
	reply_start(1, 0x8180, 1);
	b8(0x40);
	rr_a(1, 2, 3, 4);
	CHECK(parse(mlen, 1, a) == PM_DNS_SKIP);

	/* Two pointers, each to the other. */
	reply_start(1, 0x8180, 2);
	at = mlen;
	bptr(at + 2);
	bptr(at);
	rr_a(1, 2, 3, 4);
	CHECK(parse(mlen, 1, a) == PM_DNS_SKIP);

	/* A question pointing into itself. */
	mlen = 0;
	b16(1);
	b16(0x8180);
	b16(1);
	b16(0);
	b16(0);
	b16(0);
	bptr(12);
	b16(1);
	b16(1);
	CHECK(parse(mlen, 1, a) == PM_DNS_SKIP);

	/* A name longer than 255 through backward pointers, kept in a TXT. */
	reply_start(1, 0x8180, 2);
	b8(1);
	b8('o');
	b8(0);
	rr_head(16);
	b16(6 * 66);
	for (i = 0; i < 6; i ++) {
		at = mlen;
		b8(63);
		memset(msg + mlen, 'q', 63);
		mlen += 63;
		bptr(i == 0 ? 12 : at - 66);
	}
	bptr(at);
	rr_a(1, 2, 3, 4);
	CHECK(parse(mlen, 1, a) == PM_DNS_SKIP);

	/* rdlength past the end. */
	reply_start(1, 0x8180, 1);
	bptr(12);
	rr_head(1);
	b16(400);
	b8(1);
	b8(2);
	b8(3);
	b8(4);
	CHECK(parse(mlen, 1, a) == PM_DNS_SKIP);

	/* More answers counted than are there. */
	reply_start(1, 0x8180, 3);
	bptr(12);
	rr_head(5);
	b16(2);
	bptr(12 + 16 + 4 + 12);
	CHECK(parse(mlen, 1, a) == PM_DNS_SKIP);

	/* Random damage to a CNAME reply: whatever comes back, no bad reads. */
	seed = 12345;
	for (i = 0; i < 200000; i ++) {
		unsigned long k, flips;

		reply_start(1, 0x8180, 2);
		bptr(12);
		rr_head(5);
		b16(7);
		at = mlen;
		bname("\1x\3net");
		bptr(at);
		rr_a(1, 2, 3, 4);
		full = mlen;
		flips = 1 + i % 4;
		for (k = 0; k < flips; k ++) {
			seed = seed * 1103515245u + 12345u;
			msg[12 + (seed >> 8) % (full - 12)] = (unsigned char)(seed >> 20);
		}
		seed = seed * 1103515245u + 12345u;
		n = full - (i % 3 == 0 ? (seed >> 8) % full : 0);
		r = parse(n, 1, a);
		CHECK(r == PM_OK || r == PM_ERR_DNS || r == PM_DNS_FAIL
			|| r == PM_DNS_SKIP);
	}
}

int
main(void)
{
	test_ipv4();
	test_query();
	test_a();
	test_cname();
	test_errors();
	test_not_ours();
	test_hostile();
	if (failures != 0) {
		printf("%d failed\n", failures);
		return 1;
	}
	printf("all dns tests passed\n");
	return 0;
}
