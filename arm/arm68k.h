/*
 * Calls from the ARM blob back to the 68k side, set up by pm_arm_entry
 * for the length of one PceNativeCall. arm/plat_arm.c builds pm_plat on
 * them; see the PM_ARM_CB_* calls in pm_arm.h.
 */
#ifndef ARM68K_H
#define ARM68K_H

/* One PM_ARM_CB_* call with its 6 arguments; the 68k function's result. */
unsigned long pm_arm_68k(unsigned long cb, unsigned long a1, unsigned long a2,
	unsigned long a3, unsigned long a4, unsigned long a5, unsigned long a6);

/* The 68k side stops the Palm with msg (PM_ARM_CB_FATAL). */
void pm_arm_fatal(const char *msg) __attribute__((noreturn));

#endif
