/* Accounts in the "pMail Accounts" store; layout in app.h and palm/account.h. */
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "pm_plat.h"
#include "plat_ce.h"

#define STORE      "pMail Accounts"
#define FIXED      8          /* bytes before the strings */
#define FLAG_SEALED 0x0001    /* the Palm's ACCOUNT_SEALED: secrets sealed by the lock */
#define REC_MAX    2048
/* The sealed secrets: the password padded to PW_LEN, then the pairing key. */
#define PW_LEN     (PM_IMAP_USER_MAX + 1)
#define SEAL_PLAIN (PW_LEN + PM_PSK_KEY_LEN)
#define SEAL_LEN   (SEAL_PLAIN + PM_LOCK_OVERHEAD)

static unsigned long address_hash(const char *address);

static unsigned
get16(const unsigned char *p)
{
	return ((unsigned)p[0] << 8) | p[1];
}

static void
put16(unsigned char *p, unsigned v)
{
	p[0] = (unsigned char)(v >> 8);
	p[1] = (unsigned char)v;
}

/* The NUL-ended string at *pos into out (max bytes). 0 if the record ends first or it doesn't fit. */
static int
take_str(const unsigned char *p, unsigned long size, unsigned long *pos, char *out,
	unsigned long max)
{
	unsigned long i, n;

	for (i = *pos; i < size && p[i] != 0; i++) {
	}
	if (i >= size) {
		return 0;
	}
	n = i - *pos;
	if (n + 1 > max) {
		return 0;
	}
	memcpy(out, p + *pos, n);
	out[n] = 0;
	*pos = i + 1;
	return 1;
}

static int
put_str(unsigned char *rec, unsigned long *pos, const char *s)
{
	unsigned long n = strlen(s) + 1;

	if (*pos + n > REC_MAX) {
		return 0;
	}
	memcpy(rec + *pos, s, n);
	*pos += n;
	return 1;
}

/* A pairing identity: 1 to PM_PAIR_ID_MAX of a-z, 0-9 and '-'. */
static int
pair_id_ok(const char *id)
{
	int n;
	char c;

	for (n = 0; id[n] != 0; n++) {
		c = id[n];
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
			return 0;
		}
	}
	return n >= 1 && n <= PM_PAIR_ID_MAX;
}

int
acct_count(void)
{
	long h, n;

	h = pm_plat_store_open(STORE);
	if (h < 0) {
		return 0;
	}
	n = pm_plat_store_count(h);
	pm_plat_store_close(h);
	return n > 0 ? (int)n : 0;
}

void
acct_defaults(ce_acct *a)
{
	memset(a, 0, sizeof *a);
	a->via = PM_VIA_HELPER;
	a->imap_port = ACCT_IMAP_PORT;
	a->smtp_port = ACCT_SMTP_PORT;
	strcpy(a->imap_host, ACCT_IMAP_HOST);
	strcpy(a->smtp_host, ACCT_SMTP_HOST);
	a->body_kb = ACCT_BODY_KB;
	a->cache_kb = ACCT_CACHE_KB;
	a->fs = PM_FS_WEEKLY;
}

/*
 * The password and key from a sealed blob, with the lock's key or the one
 * before a change. ACCT_KEYED, ACCT_OLDKEY or ACCT_UNREAD.
 */
static int
open_secrets(ce_acct *a, const unsigned char *in, unsigned long len)
{
	unsigned char plain[SEAL_PLAIN];
	const pm_lock_key *k;
	unsigned long n;
	int i, how = ACCT_UNREAD;

	for (i = 0; i < 2 && how == ACCT_UNREAD; i++) {
		k = lock_open_key(i);
		if (k != NULL && pm_eng_unseal(k, PM_LOCK_KIND_ACCOUNT, address_hash(a->address), in, len,
			plain, &n) == PM_OK && n == SEAL_PLAIN && plain[PW_LEN - 1] == 0)
		{
			memcpy(a->password, plain, PW_LEN);
			memcpy(a->pair_key, plain + PW_LEN, PM_PSK_KEY_LEN);
			how = i == 0 ? ACCT_KEYED : ACCT_OLDKEY;
		}
	}
	memset(plain, 0, sizeof plain);
	return how;
}

int
acct_load(int i, ce_acct *a)
{
	unsigned char *p;
	unsigned long size, pos;
	long h;
	int err, ver, sealed = 0;

	acct_defaults(a);
	a->imap_host[0] = 0;
	a->smtp_host[0] = 0;
	p = (unsigned char *)LocalAlloc(LMEM_FIXED, REC_MAX);
	if (p == NULL) {
		return PM_ERR_NOMEM;
	}
	h = pm_plat_store_open(STORE);
	if (h < 0) {
		LocalFree(p);
		return PM_ERR_NOENT;
	}
	err = pm_plat_store_get(h, (unsigned long)i, p, REC_MAX, &size);
	pm_plat_store_close(h);
	if (err == PM_OK && size > REC_MAX) {
		err = PM_ERR_STORE;
	}
	if (err != PM_OK) {
		memset(p, 0, REC_MAX);
		LocalFree(p);
		return err;
	}
	err = PM_ERR_STORE;
	ver = p[0];
	if (size >= FIXED && ver >= 1 && ver <= ACCT_VERSION) {
		a->via = p[1];
		a->imap_port = get16(p + 2);
		a->helper_port = get16(p + 4);
		a->flags = get16(p + 6);
		pos = FIXED;
		if (take_str(p, size, &pos, a->address, sizeof a->address)
			&& take_str(p, size, &pos, a->password, sizeof a->password)
			&& take_str(p, size, &pos, a->imap_host, sizeof a->imap_host)
			&& take_str(p, size, &pos, a->helper_host, sizeof a->helper_host))
		{
			err = PM_OK;
		}
		if (err == PM_OK && ver >= 2 && pos + 4 <= size) {
			a->body_kb = get16(p + pos);
			a->cache_kb = get16(p + pos + 2);
			pos += 4;
		}
		if (err == PM_OK && ver >= 3 && pos + 2 <= size) {
			a->smtp_port = get16(p + pos);
			pos += 2;
			if (!take_str(p, size, &pos, a->smtp_host, sizeof a->smtp_host)) {
				a->smtp_host[0] = 0;
				pos = size;
			}
		}
		if (err == PM_OK && ver >= 4) {
			if (take_str(p, size, &pos, a->pair_id, sizeof a->pair_id)
				&& pos + PM_PSK_KEY_LEN + 6 <= size)
			{
				memcpy(a->pair_key, p + pos, PM_PSK_KEY_LEN);
				pos += PM_PSK_KEY_LEN;
				a->fs = p[pos];
				a->last_dhe = ((unsigned long)p[pos + 2] << 24) | ((unsigned long)p[pos + 3] << 16)
					| ((unsigned long)p[pos + 4] << 8) | p[pos + 5];
				pos += 6;
			} else {
				a->pair_id[0] = 0;
				pos = size;
			}
		}
		if (err == PM_OK && ver >= 5 && (a->flags & FLAG_SEALED)) {
			sealed = 1;
			a->password[0] = 0;
			memset(a->pair_key, 0, sizeof a->pair_key);
			a->stored = ACCT_UNREAD;
			if (pos + 2 <= size && pos + 2 + get16(p + pos) <= size) {
				a->stored = open_secrets(a, p + pos + 2, get16(p + pos));
				pos += 2 + get16(p + pos);
			} else {
				pos = size;
			}
		}
		if (err == PM_OK && ver >= 6 && (!take_str(p, size, &pos, a->name, sizeof a->name)
			|| !take_str(p, size, &pos, a->sig, sizeof a->sig)))
		{
			a->name[0] = 0;
			a->sig[0] = 0;
			pos = size;
		}
		if (err == PM_OK && ver >= 7 && !take_str(p, size, &pos, a->dial, sizeof a->dial)) {
			a->dial[0] = 0;
		}
	}
	memset(p, 0, REC_MAX);   /* the password */
	LocalFree(p);
	if (err != PM_OK) {
		acct_wipe(a);
		return err;
	}
	if (!sealed && !lock_plain_ok()) {
		/* Plain with a passphrase set and nothing pending: not taken, it's asked for again. */
		memset(a->password, 0, sizeof a->password);
		memset(a->pair_key, 0, sizeof a->pair_key);
		a->stored = ACCT_UNREAD;
	}
	if (a->imap_host[0] == 0) {
		strcpy(a->imap_host, ACCT_IMAP_HOST);
	}
	if (a->imap_port == 0) {
		a->imap_port = ACCT_IMAP_PORT;
	}
	if (a->smtp_host[0] == 0) {
		strcpy(a->smtp_host, ACCT_SMTP_HOST);
	}
	if (a->smtp_port == 0) {
		a->smtp_port = ACCT_SMTP_PORT;
	}
	if (a->via != PM_VIA_DIRECT) {
		a->via = PM_VIA_HELPER;
	}
	if (a->body_kb < 1 || a->body_kb > 28) {
		a->body_kb = ACCT_BODY_KB;
	}
	if (a->cache_kb < 50) {
		a->cache_kb = ACCT_CACHE_KB;
	}
	if (!pair_id_ok(a->pair_id)) {
		a->pair_id[0] = 0;
		memset(a->pair_key, 0, sizeof a->pair_key);
		a->last_dhe = 0;
	}
	if (a->fs < PM_FS_OFF || a->fs > PM_FS_WEEKLY) {
		a->fs = PM_FS_WEEKLY;
	}
	return PM_OK;
}

int
acct_save(int i, const ce_acct *a)
{
	unsigned char *rec, *b;
	unsigned long pos;
	const pm_lock_key *k;
	long h;
	int err, ok;

	if (lock_blocked()) {
		return PM_ERR_LOCKED;
	}
	k = lock_key();
	rec = (unsigned char *)LocalAlloc(LMEM_FIXED, REC_MAX);
	if (rec == NULL) {
		return PM_ERR_NOMEM;
	}
	rec[0] = ACCT_VERSION;
	rec[1] = (unsigned char)a->via;
	put16(rec + 2, a->imap_port);
	put16(rec + 4, a->helper_port);
	put16(rec + 6, (a->flags & ~FLAG_SEALED) | (k != NULL ? FLAG_SEALED : 0));
	pos = FIXED;
	ok = put_str(rec, &pos, a->address) && put_str(rec, &pos, k != NULL ? "" : a->password)
		&& put_str(rec, &pos, a->imap_host) && put_str(rec, &pos, a->helper_host);
	if (ok && pos + 6 <= REC_MAX) {
		put16(rec + pos, a->body_kb);
		put16(rec + pos + 2, a->cache_kb);
		put16(rec + pos + 4, a->smtp_port);
		pos += 6;
	} else {
		ok = 0;
	}
	ok = ok && put_str(rec, &pos, a->smtp_host) && put_str(rec, &pos, a->pair_id);
	if (ok && pos + PM_PSK_KEY_LEN + 6 <= REC_MAX) {
		if (k == NULL) {
			memcpy(rec + pos, a->pair_key, PM_PSK_KEY_LEN);
		} else {
			memset(rec + pos, 0, PM_PSK_KEY_LEN);
		}
		pos += PM_PSK_KEY_LEN;
		rec[pos] = (unsigned char)a->fs;
		rec[pos + 1] = 0;
		put16(rec + pos + 2, (unsigned)(a->last_dhe >> 16));
		put16(rec + pos + 4, (unsigned)(a->last_dhe & 0xffff));
		pos += 6;
	} else {
		ok = 0;
	}
	if (ok && k != NULL) {
		/* Sealed in place: the plain secrets go where the nonce ends. */
		if (pos + 2 + SEAL_LEN <= REC_MAX) {
			put16(rec + pos, SEAL_LEN);
			b = rec + pos + 2;
			memset(b + 12, 0, SEAL_PLAIN);
			strncpy((char *)b + 12, a->password, PW_LEN - 1);
			memcpy(b + 12 + PW_LEN, a->pair_key, PM_PSK_KEY_LEN);
			ok = pm_eng_seal(k, PM_LOCK_KIND_ACCOUNT, address_hash(a->address), b + 12, SEAL_PLAIN,
				b) == PM_OK;
			pos += 2 + SEAL_LEN;
		} else {
			ok = 0;
		}
	}
	ok = ok && put_str(rec, &pos, a->name) && put_str(rec, &pos, a->sig)
		&& put_str(rec, &pos, a->dial);
	err = PM_ERR_PARAM;
	if (ok) {
		h = pm_plat_store_open(STORE);
		err = h < 0 ? (int)h : PM_OK;
		if (h >= 0) {
			long n = pm_plat_store_count(h);

			err = n < 0 || i > n ? PM_ERR_PARAM
				: pm_plat_store_put(h, (unsigned long)i, rec, pos, NULL, 0);
			pm_plat_store_close(h);
		}
	}
	memset(rec, 0, REC_MAX);
	LocalFree(rec);
	return err;
}

/* The same address, case aside. */
static int
same_address(const char *a, const char *b)
{
	char x, y;

	do {
		x = *a++;
		y = *b++;
		if (x >= 'A' && x <= 'Z') {
			x = (char)(x + 32);
		}
		if (y >= 'A' && y <= 'Z') {
			y = (char)(y + 32);
		}
		if (x != y) {
			return 0;
		}
	} while (x != 0);
	return 1;
}

/* FNV-1a of the lower-case address, as on the Palm. */
static unsigned long
address_hash(const char *address)
{
	const char *p;
	unsigned long hash = 2166136261UL;

	for (p = address; *p != 0; p++) {
		hash = (hash ^ (unsigned char)((*p >= 'A' && *p <= 'Z') ? *p + 32 : *p)) * 16777619UL;
	}
	return hash & 0xffffffffUL;
}

void
acct_tickets_name(const char *address, char *name)
{
	sprintf(name, "pMail Tickets %08lx", address_hash(address));
}

void
acct_store_names(const char *address, char *cache, char *labels)
{
	sprintf(cache, "pMail Cache %08lx", address_hash(address));
	sprintf(labels, "pMail Labels %08lx", address_hash(address));
}

void
acct_eng(const ce_acct *a, pm_eng_acct *e)
{
	unsigned long h = address_hash(a->address);

	memset(e, 0, sizeof *e);
	strcpy(e->address, a->address);
	strcpy(e->password, a->password);
	strcpy(e->imap_host, a->imap_host);
	strcpy(e->smtp_host, a->smtp_host);
	strcpy(e->helper_host, a->helper_host[0] != 0 ? a->helper_host : PM_HELPER_HOST);
	e->imap_port = a->imap_port;
	e->smtp_port = a->smtp_port;
	e->helper_port = a->helper_port != 0 ? a->helper_port : PM_HELPER_PORT;
	e->via = a->via;
	strcpy(e->name, a->name);
	strcpy(e->sig, a->sig);
	if (acct_paired(a)) {
		strcpy(e->pair_id, a->pair_id);
		memcpy(e->pair_key, a->pair_key, PM_PSK_KEY_LEN);
		e->fs = a->fs;
		e->last_dhe = a->last_dhe;
	}
	sprintf(e->cache, "pMail Cache %08lx", h);
	sprintf(e->queue, "pMail Queue %08lx", h);
	sprintf(e->labels, "pMail Labels %08lx", h);
	sprintf(e->tickets, "pMail Tickets %08lx", h);
	e->ready = acct_ready(a);
	e->body_cap = (unsigned long)a->body_kb * 1024UL;
	e->cache_budget = (unsigned long)a->cache_kb * 1024UL;
}

int
acct_ready(const ce_acct *a)
{
	unsigned char any = 0;
	int i;

	for (i = 0; i < PM_PSK_KEY_LEN; i++) {
		any |= a->pair_key[i];
	}
	return a->password[0] != 0 && (!acct_paired(a) || any != 0);
}

void
acct_wipe(ce_acct *a)
{
	memset(a, 0, sizeof *a);
}

void
acct_note_dhe(int i, const char *address, unsigned long t)
{
	ce_acct *a;

	a = (ce_acct *)LocalAlloc(LMEM_FIXED, sizeof *a);
	if (a == NULL) {
		return;
	}
	if (acct_load(i, a) == PM_OK && a->password[0] != 0 && a->stored != ACCT_UNREAD
		&& same_address(a->address, address))
	{
		a->last_dhe = t;
		acct_save(i, a);
	}
	acct_wipe(a);
	LocalFree(a);
}

int
acct_find(const char *address)
{
	ce_acct *a;
	int i, n = acct_count(), at = -1;

	a = (ce_acct *)LocalAlloc(LMEM_FIXED, sizeof *a);
	if (a == NULL || address[0] == 0) {
		if (a != NULL) {
			LocalFree(a);
		}
		return -1;
	}
	for (i = 0; i < n && at < 0; i++) {
		if (acct_load(i, a) == PM_OK && same_address(a->address, address)) {
			at = i;
		}
		acct_wipe(a);
	}
	LocalFree(a);
	return at;
}

int
acct_delete(int i)
{
	unsigned char *p;
	unsigned long size;
	long h, n, j;
	int err = PM_OK;

	p = (unsigned char *)LocalAlloc(LMEM_FIXED, REC_MAX);
	if (p == NULL) {
		return PM_ERR_NOMEM;
	}
	h = pm_plat_store_open(STORE);
	if (h < 0) {
		LocalFree(p);
		return (int)h;
	}
	n = pm_plat_store_count(h);
	if (i < 0 || i >= n) {
		err = PM_ERR_PARAM;
	}
	for (j = i + 1; err == PM_OK && j < n; j++) {
		err = pm_plat_store_get(h, (unsigned long)j, p, REC_MAX, &size);
		if (err == PM_OK && size > REC_MAX) {
			err = PM_ERR_STORE;
		}
		if (err == PM_OK) {
			err = pm_plat_store_put(h, (unsigned long)(j - 1), p, size, NULL, 0);
		}
	}
	if (err == PM_OK) {
		/* The last record's file holds the passwords: zeros over it first. */
		memset(p, 0, REC_MAX);
		if (pm_plat_store_get(h, (unsigned long)(n - 1), NULL, 0, &size) == PM_OK && size <= REC_MAX) {
			pm_plat_store_write(h, (unsigned long)(n - 1), 0, p, size);
		}
		err = pm_plat_store_cut(h, (unsigned long)(n - 1));
	}
	pm_plat_store_close(h);
	memset(p, 0, REC_MAX);
	LocalFree(p);
	return err;
}

void
acct_cache_delete(const char *address)
{
	unsigned long h;
	char name[40];

	/* Every empty address hashes the same: no stores to go. */
	if (address[0] == 0) {
		applog("No address, no mail deleted");
		return;
	}
	h = address_hash(address);
	sprintf(name, "pMail Cache %08lx", h);
	pm_ce_store_delete(name);
	sprintf(name, "pMail Queue %08lx", h);
	pm_ce_store_delete(name);
	sprintf(name, "pMail Labels %08lx", h);
	pm_ce_store_delete(name);
	acct_tickets_name(address, name);
	pm_eng_pair_wipe(name);
	pm_ce_store_delete(name);
	compose_drafts_delete(address);
}
