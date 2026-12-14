/*
 * The progress dialog, see progress.h. Drawn by hand like a modal form,
 * into whatever window is being drawn (the full-screen form), with the
 * screen under it saved and put back.
 */
#include <PalmOS.h>
#include "progress.h"
#include "layout.h"
#include "plat_palm.h"
#include "pm_prog.h"

/* Centred on the Dana, at the bottom like a Palm dialog on a narrow screen. */
#define DLG_W     (LAY_WIDE ? 340 : LAY_W - 10)
#define DLG_H     70
#define DLG_X     ((LAY_W - DLG_W) / 2)
#define DLG_Y     (LAY_WIDE ? 40 : LAY_H - DLG_H - 5)
#define TITLE_H   12
#define LINE_H    11
#define BTN_X     (DLG_X + 6)
#define BTN_Y     (DLG_Y + DLG_H - 16)
#define BTN_W     40
#define BTN_H     12
#define EDGE      3          /* dialogFrame is drawn outside the rectangle */
#define SHOW_MS   500UL

/* Dana keyboard events: chr AS_VIRTUAL_KEY, keyCode an icode. */
#define AS_VIRTUAL_KEY  0x2000
#define ICODE_RETURN    0x40
#define ICODE_ESC       0x48

static int depth;
static Boolean shown, stopped, failed, hidden;
static const char *title;
static const char *stage;
static unsigned long cnt_n, cnt_total;
static UInt32 t0, last_secs;
static WinHandle under;
static Boolean lost_under;   /* the screen under it couldn't be saved */

static int hook(int what, unsigned long n, unsigned long total);

static void
rect(RectangleType *r, Coord x, Coord y, Coord w, Coord h)
{
	r->topLeft.x = x;
	r->topLeft.y = y;
	r->extent.x = w;
	r->extent.y = h;
}

static Boolean
is_escape(WChar c, UInt16 code)
{
	return c == chrEscape || (c == AS_VIRTUAL_KEY && (code & 0xFF) == ICODE_ESC);
}

static Boolean
is_enter(WChar c, UInt16 code)
{
	return c == chrLineFeed || c == chrCarriageReturn
		|| (c == AS_VIRTUAL_KEY && (code & 0xFF) == ICODE_RETURN);
}

static UInt32
elapsed_ms(void)
{
	return (TimGetTicks() - t0) * 1000UL / SysTicksPerSecond();
}

static void
draw_button(const char *label)
{
	RectangleType r;
	Int16 len, w;

	rect(&r, BTN_X, BTN_Y, BTN_W, BTN_H);
	WinEraseRectangle(&r, 0);
	WinDrawRectangleFrame(roundFrame, &r);
	FntSetFont(stdFont);
	len = (Int16)StrLen(label);
	w = FntCharsWidth(label, len);
	WinDrawChars(label, len, (Coord)(BTN_X + (BTN_W - w) / 2), BTN_Y);
}

/* The seconds so far, right of the button row. */
static void
draw_secs(void)
{
	RectangleType r;
	char s[16];
	Int16 len, w;

	rect(&r, DLG_X + DLG_W - 60, BTN_Y, 56, LINE_H);
	WinEraseRectangle(&r, 0);
	if (failed) {
		return;
	}
	StrPrintF(s, "%lu s", (unsigned long)last_secs);
	FntSetFont(stdFont);
	len = (Int16)StrLen(s);
	w = FntCharsWidth(s, len);
	WinDrawChars(s, len, (Coord)(DLG_X + DLG_W - 6 - w), BTN_Y);
}

/* What it's doing and the count, on the first text row. */
static void
draw_stage(void)
{
	RectangleType r;
	char s[80];
	Int16 len;

	rect(&r, DLG_X + 1, DLG_Y + TITLE_H + 3, DLG_W - 2, LINE_H);
	WinEraseRectangle(&r, 0);
	if (stopped) {
		StrCopy(s, "Stopping");
	} else if (stage == NULL) {
		StrCopy(s, "Working");
	} else if (cnt_n > 0 && cnt_total > 0) {
		StrPrintF(s, "%s (%lu of %lu)", stage, cnt_n, cnt_total);
	} else if (cnt_n > 0) {
		StrPrintF(s, "%s (%lu)", stage, cnt_n);
	} else {
		StrNCopy(s, stage, sizeof s - 1);
		s[sizeof s - 1] = 0;
	}
	FntSetFont(stdFont);
	len = (Int16)StrLen(s);
	WinDrawTruncChars(s, len, DLG_X + 6, DLG_Y + TITLE_H + 3, DLG_W - 12);
}

/* Frame, title bar and button, with the screen under it kept first. */
static void
show(void)
{
	RectangleType r;
	FontID old;
	UInt16 err;
	Int16 len, w;

	shown = true;
	rect(&r, DLG_X - EDGE, DLG_Y - EDGE, DLG_W + 2 * EDGE, DLG_H + 2 * EDGE);
	under = WinSaveBits(&r, &err);
	lost_under = under == NULL;
	old = FntSetFont(boldFont);
	rect(&r, DLG_X, DLG_Y, DLG_W, DLG_H);
	WinEraseRectangle(&r, 0);
	WinDrawRectangleFrame(dialogFrame, &r);
	rect(&r, DLG_X, DLG_Y, DLG_W, TITLE_H);
	WinDrawRectangle(&r, 0);
	len = (Int16)StrLen(title);
	w = FntCharsWidth(title, len);
	WinDrawInvertedChars(title, len, (Coord)(DLG_X + (DLG_W - w) / 2), DLG_Y);
	draw_button("Cancel");
	draw_stage();
	draw_secs();
	FntSetFont(old);
}

void
prog_begin(const char *t)
{
	if (depth ++ > 0) {
		return;
	}
	title = t;
	hidden = t == NULL;
	stage = NULL;
	cnt_n = cnt_total = 0;
	shown = stopped = failed = false;
	under = NULL;
	lost_under = false;
	t0 = TimGetTicks();
	last_secs = 0;
	pm_prog_fn = hook;
}

void
prog_end(void)
{
	RectangleType r;

	if (depth == 0 || -- depth > 0) {
		return;
	}
	pm_prog_fn = NULL;
	if (shown) {
		if (under != NULL) {
			WinRestoreBits(under, DLG_X - EDGE, DLG_Y - EDGE);
		} else {
			rect(&r, DLG_X - EDGE, DLG_Y - EDGE, DLG_W + 2 * EDGE, DLG_H + 2 * EDGE);
			WinEraseRectangle(&r, 0);
			if (FrmGetActiveForm() != NULL) {
				FrmUpdateForm(FrmGetActiveFormID(), frmRedrawUpdateCode);
			}
		}
	}
	under = NULL;
	shown = false;
	/* A tap on Cancel mustn't land on the screen below. */
	EvtFlushPenQueue();
}

void
prog_redraw(void)
{
	if (!shown) {
		return;
	}
	if (under != NULL) {
		WinDeleteWindow(under, false);
		under = NULL;
	}
	show();
}

Boolean
prog_shown(void)
{
	return shown;
}

Boolean
prog_busy(void)
{
	return depth > 0;
}

void
prog_stage(const char *what)
{
	FontID old;

	stage = what;
	cnt_n = cnt_total = 0;
	if (shown && !failed) {
		old = FntGetFont();
		draw_stage();
		FntSetFont(old);
	}
	prog_alive();
}

void
prog_count(unsigned long n, unsigned long total)
{
	FontID old;

	cnt_n = n;
	cnt_total = total;
	if (shown && !failed) {
		old = FntGetFont();
		draw_stage();
		FntSetFont(old);
	}
}

/*
 * Only reads the key queue and the pen: running the event loop here
 * would let other work (Frond's console calls, for one) run inside the
 * network calls. A pen tap is seen while it's held, so the waits poll
 * often enough for a short one.
 */
Boolean
prog_alive(void)
{
	SysEventType e;
	RectangleType r;
	FontID old;
	UInt32 secs;
	Int16 x, y;
	Boolean down, was;

	if (depth == 0 || failed) {
		return stopped;
	}
	pm_palm_stir(TimGetTicks());
	was = stopped;
	/*
	 * Keys typed during the work are dropped, so an Escape behind them is
	 * still seen. System keys (power, hard buttons, Menu) stay queued and
	 * end the scan. Not on Palm OS 5: there a navigator key left in the
	 * queue makes EvtDequeueKeyEvent fail with Sys 0505, so only the pen
	 * stops the work.
	 */
	while (!LAY_OS5 && !EvtKeyQueueEmpty() && EvtDequeueKeyEvent(&e, 1) == errNone) {
		if (is_escape(e.data.keyDown.chr, e.data.keyDown.keyCode)) {
			EvtDequeueKeyEvent(&e, 0);
			stopped = true;
			break;
		}
		if ((e.data.keyDown.modifiers & commandKeyMask)
			&& e.data.keyDown.chr >= 0x0100 && e.data.keyDown.chr < AS_VIRTUAL_KEY)
		{
			break;
		}
		EvtDequeueKeyEvent(&e, 0);
	}
	if (shown) {
		EvtGetPen(&x, &y, &down);
		rect(&r, BTN_X, BTN_Y, BTN_W, BTN_H);
		if (down && RctPtInRectangle(x, y, &r)) {
			stopped = true;
		}
	}
	if (hidden) {
		return stopped;
	}
	old = FntGetFont();
	if (!shown && elapsed_ms() >= SHOW_MS) {
		show();
	} else if (shown) {
		secs = elapsed_ms() / 1000UL;
		if (stopped != was) {
			draw_stage();
		}
		if (secs != last_secs) {
			last_secs = secs;
			draw_secs();
		}
	}
	FntSetFont(old);
	return stopped;
}

void
prog_fail(const char *msg)
{
	RectangleType r, b;
	EventType e;
	FontID old;
	const char *p;
	UInt16 n;
	Coord y;

	if (depth == 0 || hidden) {
		return;
	}
	old = FntGetFont();
	if (!shown) {
		show();
	}
	failed = true;
	rect(&r, DLG_X + 1, DLG_Y + TITLE_H + 1, DLG_W - 2, BTN_Y - DLG_Y - TITLE_H - 2);
	WinEraseRectangle(&r, 0);
	draw_secs();
	FntSetFont(stdFont);
	/* The message wrapped at words, as many rows as fit over the button. */
	p = msg;
	for (y = DLG_Y + TITLE_H + 3; *p != 0 && y + LINE_H <= BTN_Y; y += LINE_H) {
		n = FntWordWrap(p, DLG_W - 12);
		if (n == 0) {
			break;
		}
		WinDrawChars(p, (Int16)(p[n - 1] == '\n' ? n - 1 : n), DLG_X + 6, y);
		p += n;
	}
	draw_button("OK");
	FntSetFont(old);

	rect(&b, BTN_X, BTN_Y, BTN_W, BTN_H);
	for (;;) {
		EvtGetEvent(&e, evtWaitForever);
		pm_palm_stir((UInt32)e.eType);
		if (e.eType == keyDownEvent) {
			if (is_enter(e.data.keyDown.chr, e.data.keyDown.keyCode)
				|| is_escape(e.data.keyDown.chr, e.data.keyDown.keyCode)
				|| e.data.keyDown.chr == ' ')
			{
				break;
			}
			if (e.data.keyDown.modifiers & commandKeyMask) {
				SysHandleEvent(&e);
			}
			continue;
		}
		if (e.eType == penUpEvent && RctPtInRectangle(e.screenX, e.screenY, &b)) {
			break;
		}
		if (e.eType == appStopEvent) {
			/* Leaving: let the app's own loop see it too. */
			EvtAddEventToQueue(&e);
			break;
		}
		if (e.eType != penDownEvent && e.eType != penMoveEvent && e.eType != penUpEvent) {
			SysHandleEvent(&e);
		}
	}
}

static int
hook(int what, unsigned long n, unsigned long total)
{
	switch (what) {
	case PM_PROG_CONNECT:
		prog_stage(n ? "Connecting to the server" : "Connecting to Pollen");
		break;
	case PM_PROG_SECURE:
		prog_stage(n == 1 ? "Securing the link, about 8 s" : "Securing the link");
		break;
	case PM_PROG_SERVER:
		prog_stage("Reaching the mail server");
		break;
	case PM_PROG_COUNT:
		prog_count(n, total);
		break;
	default:
		break;
	}
	return prog_alive() ? 1 : 0;
}
