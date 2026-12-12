/*
 * pMail. With an account in the "pMail Accounts" database it opens the
 * message list (mailview.c). With none it runs the step 2c connection test (conntest.c):
 * Connect (or Enter) connects again through the helper, D with TLS on
 * the device, Bench (or B) runs the crypto benchmarks.
 */
#include <PalmOS.h>
#include "pMailRsc.h"
#include "plat_palm.h"
#include "applog.h"
#include "conntest.h"
#include "mailview.h"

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

/* Two tap targets in the title bar, right side. */
#define BTN_Y      1
#define BTN_H      11
#define CONNECT_X  420
#define CONNECT_W  60
#define BENCH_X    490
#define BENCH_W    60

static void
draw_button(const char *label, Coord x, Coord w)
{
	RectangleType r;
	Int16 len;

	r.topLeft.x = x;
	r.topLeft.y = BTN_Y;
	r.extent.x = w;
	r.extent.y = BTN_H;
	WinEraseRectangle(&r, 3);
	WinDrawRectangleFrame(roundFrame, &r);
	FntSetFont(stdFont);
	len = (Int16)StrLen(label);
	WinDrawChars(label, len, (Coord)(x + (w - FntCharsWidth(label, len)) / 2),
		BTN_Y);
}

static void
FormDraw(FormPtr frm)
{
	FrmDrawForm(frm);
	if (mail_active()) {
		mail_draw();
		return;
	}
	draw_button("Connect", CONNECT_X, CONNECT_W);
	draw_button("Bench", BENCH_X, BENCH_W);
}

static Boolean
MainFormHandleEvent(EventPtr e)
{
	FormPtr frm = FrmGetActiveForm();

	switch (e->eType) {
	case frmOpenEvent:
		FormFillScreen(frm);
		FormDraw(frm);
		return true;
	case frmUpdateEvent:
		FormDraw(frm);
		return true;
	case keyDownEvent:
		if (mail_active()) {
			return mail_key(e);
		}
		if (e->data.keyDown.chr == chrLineFeed
			|| e->data.keyDown.chr == chrCarriageReturn)
		{
			conntest_run(false);
			return true;
		}
		if (e->data.keyDown.chr == 'd' || e->data.keyDown.chr == 'D') {
			conntest_run(true);
			return true;
		}
		if (e->data.keyDown.chr == 'b' || e->data.keyDown.chr == 'B') {
			conntest_bench();
			return true;
		}
		return false;
	case penDownEvent:
		if (mail_active()) {
			return mail_pen(e->screenX, e->screenY);
		}
		if (!mail_active() && e->screenY >= BTN_Y && e->screenY < BTN_Y + BTN_H + 2) {
			if (e->screenX >= CONNECT_X && e->screenX < CONNECT_X + CONNECT_W) {
				conntest_run(false);
				return true;
			}
			if (e->screenX >= BENCH_X && e->screenX < BENCH_X + BENCH_W) {
				conntest_bench();
				return true;
			}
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
		FormPtr frm = FrmInitForm(e->data.frmLoad.formID);

		FrmSetActiveForm(frm);
		FrmSetEventHandler(frm, MainFormHandleEvent);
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
	conntest_init();
	pm_palm_status = say;

	FrmGotoForm(MainForm);
	do {
		/* Connect once the form is up, then wait for keys. */
		EvtGetEvent(&e, started ? evtWaitForever : 10);
		pm_palm_stir((UInt32)e.eType);
		if (e.eType == nilEvent && !started && FrmGetActiveForm() != NULL) {
			started = true;
			if (mail_start()) {
				continue;
			}
			conntest_run(false);
#ifdef PM_PALM_BENCH
			/* Test builds: the benchmarks right after, for scripted runs. */
			conntest_bench();
#endif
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

	mail_stop();
	FrmCloseAllForms();
	pm_palm_net_close();
	return 0;
}
