#include <string.h>

#include "pm_pair.h"
#include "pm_plat.h"

int
pm_pair_id_ok(const char *id)
{
	unsigned long n;
	char ch;

	for (n = 0; id[n] != 0; n ++) {
		ch = id[n];
		if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-')) {
			return 0;
		}
	}
	return n >= 1 && n <= PM_PAIR_ID_MAX;
}

int
pm_pair_due(const pm_pair *p, unsigned long now)
{
	unsigned long period;

	if (p->fs == PM_FS_EVERY || p->last_dhe == 0 || now < p->last_dhe) {
		return 1;
	}
	period = p->fs == PM_FS_DAILY ? 86400UL : 604800UL;
	return now - p->last_dhe >= period;
}

static void
put32(unsigned char *b, unsigned long v)
{
	b[0] = (unsigned char)(v >> 24);
	b[1] = (unsigned char)(v >> 16);
	b[2] = (unsigned char)(v >> 8);
	b[3] = (unsigned char)v;
}

static unsigned long
get32(const unsigned char *b)
{
	return ((unsigned long)b[0] << 24) | ((unsigned long)b[1] << 16)
		| ((unsigned long)b[2] << 8) | b[3];
}

/* The store's check value for this identity and key. */
static void
fingerprint(const pm_pair *p, unsigned char out[8])
{
	unsigned char mac[32];

	pm_hmac_sha256(p->key, sizeof p->key, p->id, strlen(p->id), mac);
	memcpy(out, mac, 8);
	pm_wipe(mac, sizeof mac);
}

#define SLOT(rec, i)  ((rec) + 16 + (unsigned long)(i) * PM_PAIR_SLOT)

static unsigned long
slot_received(const unsigned char *s)
{
	return get32(s + 40);
}

static int
slot_ok(const unsigned char *s, unsigned long now)
{
	unsigned long life, got, len, age;

	life = get32(s + 32);
	got = get32(s + 40);
	len = ((unsigned long)s[44] << 8) | s[45];
	if (len == 0 || len > PM_PSK_TICKET_MAX || life == 0 || got > now) {
		return 0;
	}
	age = now - got;
	return age < life && age < PM_PAIR_AGE_MAX;
}

/* The id a sealed record is bound to: the first 4 bytes of its check value. */
static pm_u32
seal_id(const unsigned char *fp)
{
	return (pm_u32)get32(fp);
}

/*
 * Open the store and read its record into rec, keeping only usable
 * tickets for this pairing, packed from slot 0. Returns how many, with
 * the store handle in *h, or an error.
 */
static int
load(const pm_pair *p, unsigned char *rec, unsigned long now, long *h)
{
	unsigned char raw[PM_PAIR_SEALED_REC];
	unsigned char fp[8];
	unsigned long len, out;
	int i, n, count, ok;

	*h = -1;
	if (p->store[0] == 0 || p->id[0] == 0) {
		return PM_ERR_PARAM;
	}
	*h = pm_plat_store_open(p->store);
	if (*h < 0) {
		return (int)*h;
	}
	memset(rec, 0, PM_PAIR_REC);
	ok = 0;
	if (pm_plat_store_get(*h, 0, raw, sizeof raw, &len) == PM_OK) {
		if (len == PM_PAIR_REC && memcmp(raw, "pMT1", 4) == 0) {
			memcpy(rec, raw, PM_PAIR_REC);
			ok = 1;
		} else if (len == PM_PAIR_SEALED_REC && memcmp(raw, "pMT2", 4) == 0
			&& p->seal != NULL && pm_lock_key_ok(p->seal)
			&& pm_lock_open(p->seal, PM_LOCK_KIND_TICKETS, seal_id(raw + 4),
				raw + 16, PM_PAIR_SEALED_REC - 16, rec + 16, &out) == PM_OK)
		{
			memcpy(rec, "pMT1", 4);
			memcpy(rec + 4, raw + 4, 12);
			ok = 1;
		}
		pm_wipe(raw, sizeof raw);
	}
	if (!ok) {
		memset(rec, 0, PM_PAIR_REC);
		return 0;
	}
	fingerprint(p, fp);
	count = rec[12];
	if (memcmp(rec + 4, fp, 8) != 0 || count > PM_PAIR_TICKETS) {
		pm_wipe(rec, PM_PAIR_REC);
		return 0;
	}
	n = 0;
	for (i = 0; i < count; i ++) {
		if (slot_ok(SLOT(rec, i), now)) {
			if (n != i) {
				memcpy(SLOT(rec, n), SLOT(rec, i), PM_PAIR_SLOT);
			}
			n ++;
		}
	}
	for (i = n; i < PM_PAIR_TICKETS; i ++) {
		pm_wipe(SLOT(rec, i), PM_PAIR_SLOT);
	}
	return n;
}

/*
 * Write rec with n tickets, sealed if p has a seal, wipe it and close the
 * store. rec has room for PM_PAIR_SEALED_REC bytes.
 */
static int
save(const pm_pair *p, unsigned char *rec, int n, long h)
{
	int err;

	memcpy(rec, "pMT1", 4);
	fingerprint(p, rec + 4);
	rec[12] = (unsigned char)n;
	rec[13] = rec[14] = rec[15] = 0;
	if (p->seal == NULL) {
		err = pm_plat_store_put(h, 0, rec, PM_PAIR_REC, NULL, 0);
	} else if (!pm_lock_key_ok(p->seal) || p->rnd == NULL) {
		/* Locked since: nothing is written in the clear. */
		err = PM_ERR_PARAM;
	} else {
		rec[3] = '2';
		memmove(rec + 16 + 12, rec + 16, PM_PAIR_REC - 16);
		err = pm_lock_seal(p->seal, PM_LOCK_KIND_TICKETS, seal_id(rec + 4), p->rnd,
			rec + 16 + 12, PM_PAIR_REC - 16, rec + 16);
		if (err == PM_OK) {
			err = pm_plat_store_put(h, 0, rec, PM_PAIR_SEALED_REC, NULL, 0);
		}
	}
	pm_wipe(rec, PM_PAIR_SEALED_REC);
	pm_plat_store_close(h);
	return err;
}

int
pm_pair_take(const pm_pair *p, pm_psk_ticket *tk, unsigned long now)
{
	unsigned char rec[PM_PAIR_SEALED_REC];
	const unsigned char *s;
	long h;
	int n, i, best;

	memset(tk, 0, sizeof *tk);
	n = load(p, rec, now, &h);
	if (n < 0) {
		if (h >= 0) {
			pm_plat_store_close(h);
		}
		return 0;
	}
	if (n == 0) {
		save(p, rec, 0, h);
		return 0;
	}
	best = 0;
	for (i = 1; i < n; i ++) {
		if (slot_received(SLOT(rec, i)) >= slot_received(SLOT(rec, best))) {
			best = i;
		}
	}
	s = SLOT(rec, best);
	memcpy(tk->psk, s, 32);
	tk->lifetime = (pm_u32)get32(s + 32);
	tk->age_add = (pm_u32)get32(s + 36);
	tk->received = get32(s + 40);
	tk->len = ((unsigned int)s[44] << 8) | s[45];
	memcpy(tk->data, s + 46, tk->len);
	for (i = best; i + 1 < n; i ++) {
		memcpy(SLOT(rec, i), SLOT(rec, i + 1), PM_PAIR_SLOT);
	}
	pm_wipe(SLOT(rec, n - 1), PM_PAIR_SLOT);
	/* If the rewrite fails the ticket stays, and the server refuses it a second time. */
	save(p, rec, n - 1, h);
	return 1;
}

int
pm_pair_keep(const pm_pair *p, const pm_psk_ticket *tk, int n, unsigned long now)
{
	unsigned char rec[PM_PAIR_SEALED_REC];
	unsigned char *s;
	long h;
	int have, i;

	have = load(p, rec, now, &h);
	if (have < 0) {
		if (h >= 0) {
			pm_plat_store_close(h);
		}
		return have;
	}
	for (i = 0; i < n; i ++) {
		if (tk[i].len == 0 || tk[i].len > PM_PSK_TICKET_MAX) {
			continue;
		}
		if (have == PM_PAIR_TICKETS) {
			/* Full: the oldest, in slot 0, goes. */
			memmove(SLOT(rec, 0), SLOT(rec, 1),
				(unsigned long)(PM_PAIR_TICKETS - 1) * PM_PAIR_SLOT);
			have --;
		}
		s = SLOT(rec, have);
		memset(s, 0, PM_PAIR_SLOT);
		memcpy(s, tk[i].psk, 32);
		put32(s + 32, tk[i].lifetime);
		put32(s + 36, tk[i].age_add);
		put32(s + 40, tk[i].received);
		s[44] = (unsigned char)(tk[i].len >> 8);
		s[45] = (unsigned char)tk[i].len;
		memcpy(s + 46, tk[i].data, tk[i].len);
		if (slot_ok(s, now)) {
			have ++;
		} else {
			pm_wipe(s, PM_PAIR_SLOT);
		}
	}
	return save(p, rec, have, h);
}

int
pm_pair_count(const pm_pair *p, unsigned long now)
{
	unsigned char rec[PM_PAIR_SEALED_REC];
	long h;
	int n;

	n = load(p, rec, now, &h);
	pm_wipe(rec, PM_PAIR_REC);
	if (h >= 0) {
		pm_plat_store_close(h);
	}
	return n < 0 ? 0 : n;
}

int
pm_pair_reseal(const pm_pair *from, const pm_pair *to, unsigned long now)
{
	unsigned char rec[PM_PAIR_SEALED_REC];
	long h;
	int n;

	n = load(from, rec, now, &h);
	if (n < 0) {
		if (h >= 0) {
			pm_plat_store_close(h);
		}
		return n;
	}
	return save(to, rec, n, h);
}

void
pm_pair_wipe(const char *store)
{
	unsigned char zero[PM_PAIR_SEALED_REC];
	unsigned long len;
	long h, i, count;

	if (store[0] == 0) {
		return;
	}
	h = pm_plat_store_open(store);
	if (h < 0) {
		return;
	}
	/* Overwrite in place (same size) before cutting, so the old bytes don't linger. */
	memset(zero, 0, sizeof zero);
	count = pm_plat_store_count(h);
	for (i = 0; i < count; i ++) {
		if (pm_plat_store_get(h, (unsigned long)i, NULL, 0, &len) == PM_OK
			&& len <= sizeof zero)
		{
			pm_plat_store_put(h, (unsigned long)i, zero, len, NULL, 0);
		}
	}
	pm_plat_store_cut(h, 0);
	pm_plat_store_close(h);
}
