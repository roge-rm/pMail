/*
 * Small helpers shared by core/: bounded copy, big-endian words and the
 * caseless compare. No storage or crypto, so the Palm OS 5 build's 68k
 * side links them too. pm_mime_ieq is declared in pm_mime.h.
 */
#ifndef PM_UTIL_H
#define PM_UTIL_H

/* Copies src to dst, cut to fit max bytes with the NUL; max must be over 0. */
void pm_strcut(char *dst, const char *src, unsigned long max);

/* 32 bits, big-endian. */
void pm_put32(unsigned char *p, unsigned long v);
unsigned long pm_get32(const unsigned char *p);

#endif
