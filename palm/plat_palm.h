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

/* Add a tick sample (and v) to the entropy pool, e.g. at each event. */
void pm_palm_stir(UInt32 v);

#endif
