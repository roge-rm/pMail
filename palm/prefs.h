/*
 * The app-wide settings: the app preferences record (creator 'RMRF', id
 * 0) and Options > Preferences, which shows them with the lock's
 * passphrase, Lock after and Encrypt the cache (kept by lock.c).
 *
 * The record is pm_prefs as it is, version PREFS_VERSION. Fields are only
 * added at the end and 0 is each one's default, so a shorter record from
 * an older version reads with the defaults past its end. Version 1 had
 * list_one and a pad byte.
 */
#ifndef PREFS_H
#define PREFS_H

#include <PalmOS.h>

#define PREFS_ID       0
#define PREFS_VERSION  4

#define PREFS_FONT_NORMAL  0
#define PREFS_FONT_LARGE   1

typedef struct {
	UInt8 list_one;      /* List rows (OS 5): 1 one line, 0 two */
	UInt8 pad;
	UInt8 no_launch;     /* Get mail at launch: 1 off */
	UInt8 no_mark;       /* Mark as read when opened: 1 off */
	UInt8 confirm;       /* Confirm before delete: 1 on */
	UInt8 font;          /* Message font, PREFS_FONT_* */
	UInt8 check_min;     /* Check for mail: minutes, 0 off */
	UInt8 pad2;
	UInt8 action;        /* Action buttons: 0 by device, 1 on, 2 off */
	UInt8 keep_log;      /* Keep a log: 1 on */
} pm_prefs;

extern pm_prefs prefs;

/* At launch, before the layout is measured. */
void prefs_load(void);
void prefs_save(void);

/* Action buttons: on unless the Dana (wide screen) and not turned on. */
Boolean prefs_action_buttons(void);

/* The message view's fonts for the Message font setting. */
FontID prefs_font(void);
FontID prefs_bold(void);

/* Preferences: the form's events (setup.c passes them on, with mail stopped). */
void prefs_open(void);
Boolean prefs_form_event(FormPtr f, EventPtr e);

#endif
