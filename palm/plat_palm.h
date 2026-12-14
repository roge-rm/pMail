/* Palm-only parts of the platform layer, for palm/main.c. */
#ifndef PLAT_PALM_H
#define PLAT_PALM_H

#include <PalmOS.h>

/* NetLib's refnum, set by pm_palm_net_open. */
extern UInt16 pm_palm_netref;

/* Called with progress lines ("Looking up ...") if set. */
extern void (*pm_palm_status)(const char *msg);

/* Find and open NetLib. Close it only when the app exits. */
Err pm_palm_net_open(void);
void pm_palm_net_close(void);

/* How long pm_plat_close lets NetLibSocketClose wait, 5000 ms usually. */
extern UInt32 pm_palm_close_ms;

/*
 * When not 0, pm_plat_close sends its FIN first and reads until the far
 * end's FIN, this many ms at most, before the close (for a sleep).
 */
extern UInt32 pm_palm_drain_ms;

/* Add a tick sample (and v) to the entropy pool, e.g. at each event. */
void pm_palm_stir(UInt32 v);

/*
 * MemPtrNew, MemHandleNew and MemHandleResize, which fail when the low
 * memory test switch (pm_plat_fail_after) says so.
 */
MemPtr pm_palm_new(UInt32 size);
MemHandle pm_palm_hnew(UInt32 size);
Err pm_palm_hresize(MemHandle h, UInt32 size);
MemHandle pm_palm_newrec(DmOpenRef db, UInt16 *at, UInt32 size);  /* DmNewRecord */

/*
 * Test settings from a "pMail Debug" database, if there is one (only
 * tests make it): record 0 is "pMD1", then the NOOP idle time in seconds
 * (0 for the usual) and pm_plat_fail_after (-1 off), 32 bits each, high
 * byte first, then an optional byte of flags, an optional byte that
 * makes the idle lock count seconds in place of minutes and one that does
 * the same for Check for mail (each the seconds a minute counts as).
 * True if it was read.
 */
#define PM_PALM_DEBUG_DB  "pMail Debug"
#define PM_PALM_DEBUG_DRAW 1   /* Z times the drawing and redraws the screen whole */
#define PM_PALM_DEBUG_IDLE 2   /* leave the interfaces' idle timeout as it is */
extern UInt32 pm_palm_idle_ms;
extern UInt8 pm_palm_debug_flags;
extern UInt8 pm_palm_debug_lock_secs;
extern UInt8 pm_palm_debug_check_secs;
Boolean pm_palm_debug_load(void);

#endif
