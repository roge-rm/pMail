/*
 * pMail. With an account in the "pMail Accounts" database it opens the
 * message list (mailview.c); with none it runs the first-run walk-through
 * (setup.c), which settings (on the menu) also uses.
 */
#include <PalmOS.h>
#include "pMailRsc.h"
#include "plat_palm.h"
#include "applog.h"
#include "compose.h"
#include "cryptocheck.h"
#include "layout.h"
#include "lock.h"
#include "mailview.h"
#include "mailview_int.h"
#include "prefs.h"
#include "px.h"
#include "setup.h"

static Boolean started;

/* Grows the form to the whole display (layout.h): 560 x 160 on a Dana, the room above the input area on OS 5. */
static void
FormFillScreen(FormPtr frm)
{
	lay_fill(frm);
}

/* mailview.c draws the form itself, with the title and buttons for its screen. */
static void
FormDraw(FormPtr frm)
{
	if (mail_active()) {
		mail_draw();
	} else {
		FrmDrawForm(frm);
	}
}

static Boolean MainFormHandleEvent(EventPtr e);

void
form_swap(UInt16 id)
{
	FormPtr old, f;

	old = FrmGetActiveForm();
	f = FrmInitForm(id);
	FrmSetActiveForm(f);
	FrmSetEventHandler(f, id == LabelsForm ? labels_form_event : MainFormHandleEvent);
	if (old != NULL) {
		FrmDeleteForm(old);
	}
	FormFillScreen(f);
}

static Boolean
MainFormHandleEvent(EventPtr e)
{
	FormPtr frm = FrmGetActiveForm();

	switch (e->eType) {
	case frmOpenEvent:
		FormFillScreen(frm);
		FormDraw(frm);
		setup_resume();
		return true;
	case frmUpdateEvent:
		FormDraw(frm);
		return true;
	case keyDownEvent:
		if (mail_active()) {
			return mail_key(e);
		}
		return false;
	case penDownEvent:
		if (mail_active()) {
			return mail_pen(e->screenX, e->screenY);
		}
		return false;
	case ctlSelectEvent:
		return mail_active() && mail_cmd(e->data.ctlSelect.controlID);
	case ctlRepeatEvent:
		/* False so the scroll arrow keeps repeating. */
		if (mail_active()) {
			mail_cmd(e->data.ctlRepeat.controlID);
		}
		return false;
	case menuEvent:
		MenuEraseStatus(0);
		return mail_active() && mail_cmd(e->data.menu.itemID);
	case menuCmdBarOpenEvent:
		/* Not handled, so the system adds its own buttons after ours. */
		if (mail_active()) {
			mail_cmdbar();
		}
		return false;
	case menuOpenEvent:
		if (mail_active()) {
			mail_menu_open();
		}
		return true;
	default:
		return false;
	}
}

static Boolean
AppHandleEvent(EventPtr e)
{
	if (e->eType == frmLoadEvent) {
		UInt16 id = e->data.frmLoad.formID;
		FormPtr frm = FrmInitForm(id);

		FrmSetActiveForm(frm);
		FrmSetEventHandler(frm, id == ComposeForm ? compose_form_event
			: setup_is_form(id) ? setup_form_event : MainFormHandleEvent);
		return true;
	}
	return false;
}

UInt32
PilotMain(UInt16 cmd, void *params, UInt16 flags)
{
	EventType e;
	Err err;
	UInt16 alert;

	if (cmd != sysAppLaunchCmdNormalLaunch) {
		return 0;
	}
	alert = px_device_alert();
	if (alert != 0) {
#ifdef PM_LOWRES
		if (alert != PX_ALERT_SHOWN)
#endif
		FrmAlert(alert);
		return 0;
	}
	stack_paint();
	pm_palm_status = NULL;
	applog_test = pm_palm_debug_load();
#ifdef PM_CRYPTO_CHECK
	applog_open();
	cryptocheck_run();
#endif

	prefs_load();
	/* With Keep a log off this deletes any log left from before. */
	applog_open();
	lay_init();

	/* The OS 5 build runs only where its ARM blob can. */
	if (!px_init()) {
		px_quit();
		FrmAlert(NeedOS5Alert);
		lay_stop();
		return 0;
	}

	/* With a passphrase set, nothing shows until it's typed. */
	lock_init();
	if (!lock_due() || lock_run()) {
		FrmGotoForm(MainForm);
	}
	do {
		/* After a sleep or the idle time the lock form comes first; false means pMail is being left. */
		lock_idle_check();
		if (lock_due()) {
			lock_run();
		}
		/* Start once the form is up, then wait for keys. */
		EvtGetEvent(&e, lock_idle_wait(started ? mail_wait() : 10));
		pm_palm_stir((UInt32)e.eType);
		if (e.eType == keyDownEvent || e.eType == penDownEvent) {
			lock_input();
		}
		if (e.eType == nilEvent && started) {
			mail_tick();
		}
		if (e.eType == nilEvent && !started && FrmGetActiveForm() != NULL) {
			started = true;
			if (!mail_start(0)) {
				setup_first_run();
			}
			lock_log();
			continue;
		}
		/* The keyboard on a password field goes to the form, which keeps the text out of the field. */
		if (lay_kbd_secret(&e)) {
			FrmDispatchEvent(&e);
			continue;
		}
		if (SysHandleEvent(&e))
			continue;
		/* The input area went up or down: the form is laid out again and redrawn. */
		if (lay_changed(&e))
			continue;
		/* The menu as it applies now (menuOpenEvent only comes for a new menu bar). */
		if (e.eType == keyDownEvent && e.data.keyDown.chr == vchrMenu
			&& (e.data.keyDown.modifiers & commandKeyMask) && mail_active()
			&& FrmGetActiveForm() != NULL
			&& (FrmGetActiveFormID() == MainForm || FrmGetActiveFormID() == LabelsForm))
		{
			mail_menu_open();
		}
		if (MenuHandleEvent(0, &e, &err))
			continue;
		if (AppHandleEvent(&e))
			continue;
		FrmDispatchEvent(&e);
	} while (e.eType != appStopEvent);

	/* Compose's close saves a draft, which needs the account, so forms close first. */
	FrmCloseAllForms();
	setup_stop();
	compose_stop();
	mail_stop();
	lock_stop();
	px_quit();   /* the blob's chunk has no owner, so it goes on every way out */
	pm_palm_net_close();
	lay_stop();
	return 0;
}
