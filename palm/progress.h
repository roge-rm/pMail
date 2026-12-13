/*
 * The progress dialog: over the screen while pMail waits on the network,
 * with what it's doing in words, counts where there are some, the
 * seconds so far and Cancel. Escape or the pen on Cancel stops the work
 * (core gets PM_ERR_CANCEL through pm_prog). It shows only once the work
 * has taken half a second. No event loop runs while it's up, only an
 * error waits for OK.
 */
#ifndef PROGRESS_H
#define PROGRESS_H

#include <PalmOS.h>

/*
 * Starts the clock and takes pm_prog_fn; title goes in the dialog's
 * title bar, NULL for none shown (Escape still stops). Calls nest: only
 * the outermost begin and end count.
 */
void prog_begin(const char *title);

/* Takes the dialog down (the screen under it comes back) and lets pm_prog_fn go. */
void prog_end(void);

/* The screen under it was drawn again: keep that and draw the dialog over it. */
void prog_redraw(void);

/* What it's doing now ("Logging in"); clears the count. Kept as a pointer. */
void prog_stage(const char *what);

/* n of total of the stage done, total 0 if not known. */
void prog_count(unsigned long n, unsigned long total);

/* Draws the dialog when due and the seconds; true once the user has stopped it. */
Boolean prog_alive(void);

/* True between prog_begin and prog_end. */
Boolean prog_busy(void);

/* True while the dialog is on screen, so nothing else draws there. */
Boolean prog_shown(void);

/*
 * Shows msg in the dialog with OK and waits for OK, Enter or Escape.
 * Only while busy; the dialog stays until prog_end.
 */
void prog_fail(const char *msg);

#endif
