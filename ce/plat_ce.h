/* What ce/plat_ce.c adds to pm_plat for the CE app and tests. */
#ifndef PLAT_CE_H
#define PLAT_CE_H

/* Stir an input event into the entropy pool, as the message loop gets it. */
void pm_ce_stir(unsigned long v);

/* Tests only (PM_CE_TEST). pm_prog_fn: pumps messages, stops on Escape. */
int pm_ce_prog(int what, unsigned long n, unsigned long total);

/*
 * Tests only. Moves the record stores' folder and the seed file (ASCII paths,
 * either may be NULL).
 */
void pm_ce_set_dir(const char *dir, const char *seed);

/* Deletes the record store called name, records and folder. It must not be open. */
void pm_ce_store_delete(const char *name);

/*
 * Takes record idx out of open store h, the ones after it moving down by
 * renames, so none is ever there twice. A failure leaves a gap.
 */
int pm_ce_store_remove(long h, unsigned long idx);

/* The record store called name is there (opening one makes it). */
int pm_ce_store_exists(const char *name);

/* The app's HINSTANCE, set by WinMain (CE 2.0 has no GetModuleHandle). */
extern void *pm_ce_inst;

/* Where network messages go ("Looking up ...", "Dial: ..."), NULL for nowhere. */
extern void (*pm_ce_log)(const char *msg);

/*
 * The Remote Networking link. pm_ce_net_open does nothing when a RAS
 * connection is already up (pMail's or one the user started); else it
 * dials entry (a Remote Networking entry name) and waits within timeout_ms
 * (0: no limit), asking pm_prog so Escape stops it. With no entry it
 * returns PM_OK and leaves it to the connect, as a network card has no RAS
 * link. pm_ce_net_close hangs up a link pMail dialled.
 */
int pm_ce_net_open(const char *entry, unsigned long timeout_ms);
void pm_ce_net_close(void);

#define PM_CE_LINK_NONE      0   /* no RAS connection known */
#define PM_CE_LINK_DIALLING  1
#define PM_CE_LINK_UP        2
#define PM_CE_LINK_DOWN      3   /* the one pMail knew has gone */
int pm_ce_link_state(void);

/* The Remote Networking entries, joined by commas into out. Returns how many, -1 on error. */
int pm_ce_ras_entries(char *out, unsigned long max);

/*
 * Tests only. The TAPI lines (modems and the like, the device names RAS takes),
 * joined by commas.
 */
int pm_ce_lines(char *out, unsigned long max);

/*
 * Tests only. Makes (or replaces) a Remote Networking entry: PPP with the
 * server's IP address and DNS, type "modem" or "direct", device a TAPI line
 * name like "Hayes Compatible on COM1". Returns 0 or the RAS error.
 */
int pm_ce_ras_make(const char *entry, const char *type, const char *device,
	const char *phone);

#endif
