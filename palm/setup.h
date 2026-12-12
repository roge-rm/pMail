/*
 * First run and settings: the walk-through for a first account, and the
 * accounts list with add, edit and delete, body cap, cache size and
 * clear cache. Keys only (Tab or Down for the next field, Enter to go on,
 * Escape back), drawn the way mailview.c draws.
 */
#ifndef SETUP_H
#define SETUP_H

#include <PalmOS.h>

/* The walk-through, for when there are no accounts. */
void setup_first_run(void);

/* Settings, from the list. Stops mail and starts it again on leaving. */
void setup_settings(void);

Boolean setup_active(void);
Boolean setup_key(EventPtr e);
void setup_draw(void);

/* Frees everything, at app exit. */
void setup_stop(void);

#endif
