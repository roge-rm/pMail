/*
 * The mail engine's hooks on the Palm: the log, the progress dialog,
 * NetLib and memory. In the 68k build pm_eng calls them; in the OS 5
 * build the blob's calls come back through armlet.c's PM_ARM_CB_* to
 * the same functions. The UI's calls themselves are in px68k.c or
 * pxarm.c, picked by the build.
 */
#include <PalmOS.h>
#include "px.h"
#include "applog.h"
#include "compose.h"
#include "mailview.h"
#include "plat_palm.h"
#include "progress.h"
#include "pm_prog.h"

/* Hooks */

void
pm_eng_log(int show, const char *s)
{
	if (show) {
		say(s);
	} else {
		applog(s);
	}
}

void
pm_eng_stage(const char *s)
{
	prog_stage(s);
}

int
pm_eng_alive(int sending, unsigned long bytes)
{
	pm_palm_stir((UInt32)bytes);
	if (sending) {
		compose_keys();
	}
	return prog_alive() ? 1 : 0;
}

unsigned long
pm_eng_net_open(void)
{
	static Boolean logged;
	Err err;

	err = pm_palm_net_open();
	if (err == errNone && !logged) {
		say_heap("NetLib open");
		logged = true;
	}
	return (unsigned long)err;
}

void
pm_eng_dhe(unsigned long t)
{
	mail_note_dhe(t);
}

void *
pm_eng_mem(unsigned long n)
{
	return pm_palm_new(n);
}

void
pm_eng_mem_free(void *p)
{
	if (p != NULL) {
		MemPtrFree(p);
	}
}


/* Helpers */

Boolean
px_key_ok(const pm_lock_key *key)
{
	UInt8 any;
	int i;

	any = 0;
	for (i = 0; i < 32; i ++) {
		any |= key->key[i];
	}
	return any != 0;
}

void
px_key_wipe(pm_lock_key *key)
{
	MemSet(key, sizeof *key, 0);
}

/* A cache record sealed by pm_lock_rec_seal. */
Boolean
px_rec_sealed(const UInt8 *rec, UInt32 len)
{
	return len >= PM_LOCK_REC_OVERHEAD && rec[0] == PM_LOCK_MARK;
}
