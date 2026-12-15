/*
 * The run-time helpers SHCL calls for 32-bit division and for all __int64
 * arithmetic. CE 2.0's coredll doesn't export them and there's no CE 2.0
 * libc.lib, so they're here. C name _x is the linker's __x.
 *
 * A 64-bit value is two words in memory, low word first. Binary helpers take
 * (result, a, b) pointers, shifts (result, a, count), conversions to 64 bits
 * (result, value), conversions from 64 bits and compares (a[, b]) and return
 * in r0. The result may be the same memory as a or b, so inputs are read
 * first. Nothing here may use / or % or a 64-bit type, or it calls itself.
 */

typedef struct {
	unsigned long lo, hi;
} u64;

/* ---- 32 bits ---- */

static unsigned long
udiv32(unsigned long n, unsigned long d, unsigned long *rem)
{
	unsigned long q, r;
	int i;

	if (d == 0) {
		*rem = n;
		return 0xffffffffUL;
	}
	if (n < d) {
		*rem = n;
		return 0;
	}
	q = 0;
	r = 0;
	for (i = 31; i >= 0; i--) {
		r = (r << 1) | ((n >> i) & 1);
		if (r >= d) {
			r -= d;
			q |= 1UL << i;
		}
	}
	*rem = r;
	return q;
}

unsigned long
_divlu(unsigned long a, unsigned long b)
{
	unsigned long r;

	return udiv32(a, b, &r);
}

unsigned long
_modlu(unsigned long a, unsigned long b)
{
	unsigned long r;

	udiv32(a, b, &r);
	return r;
}

long
_divls(long a, long b)
{
	unsigned long r, q;
	int neg = (a < 0) != (b < 0);

	q = udiv32(a < 0 ? 0 - (unsigned long)a : (unsigned long)a,
		b < 0 ? 0 - (unsigned long)b : (unsigned long)b, &r);
	return neg ? (long)(0 - q) : (long)q;
}

long
_modls(long a, long b)
{
	unsigned long r;

	udiv32(a < 0 ? 0 - (unsigned long)a : (unsigned long)a,
		b < 0 ? 0 - (unsigned long)b : (unsigned long)b, &r);
	return a < 0 ? (long)(0 - r) : (long)r;
}

/* ---- 64 bits ---- */

static void
add(u64 *r, const u64 *a, const u64 *b)
{
	unsigned long lo = a->lo + b->lo;

	r->hi = a->hi + b->hi + (lo < a->lo);
	r->lo = lo;
}

static void
sub(u64 *r, const u64 *a, const u64 *b)
{
	unsigned long lo = a->lo - b->lo;

	r->hi = a->hi - b->hi - (a->lo < b->lo);
	r->lo = lo;
}

static void
neg(u64 *r, const u64 *a)
{
	unsigned long lo = 0 - a->lo;

	r->hi = 0 - a->hi - (a->lo != 0);
	r->lo = lo;
}

/* 32 x 32 to 64 from 16-bit halves. */
static void
mul32(u64 *r, unsigned long a, unsigned long b)
{
	unsigned long al = a & 0xffff, ah = a >> 16;
	unsigned long bl = b & 0xffff, bh = b >> 16;
	unsigned long ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
	unsigned long mid = (ll >> 16) + (lh & 0xffff) + (hl & 0xffff);

	r->lo = (mid << 16) | (ll & 0xffff);
	r->hi = hh + (lh >> 16) + (hl >> 16) + (mid >> 16);
}

static void
mul(u64 *r, const u64 *a, const u64 *b)
{
	u64 t;
	unsigned long cross = a->lo * b->hi + a->hi * b->lo;

	mul32(&t, a->lo, b->lo);
	r->lo = t.lo;
	r->hi = t.hi + cross;
}

static int
ltu(const u64 *a, const u64 *b)
{
	return a->hi < b->hi || (a->hi == b->hi && a->lo < b->lo);
}

static void
shl(u64 *r, const u64 *a, unsigned long n)
{
	unsigned long lo = a->lo, hi = a->hi;

	n &= 63;
	if (n >= 32) {
		r->hi = lo << (n - 32);
		r->lo = 0;
	} else if (n > 0) {
		r->hi = (hi << n) | (lo >> (32 - n));
		r->lo = lo << n;
	} else {
		r->hi = hi;
		r->lo = lo;
	}
}

static void
shru(u64 *r, const u64 *a, unsigned long n)
{
	unsigned long lo = a->lo, hi = a->hi;

	n &= 63;
	if (n >= 32) {
		r->lo = hi >> (n - 32);
		r->hi = 0;
	} else if (n > 0) {
		r->lo = (lo >> n) | (hi << (32 - n));
		r->hi = hi >> n;
	} else {
		r->hi = hi;
		r->lo = lo;
	}
}

static void
shrs(u64 *r, const u64 *a, unsigned long n)
{
	unsigned long lo = a->lo, hi = a->hi;
	unsigned long sign = (hi & 0x80000000UL) ? 0xffffffffUL : 0;

	n &= 63;
	if (n >= 32) {
		r->lo = n == 32 ? hi : (hi >> (n - 32)) | (sign << (64 - n));
		r->hi = sign;
	} else if (n > 0) {
		r->lo = (lo >> n) | (hi << (32 - n));
		r->hi = (hi >> n) | (sign << (32 - n));
	} else {
		r->hi = hi;
		r->lo = lo;
	}
}

static void
udiv64(u64 *q, u64 *rem, const u64 *n, const u64 *d)
{
	u64 qq, r, nn, dd;
	int i;

	nn = *n;
	dd = *d;
	if (dd.hi == 0 && nn.hi == 0) {
		qq.hi = 0;
		qq.lo = udiv32(nn.lo, dd.lo, &r.lo);
		r.hi = 0;
	} else {
		qq.lo = qq.hi = 0;
		r.lo = r.hi = 0;
		for (i = 63; i >= 0; i--) {
			shl(&r, &r, 1);
			r.lo |= (i >= 32 ? nn.hi >> (i - 32) : nn.lo >> i) & 1;
			if (!ltu(&r, &dd)) {
				sub(&r, &r, &dd);
				if (i >= 32) {
					qq.hi |= 1UL << (i - 32);
				} else {
					qq.lo |= 1UL << i;
				}
			}
		}
	}
	if (q != 0) {
		*q = qq;
	}
	if (rem != 0) {
		*rem = r;
	}
}

static void
sdiv64(u64 *q, u64 *rem, const u64 *n, const u64 *d)
{
	u64 an, ad, qq, rr;
	int nneg = (n->hi & 0x80000000UL) != 0, dneg = (d->hi & 0x80000000UL) != 0;

	an = *n;
	ad = *d;
	if (nneg) {
		neg(&an, &an);
	}
	if (dneg) {
		neg(&ad, &ad);
	}
	udiv64(&qq, &rr, &an, &ad);
	if (nneg != dneg) {
		neg(&qq, &qq);
	}
	if (nneg) {
		neg(&rr, &rr);
	}
	if (q != 0) {
		*q = qq;
	}
	if (rem != 0) {
		*rem = rr;
	}
}

static int
lts(const u64 *a, const u64 *b)
{
	long ah = (long)a->hi, bh = (long)b->hi;

	return ah < bh || (ah == bh && a->lo < b->lo);
}

/* Binary operators, signed and unsigned alike where the bits are the same. */
#define BIN(name, body) \
	u64 *name(u64 *r, const u64 *a, const u64 *b) { body; return r; }

BIN(_addi64, add(r, a, b))
BIN(_addui64, add(r, a, b))
BIN(_subi64, sub(r, a, b))
BIN(_subui64, sub(r, a, b))
BIN(_muli64, mul(r, a, b))
BIN(_mului64, mul(r, a, b))
BIN(_divi64, sdiv64(r, 0, a, b))
BIN(_divui64, udiv64(r, 0, a, b))
BIN(_modi64, sdiv64(0, r, a, b))
BIN(_modui64, udiv64(0, r, a, b))
BIN(_bandi64, r->lo = a->lo & b->lo; r->hi = a->hi & b->hi)
BIN(_bori64, r->lo = a->lo | b->lo; r->hi = a->hi | b->hi)
BIN(_bxori64, r->lo = a->lo ^ b->lo; r->hi = a->hi ^ b->hi)

u64 *_lshi64(u64 *r, const u64 *a, unsigned long n) { shl(r, a, n); return r; }
u64 *_lshui64(u64 *r, const u64 *a, unsigned long n) { shl(r, a, n); return r; }
u64 *_rshi64(u64 *r, const u64 *a, unsigned long n) { shrs(r, a, n); return r; }
u64 *_rshui64(u64 *r, const u64 *a, unsigned long n) { shru(r, a, n); return r; }

u64 *_negi64(u64 *r, const u64 *a) { neg(r, a); return r; }
u64 *_negui64(u64 *r, const u64 *a) { neg(r, a); return r; }
u64 *_bcompi64(u64 *r, const u64 *a) { r->lo = ~a->lo; r->hi = ~a->hi; return r; }
u64 *_bcompui64(u64 *r, const u64 *a) { r->lo = ~a->lo; r->hi = ~a->hi; return r; }

/* Conversions to 64 bits. */
u64 *_itoi64(u64 *r, long v) { r->lo = (unsigned long)v; r->hi = v < 0 ? 0xffffffffUL : 0; return r; }
u64 *_itoui64(u64 *r, long v) { return _itoi64(r, v); }
u64 *_uitoi64(u64 *r, unsigned long v) { r->lo = v; r->hi = 0; return r; }
u64 *_uitoui64(u64 *r, unsigned long v) { r->lo = v; r->hi = 0; return r; }

/* Conversions from 64 bits. */
unsigned long _i64toui(const u64 *a) { return a->lo; }
long _i64toi(const u64 *a) { return (long)a->lo; }
unsigned long _ui64toui(const u64 *a) { return a->lo; }
long _ui64toi(const u64 *a) { return (long)a->lo; }

/* Compares. */
int _eqi64(const u64 *a, const u64 *b) { return a->lo == b->lo && a->hi == b->hi; }
int _equi64(const u64 *a, const u64 *b) { return _eqi64(a, b); }
int _nei64(const u64 *a, const u64 *b) { return !_eqi64(a, b); }
int _neui64(const u64 *a, const u64 *b) { return !_eqi64(a, b); }
int _lti64(const u64 *a, const u64 *b) { return lts(a, b); }
int _gti64(const u64 *a, const u64 *b) { return lts(b, a); }
int _lei64(const u64 *a, const u64 *b) { return !lts(b, a); }
int _gei64(const u64 *a, const u64 *b) { return !lts(a, b); }
int _ltui64(const u64 *a, const u64 *b) { return ltu(a, b); }
int _gtui64(const u64 *a, const u64 *b) { return ltu(b, a); }
int _leui64(const u64 *a, const u64 *b) { return !ltu(b, a); }
int _geui64(const u64 *a, const u64 *b) { return !ltu(a, b); }

/* x++ and x--: r gets the old value, p the new one. */
static const u64 one = { 1, 0 };

u64 *_poai64(u64 *r, u64 *p) { *r = *p; add(p, p, &one); return r; }
u64 *_poaui64(u64 *r, u64 *p) { *r = *p; add(p, p, &one); return r; }
u64 *_posi64(u64 *r, u64 *p) { *r = *p; sub(p, p, &one); return r; }
u64 *_posui64(u64 *r, u64 *p) { *r = *p; sub(p, p, &one); return r; }
