/*
 * Progress and stopping, from core to the app. The app sets pm_prog_fn;
 * core calls pm_prog as a connect goes from stage to stage, with counts
 * as headers or queued changes go, and now and then in long waits and
 * computations (the platform's socket waits call it too). A nonzero
 * return means the user asked to stop: core gives up with PM_ERR_CANCEL.
 * With no pm_prog_fn nothing happens and nothing stops.
 */
#ifndef PM_PROG_H
#define PM_PROG_H

#define PM_PROG_ALIVE    0  /* still working, nothing new to show */
#define PM_PROG_CONNECT  1  /* TCP connect to the helper; n 1 for the server itself */
#define PM_PROG_SECURE   2  /* the handshake starts; n 1 for a full PSK one (X25519), 2 direct TLS */
#define PM_PROG_SERVER   3  /* waiting for the helper to reach the server */
#define PM_PROG_COUNT    4  /* n of total done, total 0 if not known */

extern int (*pm_prog_fn)(int what, unsigned long n, unsigned long total);

/* pm_prog_fn's answer, 0 if there is none. */
int pm_prog(int what, unsigned long n, unsigned long total);

#endif
