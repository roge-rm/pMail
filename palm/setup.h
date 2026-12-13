/*
 * First run and settings: the walk-through for a first account, and the
 * accounts list with add, edit and delete, body cap, cache size and
 * clear cache. Palm forms (ListForm, IntroForm, AccountForm, ServersForm
 * and dialogs over them) worked by pen or keys: Tab or Down for the next
 * item, Shift-Tab or Up for the one before, Left, Right or Space to change
 * a choice, Enter to go on or press a button, Escape back.
 */
#ifndef SETUP_H
#define SETUP_H

#include <PalmOS.h>

/* The walk-through, for when there are no accounts. */
void setup_first_run(void);

/* Settings, from the list. Stops mail and starts it again on leaving. */
void setup_settings(void);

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
