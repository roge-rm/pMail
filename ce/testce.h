/* Shared by the CE test exe's runner (ce/tests.c) and its libc (ce/testio.c). */
#ifndef TESTCE_H
#define TESTCE_H

/* exit() raises this, with the status as its one argument. */
#define PM_CE_EXIT  0xE0504D01UL

/* printf's output, set by the runner (ce/libc.c). */
extern void (*pm_ce_out)(const char *s, unsigned long len);

/* The exe's folder, no trailing backslash. */
extern unsigned short pm_ce_exe_dir[260];

/* Empties \pMailTest and points the stores and seed into it. */
void pm_ce_test_reset(void);

#endif
