/*
 * pMail. With an account in the "pMail Accounts" database it opens the
 * message list (mailview.c); with none it runs the first-run walk-through
 * (setup.c), which settings (S on the list) also uses.
 */
#include <PalmOS.h>
#include "pMailRsc.h"
#include "plat_palm.h"
#include "applog.h"
#include "compose.h"
#include "mailview.h"
#include "setup.h"

static Boolean started;

/* Grows the form to the whole display, 560 x 160 on a Dana with the wTap resource. */
static void
FormFillScreen(FormPtr frm)
{
	RectangleType r;

	r.topLeft.x = 0;
	r.topLeft.y = 0;
	WinGetDisplayExtent(&r.extent.x, &r.extent.y);
	WinSetWindowBounds(FrmGetWindowHandle(frm), &r);
}

static void
FormDraw(FormPtr frm)
{
	FrmDrawForm(frm);
	if (mail_active()) {
		mail_draw();
	}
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

	if (cmd != sysAppLaunchCmdNormalLaunch) {
		return 0;
	}
	stack_paint();
	pm_palm_status = NULL;
	pm_palm_debug_load();

	FrmGotoForm(MainForm);
	do {
		/* Start once the form is up, then wait for keys. */
		EvtGetEvent(&e, started ? evtWaitForever : 10);
		pm_palm_stir((UInt32)e.eType);
		if (e.eType == nilEvent && !started && FrmGetActiveForm() != NULL) {
			started = true;
			if (!mail_start(0)) {
				setup_first_run();
			}
			continue;
		}
		if (SysHandleEvent(&e))
			continue;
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
	pm_palm_net_close();
	return 0;
}
