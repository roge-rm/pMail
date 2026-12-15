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

/* Presses and lets go of Escape through the system's input (keybd_event). */
void pm_ce_press_escape(void);

/* Sets the clock to t, UTC seconds since 1970. Returns 1 if it took. */
int pm_ce_set_clock(unsigned long t);

/* Prints HKLM\path's values and subkeys. */
void pm_ce_reg_dump(const char *path);

/*
 * Adds a unimodem modem in HKLM\ExtModems\key on a serial port ("COM3:"),
 * DeviceType 1, named friendly. Returns 1 if it took.
 */
int pm_ce_ext_modem(const char *key, const char *port, const char *friendly);

#endif
