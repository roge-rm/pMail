/*
 * The pm_plat calls pm_rand needs, for the ARM blob. Nothing in it calls
 * pm_rand yet (pm_lock.c is in for PBKDF2), so these give nothing; they
 * become calls back to the 68k side when all of core/ moves over.
 */
#include "pm_plat.h"

unsigned long
pm_plat_entropy(unsigned char *buf, unsigned long len)
{
	(void)buf;
	(void)len;
	return 0;
}

unsigned long
pm_plat_seed_load(unsigned char *buf, unsigned long len)
{
	(void)buf;
	(void)len;
	return 0;
}

int
pm_plat_seed_save(const unsigned char *buf, unsigned long len)
{
	(void)buf;
	(void)len;
	return PM_ERR_STORE;
}
