/*
 * The ARM blob on Palm OS 5 (builds with -DPM_ARM): armlet_load copies
 * it out of the app's 'armc' resources into one heap chunk, relocates it
 * and leaves it there until armlet_free; armlet_call runs one op in it
 * through PceNativeCall. On a 68k Palm armlet_load says no and nothing
 * else may be called.
 */
#ifndef ARMLET_H
#define ARMLET_H

#include <PalmOS.h>
#include "pm_arm.h"

/* True on a Palm that runs ARM code (PACE, Palm OS 5 and later). */
Boolean armlet_have(void);

/* 0, or a Palm OS error (memErrNotEnoughSpace, dmErrResourceNotFound, etc.). */
Err armlet_load(void);
void armlet_free(void);

/* Sizes of the loaded blob, for the log. */
UInt32 armlet_image(void);
UInt32 armlet_bss(void);
UInt32 armlet_relocs(void);
UInt16 armlet_pieces(void);

/* 1 if the caches were cleaned after loading, 0 in user mode (not done), 2 without 'armf'. */
UInt32 armlet_flushed(void);
UInt32 armlet_base(void);   /* the image's address, for the log */

/* Runs op with up to PM_ARM_ARGS arguments; prog is a pm_prog-style 68k function or NULL. */
UInt32 armlet_call(UInt32 op, const UInt32 *args, UInt16 nargs,
	int (*prog)(int what, unsigned long n, unsigned long total));

#endif
