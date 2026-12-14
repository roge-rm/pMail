/*
 * Screen layout for the OS 5 build (see layout.h): the display's size and
 * density, the Pen Input Manager's input area, forms sized and laid out
 * again when it goes up or down, the 5-way navigator, and drawing in
 * screen pixels through the High-Density Display calls.
 *
 * The Palm OS 4 headers pMail builds with have none of the OS 5 calls,
 * so they're declared here with their trap and selector numbers.
 */
#include <PalmOS.h>
#include "layout.h"
#include "pMailRsc.h"
#include "applog.h"

/* High-Density Display (Window.h, OS 5) */
#define sysTrapHighDensityDispatch  0xA3EC
#define HDSelectorWinSetCoordinateSystem 8
#define kCoordinatesNative    0
#define kCoordinatesStandard  72
#define HD_TRAP(sel) _SYSTEM_API(_CALL_WITH_SELECTOR)(_SYSTEM_TABLE, sysTrapHighDensityDispatch, sel)

UInt16 WinSetCoordinateSystem(UInt16 coordSys) HD_TRAP(HDSelectorWinSetCoordinateSystem);

/* Pen Input Manager (PenInputMgr.h, OS 5.3) */
#define sysTrapPinsDispatch   0xA470
#define pinCreator            'pins'
#define pinFtrAPIVersion      1
#define pinPINSetInputAreaState    0
#define pinPINSetInputTriggerState 2
#define pinWinSetConstraintsSize   13
#define pinFrmSetDIAPolicyAttr     14
#define pinInputAreaUser      5
#define pinInputTriggerEnabled 0
#define frmDIAPolicyCustom    1
#define PINS_TRAP(sel) _SYSTEM_API(_CALL_WITH_SELECTOR)(_SYSTEM_TABLE, sysTrapPinsDispatch, sel)

Err PINSetInputAreaState(UInt16 state) PINS_TRAP(pinPINSetInputAreaState);
Err PINSetInputTriggerState(UInt16 state) PINS_TRAP(pinPINSetInputTriggerState);
Err WinSetConstraintsSize(WinHandle winH, Coord minH, Coord prefH, Coord maxH,
	Coord minW, Coord prefW, Coord maxW) PINS_TRAP(pinWinSetConstraintsSize);
Err FrmSetDIAPolicyAttr(FormPtr formP, UInt16 diaPolicy) PINS_TRAP(pinFrmSetDIAPolicyAttr);

#define winDisplayChangedEvent 0x4101

/* The 5-way navigator (palmOneNavigator.h, palmOneChars.h, Chars.h) */
#define vchrNavChange     0x0503
#define navBitUp          0x0001
#define navBitDown        0x0002
#define navBitLeft        0x0004
#define navBitRight       0x0008
#define navBitSelect      0x0010
#define navBitsAll        0x001F
#define navChangeUp       0x0100
#define navChangeDown     0x0200
#define navChangeLeft     0x0400
#define navChangeRight    0x0800
#define navChangeSelect   0x1000
#define navChangeBitsAll  0x1F00
#define vchrRockerUp      0x0132
#define vchrRockerDown    0x0133
#define vchrRockerLeft    0x0134
#define vchrRockerRight   0x0135
#define vchrRockerCenter  0x0136

#define PREFS_ID      0      /* the app's preferences, creator 'RMRF' */
#define PREFS_VERSION 1

/* Saved preferences. Fields are only added at the end; a shorter record keeps the defaults past it. */
typedef struct {
	UInt8 list_one;      /* List rows: 1 for one line, 0 (the default) for two */
	UInt8 pad;
} lay_prefs;

#define FORM_H    160        /* the forms in the .rcp are laid out for 160 x 160 */
#define BOTTOM    24         /* objects this close to the bottom move with it */

lay_t lay;

static UInt16
nat(void)
{
	return lay.hd ? WinSetCoordinateSystem(kCoordinatesNative) : 0;
}

static void
std(UInt16 old)
{
	if (lay.hd) {
		WinSetCoordinateSystem(old);
	}
}

/* The display's size and the numbers that follow from it. */
static void
measure(void)
{
	Coord nw, nh;
	UInt16 old;
	FontID font;
	Int16 date;

	WinGetDisplayExtent(&lay.w, &lay.h);
	lay.s = 1;
	font = FntSetFont(stdFont);
	lay.row_h = FntLineHeight();
	if (lay.hd) {
		old = WinSetCoordinateSystem(kCoordinatesNative);
		WinGetDisplayExtent(&nw, &nh);
		if (lay.w > 0 && nw >= 2 * lay.w) {
			lay.s = (Coord)(nw / lay.w);
		}
		lay.row_h = FntLineHeight();
		FntSetFont(boldFont);
		date = FntCharsWidth("30 Dec", 6);
		WinSetCoordinateSystem(old);
	} else {
		FntSetFont(boldFont);
		date = FntCharsWidth("30 Dec", 6);
	}
	FntSetFont(font);
	/* From, subject and the date (day and month this year, else the year) across the row. */
	lay.w_date = (Coord)(date + 2 * lay.s);
	lay.col_from = (Coord)(10 * lay.s);
	lay.w_from = (Coord)((lay.w * lay.s - lay.col_from - lay.w_date - 6 * lay.s) * 2 / 5);
	lay.col_subj = (Coord)(lay.col_from + lay.w_from + 3 * lay.s);
	lay.w_subj = (Coord)(lay.w * lay.s - lay.col_subj - lay.w_date - 6 * lay.s);
	/* Two lines: from and the date, then the subject, a gap and the separator. */
	lay.list_h = lay.two ? (Coord)(2 * lay.row_h + 2 * lay.s) : lay.row_h;
}

static void
prefs_get(lay_prefs *p)
{
	UInt16 size;

	MemSet(p, sizeof *p, 0);
	size = sizeof *p;
	if (PrefGetAppPreferences('RMRF', PREFS_ID, p, &size, true) == noPreferenceFound) {
		MemSet(p, sizeof *p, 0);
	}
}

void
lay_two_set(Boolean two)
{
	lay_prefs p;

	if (two == lay.two) {
		return;
	}
	prefs_get(&p);
	p.list_one = two ? 0 : 1;
	PrefSetAppPreferences('RMRF', PREFS_ID, PREFS_VERSION, &p, sizeof p, true);
	lay.two = two;
	measure();
}

void
lay_init(void)
{
	UInt32 v;
	lay_prefs p;

	lay.hd = FtrGet(sysFtrCreator, sysFtrNumWinVersion, &v) == errNone && v >= 4;
	lay.pins = FtrGet(pinCreator, pinFtrAPIVersion, &v) == errNone;
	prefs_get(&p);
	lay.two = p.list_one == 0;
	measure();
}

/* The form's list or body field, which takes the room the display gains. */
static UInt16
stretch_of(FormPtr f)
{
	static const UInt16 ids[] = { LstLabels, LstAccounts, FldBody };
	UInt16 i, idx;

	for (i = 0; i < sizeof ids / sizeof ids[0]; i ++) {
		idx = FrmGetObjectIndex(f, ids[i]);
		if (idx != frmInvalidObjectId) {
			return idx;
		}
	}
	return frmInvalidObjectId;
}

/* The form to the display: the bottom rows move down by the height gained, the list or body grows. */
static void
fit(FormPtr f)
{
	WinHandle win;
	RectangleType b, r;
	UInt16 i, n, st;
	Coord dy, anchor;
	FontID font;

	win = FrmGetWindowHandle(f);
	WinGetBounds(win, &b);
	dy = (Coord)(lay.h - b.extent.y);
	if (dy == 0 && b.extent.x == lay.w) {
		return;
	}
	st = stretch_of(f);
	if (st != frmInvalidObjectId) {
		FrmGetObjectBounds(f, st, &r);
		anchor = (Coord)(r.topLeft.y + r.extent.y);
	} else {
		anchor = (Coord)(b.extent.y - BOTTOM);
	}
	n = FrmGetNumberOfObjects(f);
	for (i = 0; i < n; i ++) {
		if (FrmGetObjectType(f, i) == frmTitleObj) {
			continue;
		}
		FrmGetObjectBounds(f, i, &r);
		if (i == st) {
			r.extent.y = (Coord)(r.extent.y + dy);
			if (FrmGetObjectType(f, i) == frmListObj) {
				font = FntSetFont(stdFont);
				LstSetHeight((ListPtr)FrmGetObjectPtr(f, i), (Int16)(r.extent.y / FntLineHeight()));
				FntSetFont(font);
			} else {
				FldSetBounds((FieldPtr)FrmGetObjectPtr(f, i), &r);
				FldRecalculateField((FieldPtr)FrmGetObjectPtr(f, i), false);
			}
		} else if (r.topLeft.y >= anchor) {
			FrmSetObjectPosition(f, i, r.topLeft.x, (Coord)(r.topLeft.y + dy));
		}
	}
	b.topLeft.x = 0;
	b.topLeft.y = 0;
	b.extent.x = lay.w;
	b.extent.y = lay.h;
	WinSetWindowBounds(win, &b);
}

/* The input area can go up and down over this form, and the form takes what's left. */
static void
dia_policy(FormPtr f, Boolean full)
{
	if (!lay.pins) {
		return;
	}
	FrmSetDIAPolicyAttr(f, frmDIAPolicyCustom);
	PINSetInputTriggerState(pinInputTriggerEnabled);
	if (full) {
		WinSetConstraintsSize(FrmGetWindowHandle(f), FORM_H, 225, 225, 160, 160, 160);
		PINSetInputAreaState(pinInputAreaUser);
	}
}

void
lay_fill(FormPtr f)
{
	char s[80];

	dia_policy(f, true);
	measure();
	fit(f);
	StrPrintF(s, "Form %lu: %ld x %ld, scale %ld, row %ld, input area %s",
		(unsigned long)FrmGetFormId(f), (long)lay.w, (long)lay.h, (long)lay.s,
		(long)lay.row_h, lay.pins ? "yes" : "no");
	applog(s);
}

Boolean
lay_changed(EventPtr e)
{
	FormPtr f;
	char s[48];

	if ((UInt16)e->eType != winDisplayChangedEvent) {
		return false;
	}
	measure();
	StrPrintF(s, "Display now %ld x %ld", (long)lay.w, (long)lay.h);
	applog(s);
	f = FrmGetActiveForm();
	if (f != NULL) {
		fit(f);
		WinSetDrawWindow(FrmGetWindowHandle(f));
		WinEraseWindow();
		FrmUpdateForm(FrmGetFormId(f), frmRedrawUpdateCode);
	}
	return true;
}

void
lay_dialog(FormPtr f)
{
	WinHandle win;
	RectangleType b;

	dia_policy(f, false);
	measure();
	if (lay.h == FORM_H) {
		return;
	}
	/* Dialogs sit at the bottom of the 160-high form; keep them at the bottom. */
	win = FrmGetWindowHandle(f);
	WinGetBounds(win, &b);
	b.topLeft.y = (Coord)(b.topLeft.y + lay.h - FORM_H);
	WinSetWindowBounds(win, &b);
}

int
lay_nav(EventPtr e)
{
	WChar c;
	UInt16 k, held;

	c = e->data.keyDown.chr;
	k = (UInt16)(e->data.keyDown.keyCode & (navBitsAll | navChangeBitsAll));
	if ((e->data.keyDown.modifiers & commandKeyMask) && c >= vchrRockerUp && c <= vchrRockerCenter) {
		return c == vchrRockerUp ? NAV_UP : c == vchrRockerDown ? NAV_DOWN
			: c == vchrRockerLeft ? NAV_LEFT : c == vchrRockerRight ? NAV_RIGHT : NAV_SELECT;
	}
	if (c != vchrPageUp && c != vchrPageDown && c != vchrNavChange) {
		return NAV_NONE;
	}
	if (c != vchrNavChange) {
		/* Up and down are page keys from the navigator, also on the T|X with no navigator bits. */
		if (!(e->data.keyDown.modifiers & commandKeyMask)) {
			return NAV_NONE;   /* page keys from a keyboard */
		}
		return c == vchrPageUp ? NAV_UP : NAV_DOWN;
	}
	if (k == 0) {
		return NAV_OTHER;
	}
	/* Select counts when it comes up, the directions when they go down or repeat. */
	if (k == navChangeSelect && !(e->data.keyDown.modifiers & autoRepeatKeyMask)) {
		return NAV_SELECT;
	}
	held = (e->data.keyDown.modifiers & autoRepeatKeyMask) ? k
		: (UInt16)(k & (k >> 8));
	switch (held & navBitsAll) {
	case navBitUp:
		return NAV_UP;
	case navBitDown:
		return NAV_DOWN;
	case navBitLeft:
		return NAV_LEFT;
	case navBitRight:
		return NAV_RIGHT;
	default:
		return NAV_OTHER;
	}
}

/* Drawing in row units */

void
lay_chars(const Char *s, Int16 n, Coord x, Coord y)
{
	UInt16 o = nat();

	WinDrawChars(s, n, x, y);
	std(o);
}

void
lay_trunc(const Char *s, Int16 n, Coord x, Coord y, Coord w)
{
	UInt16 o = nat();

	WinDrawTruncChars(s, n, x, y, w);
	std(o);
}

void
lay_char(WChar c, Coord x, Coord y)
{
	UInt16 o = nat();

	WinDrawChar(c, x, y);
	std(o);
}

void
lay_erase(RectangleType *r)
{
	UInt16 o = nat();

	WinEraseRectangle(r, 0);
	std(o);
}

void
lay_invert(RectangleType *r)
{
	UInt16 o = nat();

	WinInvertRectangle(r, 0);
	std(o);
}

void
lay_sep(Coord x1, Coord x2, Coord y)
{
	UInt16 o;
	RGBColorType grey;

	grey.index = 0;
	grey.r = grey.g = grey.b = 0xCC;
	WinPushDrawState();
	WinSetForeColor(WinRGBToIndex(&grey));
	o = nat();
	WinDrawLine(x1, y, x2, y);
	std(o);
	WinPopDrawState();
}

void
lay_scroll(RectangleType *r, WinDirectionType dir, Coord by, RectangleType *v)
{
	UInt16 o = nat();

	WinScrollRectangle(r, dir, by, v);
	std(o);
}

Int16
lay_width(const Char *s, Int16 n)
{
	UInt16 o = nat();
	Int16 w;

	w = FntCharsWidth(s, n);
	std(o);
	return w;
}

UInt16
lay_wrap(const Char *s, UInt16 w)
{
	UInt16 o = nat();
	UInt16 n;

	n = FntWordWrap(s, w);
	std(o);
	return n;
}

