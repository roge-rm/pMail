/* Pairing key decode: base32 text to 16 bytes. */
#include "pm_crypto.h"

int
pm_b32_key(const char *text, unsigned long len, unsigned char out[16])
{
	unsigned long i;
	unsigned int n, bits, v;
	pm_u32 acc;
	unsigned char ch, o;

	n = 0;
	bits = 0;
	acc = 0;
	o = 0;
	for (i = 0; i < len; i ++) {
		ch = (unsigned char)text[i];
		if (ch == ' ' || ch == '-') {
			continue;
		}
		if (ch >= 'a' && ch <= 'z') {
			v = ch - 'a';
		} else if (ch >= 'A' && ch <= 'Z') {
			v = ch - 'A';
		} else if (ch >= '2' && ch <= '7') {
			v = 26 + (ch - '2');
		} else {
			break;
		}
		if (n == 26) {
			n ++;   /* too long */
			break;
		}
		n ++;
		acc = (acc << 5) | v;
		bits += 5;
		if (bits >= 8) {
			bits -= 8;
			if (o < 16) {
				out[o ++] = (unsigned char)(acc >> bits);
			}
			acc &= ((pm_u32)1 << bits) - 1;
		}
	}
	/* 130 bits: 16 bytes and 2 left over, which must be zero. */
	if (i < len || n != 26 || o != 16 || acc != 0) {
		/* No part of a key left behind. Not pm_wipe: some programs link this file alone. */
		volatile unsigned char *p = out;

		for (o = 0; o < 16; o ++) {
			p[o] = 0;
		}
		return PM_ERR_PARAM;
	}
	return PM_OK;
}
