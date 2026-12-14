/*
 * pm_plat for the ARM blob: every call goes back to the 68k side
 * (palm/armlet.c), which runs palm/plat_palm.c's own pm_plat. Strings
 * and buffers are passed as pointers into ARM memory, as PACE's 68k
 * addresses are the ARM's. The one value the 68k side writes back, the
 * record length in pm_plat_store_get, comes big-endian and is read a
 * byte at a time here; nothing else crosses in the 68k's byte order.
 */
#include "pm_eng.h"
#include "pm_plat.h"
#include "pm_arm.h"
#include "arm68k.h"

#define A(x) ((unsigned long)(x))

long
pm_plat_connect(const char *host, unsigned short port, unsigned long timeout_ms)
{
	return (long)pm_arm_68k(PM_ARM_CB_CONNECT, A(host), port, timeout_ms, 0, 0, 0);
}

long
pm_plat_send(long sock, const void *buf, unsigned long len, unsigned long timeout_ms)
{
	return (long)pm_arm_68k(PM_ARM_CB_SEND, A(sock), A(buf), len, timeout_ms, 0, 0);
}

long
pm_plat_recv(long sock, void *buf, unsigned long len, unsigned long timeout_ms)
{
	return (long)pm_arm_68k(PM_ARM_CB_RECV, A(sock), A(buf), len, timeout_ms, 0, 0);
}

void
pm_plat_close(long sock)
{
	pm_arm_68k(PM_ARM_CB_CLOSE, A(sock), 0, 0, 0, 0, 0);
}

unsigned long
pm_plat_time(void)
{
	return pm_arm_68k(PM_ARM_CB_TIME, 0, 0, 0, 0, 0, 0);
}

unsigned long
pm_plat_msec(void)
{
	return pm_arm_68k(PM_ARM_CB_MSEC, 0, 0, 0, 0, 0, 0);
}

int
pm_plat_link_up(void)
{
	return (int)pm_arm_68k(PM_ARM_CB_LINK_UP, 0, 0, 0, 0, 0, 0);
}

unsigned long
pm_plat_entropy(unsigned char *buf, unsigned long len)
{
	return pm_arm_68k(PM_ARM_CB_ENTROPY, A(buf), len, 0, 0, 0, 0);
}

unsigned long
pm_plat_seed_load(unsigned char *buf, unsigned long len)
{
	return pm_arm_68k(PM_ARM_CB_SEED_LOAD, A(buf), len, 0, 0, 0, 0);
}

int
pm_plat_seed_save(const unsigned char *buf, unsigned long len)
{
	return (int)pm_arm_68k(PM_ARM_CB_SEED_SAVE, A(buf), len, 0, 0, 0, 0);
}

long
pm_plat_store_open(const char *name)
{
	return (long)pm_arm_68k(PM_ARM_CB_STORE_OPEN, A(name), 0, 0, 0, 0, 0);
}

void
pm_plat_store_close(long h)
{
	pm_arm_68k(PM_ARM_CB_STORE_CLOSE, A(h), 0, 0, 0, 0, 0);
}

long
pm_plat_store_count(long h)
{
	return (long)pm_arm_68k(PM_ARM_CB_STORE_COUNT, A(h), 0, 0, 0, 0, 0);
}

int
pm_plat_store_get(long h, unsigned long idx, void *buf, unsigned long max,
	unsigned long *len)
{
	unsigned char be[4];
	int err;

	be[0] = be[1] = be[2] = be[3] = 0;
	err = (int)pm_arm_68k(PM_ARM_CB_STORE_GET, A(h), idx, A(buf), max, A(be), 0);
	if (len != 0) {
		*len = ((unsigned long)be[0] << 24) | ((unsigned long)be[1] << 16)
			| ((unsigned long)be[2] << 8) | be[3];
	}
	return err;
}

int
pm_plat_store_put(long h, unsigned long idx, const void *a, unsigned long alen,
	const void *b, unsigned long blen)
{
	return (int)pm_arm_68k(PM_ARM_CB_STORE_PUT, A(h), idx, A(a), alen, A(b), blen);
}

int
pm_plat_store_write(long h, unsigned long idx, unsigned long off,
	const void *data, unsigned long len)
{
	return (int)pm_arm_68k(PM_ARM_CB_STORE_WRITE, A(h), idx, off, A(data), len, 0);
}

int
pm_plat_store_cut(long h, unsigned long n)
{
	return (int)pm_arm_68k(PM_ARM_CB_STORE_CUT, A(h), n, 0, 0, 0, 0);
}

/* The 68k side keeps the count, so both sides' allocations draw on it. */
int
pm_plat_alloc_fails(void)
{
	return (int)pm_arm_68k(PM_ARM_CB_ALLOC_FAILS, 0, 0, 0, 0, 0, 0);
}

/* The engine's hooks (core/pm_eng.h), run by palm/px.c's own. */

void
pm_eng_log(int show, const char *s)
{
	pm_arm_68k(PM_ARM_CB_LOG, (unsigned long)show, A(s), 0, 0, 0, 0);
}

void
pm_eng_stage(const char *s)
{
	pm_arm_68k(PM_ARM_CB_STAGE, A(s), 0, 0, 0, 0, 0);
}

int
pm_eng_alive(int sending, unsigned long bytes)
{
	return (int)pm_arm_68k(PM_ARM_CB_ALIVE, (unsigned long)sending, bytes, 0, 0, 0, 0);
}

unsigned long
pm_eng_net_open(void)
{
	return pm_arm_68k(PM_ARM_CB_NET_OPEN, 0, 0, 0, 0, 0, 0);
}

void
pm_eng_dhe(unsigned long t)
{
	pm_arm_68k(PM_ARM_CB_DHE, t, 0, 0, 0, 0, 0);
}
