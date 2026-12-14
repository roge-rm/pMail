/*
 * First run and settings: the walk-through for a first account, and the
 * accounts list with add, edit and delete, body cap, cache size and
 * clear cache, and the way in to Preferences. Palm forms (ListForm,
 * IntroForm, AccountForm, ServersForm (Details)
 * and dialogs over them) worked by pen or keys: Tab or Down for the next
 * item, Shift-Tab or Up for the one before, Left, Right or Space to change
 * a choice, Enter to go on or press a button, Escape back.
 */
#ifndef SETUP_H
#define SETUP_H

#include <PalmOS.h>

/* The walk-through, for when there are no accounts. */
void setup_first_run(void);

/* Accounts, from the menu. Stops mail and starts it again on leaving. */
void setup_settings(void);

/* Preferences (prefs.c), from the menu, with mail stopped as for Accounts. */
void setup_prefs(void);

/* Leaves Accounts or Preferences for the list. */
void setup_done(void);

/* A key as the setup forms take it: S_ and the character for S_CHAR. */
enum { S_NONE, S_CHAR, S_UP, S_DOWN, S_LEFT, S_RIGHT, S_ENTER, S_ESC, S_TAB,
	S_BTAB, S_BKSP };
int setup_key(EventPtr e, char *ch);

Boolean setup_active(void);

/* True for the forms setup_form_event handles. */
Boolean setup_is_form(UInt16 id);
Boolean setup_form_event(EventPtr e);

/* Called when the main form opens: starts mail again after setup has finished. */
void setup_resume(void);

/* Locked: wipes the passwords and keys setup holds; an edit is dropped. */
void setup_forget(void);

/* Unlocked: true if setup went back to its list (a form change is on its way). */
Boolean setup_unlocked(void);

/* Frees everything, at app exit. */
void setup_stop(void);

#endif
