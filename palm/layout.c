/*
 * Screen layout for the OS 5 and 160 x 160 68k builds (see layout.h): the display's size and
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
#include "prefs.h"
#include "px.h"
#ifdef PM_LOWRES
#include "sonyhr.h"
#endif

/* WinGetBounds is 4.0; the 68k build runs on 3.5 too. */
#ifdef PM_ARM
#define win_bounds WinGetBounds
#else
#define win_bounds px_win_bounds
#endif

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

#define FORM_H    160        /* the forms in the .rcp are laid out for 160 x 160 */
#define BOTTOM    24         /* objects this close to the bottom move with it */

lay_t lay;

#ifdef PM_LOWRES
/*
 * Sony's HR library on 68k Cliés: the screen at 320 x 320, forms still in
 * standard pixels (Sony doubles them), row units drawn through the HR calls
 * with Sony's hi-res fonts (stdFont + 8 and so on) and measured in them.
 */
static UInt16 sony_ref;
static Boolean sony_on, sony_loaded, sony_open, sony_mode;
static UInt32 sony_w, sony_h, sony_depth;
static Boolean sony_colour;

static void
sony_stop(void)
{
	Err err = errNone;

	if (sony_mode) {
		HRWinScreenMode(sony_ref, winScreenModeSet, &sony_w, &sony_h, &sony_depth, &sony_colour);
	}
	if (sony_open) {
		err = HRClose(sony_ref);
	}
	if (sony_loaded && err == errNone) {
		SysLibRemove(sony_ref);
	}
	sony_on = sony_loaded = sony_open = sony_mode = false;
}

void
lay_stop(void)
{
	sony_stop();
	px_screen_restore();
}

static void
sony_init(void)
{
	UInt16 version;
	UInt32 w = 320, h = 320;
	char s[48];

	if (lay.hd) {
		return;
	}
	if (SysLibFind(sonyHRLibName, &sony_ref) != errNone) {
		if (SysLibLoad(sonyHRLibType, sonyHRLibCreator, &sony_ref) != errNone) {
			return;
		}
		sony_loaded = true;
	}
	if (HROpen(sony_ref) != errNone) {
		sony_stop();
		return;
	}
	sony_open = true;
	if (HRGetAPIVersion(sony_ref, &version) != errNone || version == 0
		|| HRWinScreenMode(sony_ref, winScreenModeGet, &sony_w, &sony_h, &sony_depth, &sony_colour) != errNone) {
		sony_stop();
		return;
	}
	if (HRWinScreenMode(sony_ref, winScreenModeSet, &w, &h, NULL, NULL) != errNone) {
		sony_stop();
		return;
	}
	sony_mode = true;
	sony_on = true;
	StrPrintF(s, "Sony HR %lx: 320 x 320", (unsigned long)version);
	applog(s);
}
#endif

static UInt16
nat(void)
{
#ifdef PM_LOWRES
	if (sony_on) {
		FontID f = FntGetFont();

		if (f < hrFontOffset) {
			HRFntSetFont(sony_ref, (FontID)(f + hrFontOffset));
		}
		return f;
	}
#endif
	return lay.hd ? WinSetCoordinateSystem(kCoordinatesNative) : 0;
}

static void
std(UInt16 old)
{
#ifdef PM_LOWRES
	if (sony_on) {
		FntSetFont((FontID)old);
		return;
	}
#endif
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
	Int16 date, num;

	WinGetDisplayExtent(&lay.w, &lay.h);
	lay.s = 1;
	font = FntSetFont(stdFont);
	lay.row_h = FntLineHeight();
#ifdef PM_LOWRES
	if (sony_on) {
		HRWinGetDisplayExtent(sony_ref, &nw, &nh);
		if (lay.w > 0 && nw >= 2 * lay.w) {
			lay.s = (Coord)(nw / lay.w);
		}
		old = nat();
		lay.row_h = FntLineHeight();
		std(old);
		FntSetFont(boldFont);
		old = nat();
		date = FntCharsWidth("30 Dec", 6);
		num = FntCharsWidth("30/12/26", 8);
		std(old);
	} else
#endif
	if (lay.hd) {
		old = WinSetCoordinateSystem(kCoordinatesNative);
		WinGetDisplayExtent(&nw, &nh);
		if (lay.w > 0 && nw >= 2 * lay.w) {
			lay.s = (Coord)(nw / lay.w);
		}
		lay.row_h = FntLineHeight();
		FntSetFont(boldFont);
		date = FntCharsWidth("30 Dec", 6);
		num = FntCharsWidth("30/12/26", 8);
		WinSetCoordinateSystem(old);
	} else {
		FntSetFont(boldFont);
		date = FntCharsWidth("30 Dec", 6);
		num = FntCharsWidth("30/12/26", 8);
	}
	FntSetFont(font);
	/* From, subject and the date (in the Palm's date format, the year only for other years) across the row. */
	lay.w_date = (Coord)((num > date ? num : date) + 2 * lay.s);
	lay.col_from = (Coord)(10 * lay.s);
	lay.w_from = (Coord)((lay.w * lay.s - lay.col_from - lay.w_date - 6 * lay.s) * 2 / 5);
	lay.col_subj = (Coord)(lay.col_from + lay.w_from + 3 * lay.s);
	lay.w_subj = (Coord)(lay.w * lay.s - lay.col_subj - lay.w_date - 6 * lay.s);
	/* Two lines: from and the date, then the subject, a gap and the separator. */
	lay.list_h = lay.two ? (Coord)(2 * lay.row_h + 2 * lay.s) : lay.row_h;
}

void
lay_two_set(Boolean two)
{
	if (two == lay.two) {
		return;
	}
	lay.two = two;
	measure();
}

void
lay_init(void)
{
	UInt32 v;

	lay.hd = FtrGet(sysFtrCreator, sysFtrNumWinVersion, &v) == errNone && v >= 4;
	lay.pins = FtrGet(pinCreator, pinFtrAPIVersion, &v) == errNone;
	lay.two = prefs.list_one == 0;
#ifdef PM_LOWRES
	sony_init();
#endif
	measure();
}

Coord
lay_line_h(void)
{
	UInt16 old;
	Coord h;

	old = nat();
	h = FntLineHeight();
	std(old);
	return h;
}

/* The form's list or body field, which takes the room the display gains. */
static UInt16
stretch_of(FormPtr f)
{
	static const UInt16 ids[] = { LstLabels, LstAccounts, FldBody };
	UInt16 i, idx;

	for (i = 0; i < sizeof ids / sizeof ids[0]; i ++) {
		idx = px_obj_index(f, ids[i]);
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
	win_bounds(win, &b);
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
	win_bounds(win, &b);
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

#ifdef PM_LOWRES
	if (sony_on) {
		HRWinDrawChars(sony_ref, s, n, x, y);
		std(o);
		return;
	}
#endif
	WinDrawChars(s, n, x, y);
	std(o);
}

void
lay_trunc(const Char *s, Int16 n, Coord x, Coord y, Coord w)
{
	UInt16 o = nat();

#ifdef PM_LOWRES
	if (sony_on) {
		/* No HR WinDrawTruncChars: as much as fits, then an ellipsis. */
		Char e = (Char)chrEllipsis;
		Int16 k;

		if (w <= 0) {
			std(o);
			return;
		}
		if (FntCharsWidth(s, n) <= w) {
			HRWinDrawChars(sony_ref, s, n, x, y);
		} else {
			k = (Int16)FntWidthToOffset(s, (UInt16)n, (Int16)(w - FntCharWidth(e)), NULL, NULL);
			HRWinDrawChars(sony_ref, s, k, x, y);
			HRWinDrawChars(sony_ref, &e, 1, (Coord)(x + FntCharsWidth(s, k)), y);
		}
		std(o);
		return;
	}
#endif
	WinDrawTruncChars(s, n, x, y, w);
	std(o);
}

void
lay_char(WChar c, Coord x, Coord y)
{
	UInt16 o = nat();

#ifdef PM_LOWRES
	if (sony_on) {
		Char ch = (Char)c;

		HRWinDrawChars(sony_ref, &ch, 1, x, y);
		std(o);
		return;
	}
#endif
	WinDrawChar(c, x, y);
	std(o);
}

void
lay_erase(RectangleType *r)
{
	UInt16 o = nat();

#ifdef PM_LOWRES
	if (sony_on) {
		HRWinEraseRectangle(sony_ref, r, 0);
		std(o);
		return;
	}
#endif
	WinEraseRectangle(r, 0);
	std(o);
}

void
lay_invert(RectangleType *r)
{
	UInt16 o = nat();

#ifdef PM_LOWRES
	if (sony_on) {
		HRWinInvertRectangle(sony_ref, r, 0);
		std(o);
		return;
	}
#endif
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
#ifdef PM_LOWRES
	if (sony_on) {
		HRWinDrawLine(sony_ref, x1, y, x2, y);
	} else
#endif
	WinDrawLine(x1, y, x2, y);
	std(o);
	WinPopDrawState();
}

void
lay_scroll(RectangleType *r, WinDirectionType dir, Coord by, RectangleType *v)
{
	UInt16 o = nat();

#ifdef PM_LOWRES
	if (sony_on) {
		HRWinScrollRectangle(sony_ref, r, dir, by, v);
		std(o);
		return;
	}
#endif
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

#if defined(PM_LOWRES) || defined(PM_ARM)

Boolean
lay_kbd_key(EventPtr e)
{
	WChar c = e->data.keyDown.chr;

	return e->eType == keyDownEvent && (e->data.keyDown.modifiers & commandKeyMask)
		&& (c == vchrKeyboard || c == vchrKeyboardAlpha || c == vchrKeyboardNumeric);
}

Boolean
lay_kbd_secret(EventPtr e)
{
	FormPtr f;
	UInt16 i, id;

	if (!lay_kbd_key(e) || (f = FrmGetActiveForm()) == NULL || (i = FrmGetFocus(f)) == noFocus) {
		return false;
	}
	id = FrmGetObjectId(f, i);
	return id == FldPass || id == FldPass1 || id == FldPass2 || id == FldPass3;
}

/*
 * The secret goes in a text handle sized for max characters up front, so the
 * field never resizes it during the dialog and leaves no clear copy in freed
 * heap; the handle is wiped before it's freed.
 */
void
lay_secret_kbd(FieldPtr fp, char *secret, UInt16 max, EventPtr e)
{
	MemHandle h, old;
	char *p;
	UInt16 n, len, keep;

	h = MemHandleNew(max + 1);
	if (h == NULL) {
		return;
	}
	p = MemHandleLock(h);
	MemSet(p, max + 1, 0);
	StrNCopy(p, secret, max);
	MemHandleUnlock(h);
	old = FldGetTextHandle(fp);
	FldSetTextHandle(fp, NULL);
	if (old != NULL) {
		MemHandleFree(old);   /* stars only */
	}
	keep = FldGetMaxChars(fp);
	FldSetMaxChars(fp, max);
	FldSetTextHandle(fp, h);
	SysKeyboardDialog(e->data.keyDown.chr == vchrKeyboardNumeric ? kbdNumbersAndPunc : kbdAlpha);
	len = FldGetTextLength(fp);
	h = FldGetTextHandle(fp);
	FldSetTextHandle(fp, NULL);
	FldSetMaxChars(fp, keep);
	n = 0;
	if (h != NULL) {
		p = MemHandleLock(h);
		for (n = 0; n < len && n < max; n ++) {
			secret[n] = p[n];
		}
		MemSet(p, (Int32)MemHandleSize(h), 0);   /* the clear text goes from the field */
		MemHandleUnlock(h);
		MemHandleFree(h);
	}
	secret[n] = 0;
	FldEraseField(fp);
	FldDrawField(fp);
	for (len = 0; len < n; len ++) {
		FldInsert(fp, "*", 1);
	}
}

#endif

