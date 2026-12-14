/*
 * The engine's structs with numbers in them, as bytes in a fixed order
 * (numbers big-endian, 4 bytes), so the ARM blob and the 68k side can
 * pass them whatever their byte order and struct layout. The same
 * function writes a struct out or reads it back, by w->out.
 */
#ifndef PM_WIRE_H
#define PM_WIRE_H

#include "pm_eng.h"

typedef struct {
	unsigned char *p;
	unsigned long len, max;
	int out;      /* 1: struct to bytes, 0: bytes to struct */
	int over;     /* ran past max */
} pm_wire;

/* Bytes the biggest of them takes. */
#define PM_WIRE_MAX  6144UL

void pm_wire_start(pm_wire *w, void *buf, unsigned long max, int out);

void pm_wire_view(pm_wire *w, pm_eng_view *v);
void pm_wire_acct(pm_wire *w, pm_eng_acct *a);
void pm_wire_hdr(pm_wire *w, pm_imap_hdr *h);

#endif
