/* What ce/plat_ce.c adds to pm_plat for the CE app and tests. */
#ifndef PLAT_CE_H
#define PLAT_CE_H

/* Stir an input event into the entropy pool, as the message loop gets it. */
void pm_ce_stir(unsigned long v);

/* pm_prog_fn for the app: pumps messages, stops on Escape. */
int pm_ce_prog(int what, unsigned long n, unsigned long total);

/* Moves the record stores' folder and the seed file (ASCII paths, either may be NULL). */
void pm_ce_set_dir(const char *dir, const char *seed);

#endif
