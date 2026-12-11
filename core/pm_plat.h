/*
 * What core/ needs from the platform. One implementation per platform:
 * host/plat_posix.c on Linux, palm/ later.
 * Sizes are unsigned long so nothing depends on size_t or int width.
 * Errors are the negative PM_ERR_* codes from pm_err.h.
 */
#ifndef PM_PLAT_H
#define PM_PLAT_H

#include "pm_err.h"

/* Open a TCP connection. Returns a socket handle >= 0, or an error. */
long pm_plat_connect(const char *host, unsigned short port,
	unsigned long timeout_ms);

/* Send up to len bytes. Returns bytes sent (> 0) or an error. */
long pm_plat_send(long sock, const void *buf, unsigned long len,
	unsigned long timeout_ms);

/*
 * Receive up to len bytes, waiting at most timeout_ms. Returns bytes
 * received (> 0), PM_ERR_CLOSED at end of stream, or an error.
 */
long pm_plat_recv(long sock, void *buf, unsigned long len,
	unsigned long timeout_ms);

void pm_plat_close(long sock);

/* Wall clock, seconds since 1970-01-01 UTC. */
unsigned long pm_plat_time(void);

/* Millisecond counter for timing; wraps. */
unsigned long pm_plat_msec(void);

/*
 * Fill buf with whatever entropy the platform has (timers, input
 * timing, etc.). Returns how many bytes were written; they don't have
 * to be fully random, they get hashed.
 */
unsigned long pm_plat_entropy(unsigned char *buf, unsigned long len);

/* Load the saved random seed. Returns bytes loaded, 0 if none. */
unsigned long pm_plat_seed_load(unsigned char *buf, unsigned long len);

/* Save the random seed. Returns PM_OK or an error. */
int pm_plat_seed_save(const unsigned char *buf, unsigned long len);

#endif
