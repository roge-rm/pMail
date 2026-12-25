/*
 * The app preferences record and the Preferences form (see prefs.h).
 * The form keeps its choices until OK; the passphrase buttons act at
 * once in lock.c's form over it, as they did on the account list.
 */
#include <PalmOS.h>
#include "pMailRsc.h"
#include "applog.h"
#include "layout.h"
#include "lock.h"
#include "prefs.h"
#include "setup.h"

pm_prefs prefs;

void
prefs_load(void)
{
	UInt16 size;
	Int16 ver;

	MemSet(&prefs, sizeof prefs, 0);
	size = sizeof prefs;
	ver = PrefGetAppPreferences('RMRF', PREFS_ID, &prefs, &size, true);
	/* No record (-1) or a version this one doesn't know: the defaults. Older ones are only shorter. */
	if (ver < 1 || ver > PREFS_VERSION) {
		MemSet(&prefs, sizeof prefs, 0);
	}
	if (prefs.action > 2) {
		prefs.action = 0;
	}
	if (prefs.keep_log > 1) {
		prefs.keep_log = 0;
	}
	if (prefs.font > PREFS_FONT_LARGE) {
		prefs.font = PREFS_FONT_NORMAL;
	}
}

void
prefs_save(void)
{
	PrefSetAppPreferences('RMRF', PREFS_ID, PREFS_VERSION, &prefs, sizeof prefs, true);
}

Boolean
prefs_action_buttons(void)
{
	if (prefs.action == 0) {
		return !LAY_WIDE;
	}
	return prefs.action == 1;
}

FontID
prefs_font(void)
{
	return prefs.font == PREFS_FONT_LARGE ? largeFont : stdFont;
}

FontID
prefs_bold(void)
{
	return prefs.font == PREFS_FONT_LARGE ? largeBoldFont : boldFont;
}

/* The form */

enum { P_ROWS, P_CHECK, P_LAUNCH, P_READ, P_CONFIRM, P_ACTION, P_FONT, P_LOG, P_PASS, P_REMOVE, P_IDLE,
	P_CACHE, P_OK, P_CANCEL, P_COUNT };
enum { T_POP, T_CHK, T_BTN };

typedef struct {
	UInt16 obj;
	const char *label;   /* drawn right-aligned before a pop-up or button, NULL for none */
	UInt8 type;
} pitem;

static const pitem items[P_COUNT] = {
	{ TrgPrRows, "List rows", T_POP },
	{ TrgPrCheck, "Check for mail", T_POP },
	{ ChkPrLaunch, NULL, T_CHK },
	{ ChkPrRead, NULL, T_CHK },
	{ ChkPrConfirm, NULL, T_CHK },
	{ ChkPrAction, NULL, T_CHK },
	{ TrgPrFont, "Message font", T_POP },
	{ ChkPrLog, NULL, T_CHK },
	{ BtnPrPass, "Passphrase", T_BTN },
	{ BtnPrRemove, NULL, T_BTN },
	{ TrgPrIdle, "Lock after", T_POP },
	{ ChkPrCache, NULL, T_CHK },
	{ BtnPrOk, NULL, T_BTN },
	{ BtnPrCancel, NULL, T_BTN },
};

static const char *const rows_names[] = { "One line", "Two lines" };
static const char *const min_names[] = { "Off", "5 min", "15 min", "30 min" };
static const UInt8 mins[] = { 0, 5, 15, 30 };
static const char *const font_names[] = { "Normal", "Large" };

/* What the form shows, kept until OK. */
static struct {
	pm_prefs p;
	Boolean action_on;   /* Action buttons as shown */
	UInt8 idle;          /* index into mins */
	Boolean cache;       /* Encrypt the cache */
	UInt8 vis[P_COUNT];
	UInt8 nvis, focus;
	char head[48];       /* a note on the title row */
} pf;

static void *
obj(FormPtr f, UInt16 id)
{
	return FrmGetObjectPtr(f, FrmGetObjectIndex(f, id));
}

static void
bounds(FormPtr f, UInt16 id, RectangleType *r)
{
	FrmGetObjectBounds(f, FrmGetObjectIndex(f, id), r);
}

static void
show(FormPtr f, UInt16 id, Boolean on)
{
	if (on) {
		FrmShowObject(f, FrmGetObjectIndex(f, id));
	} else {
		FrmHideObject(f, FrmGetObjectIndex(f, id));
	}
}

static UInt8
min_index(UInt8 m)
{
	UInt8 i;

	for (i = 3; i > 0 && mins[i] != m; i --) {
	}
	return i;
}

static void
pop_set(FormPtr f, UInt16 trg, const char *const *names, int n, int sel)
{
	ListPtr lp;

	lp = (ListPtr)obj(f, (UInt16)(trg + 1));   /* each list's ID follows its trigger's */
	LstSetListChoices(lp, (Char **)names, (Int16)n);
	LstSetHeight(lp, (Int16)n);
	LstSetSelection(lp, (Int16)sel);
	CtlSetLabel((ControlType *)obj(f, trg), names[sel]);
}

/* The items shown: List rows only with the runtime layout, the lock's only with a passphrase. */
static void
pick_items(void)
{
	int i, n;

	n = 0;
	for (i = 0; i < P_COUNT; i ++) {
		if (i == P_ROWS && !LAY_RUNTIME) {
			continue;
		}
		if ((i == P_REMOVE || i == P_IDLE || i == P_CACHE) && !lock_on()) {
			continue;
		}
		pf.vis[n ++] = (UInt8)i;
	}
	pf.nvis = (UInt8)n;
	if (pf.focus >= n) {
		pf.focus = (UInt8)(n - 1);
	}
}

/* The left edge of an item's label, or of the item itself. */
static Coord
label_x(FormPtr f, int it, RectangleType *r)
{
	char s[24];

	bounds(f, items[it].obj, r);
	if (items[it].label == NULL) {
		return r->topLeft.x;
	}
	StrPrintF(s, "%s:", items[it].label);
	FntSetFont(boldFont);
	return (Coord)(r->topLeft.x - 4 - FntCharsWidth(s, (Int16)StrLen(s)));
}

/* The keyboard focus: a mark before the label or check box, a bold frame round a button. */
static void
draw_mark(FormPtr f, Boolean on)
{
	RectangleType r, e;
	Coord x;
	int it, k;

	if (pf.focus >= pf.nvis) {
		return;
	}
	it = pf.vis[pf.focus];
	if (items[it].type == T_BTN && items[it].label == NULL) {
		bounds(f, items[it].obj, &r);
		if (on) {
			WinDrawRectangleFrame(boldRoundFrame, &r);
		} else {
			WinEraseRectangleFrame(boldRoundFrame, &r);
			CtlDrawControl((ControlType *)obj(f, items[it].obj));
		}
		return;
	}
	x = (Coord)(label_x(f, it, &r) - 7);
	e.topLeft.x = x;
	e.topLeft.y = r.topLeft.y;
	e.extent.x = 5;
	e.extent.y = 11;
	WinEraseRectangle(&e, 0);
	if (on) {
		for (k = 0; k < 4; k ++) {
			WinDrawLine((Coord)(x + k), (Coord)(r.topLeft.y + 2 + k), (Coord)(x + k),
				(Coord)(r.topLeft.y + 8 - k));
		}
	}
}

static void
draw_head(void)
{
	RectangleType r;
	Int16 len, w;
	Coord x;

	x = LAY_WIDE ? 300 : 72;
	r.topLeft.x = x;
	r.topLeft.y = 0;
	r.extent.x = (Coord)(LAY_W - x);
	r.extent.y = 13;
	WinEraseRectangle(&r, 0);
	if (pf.head[0] == 0) {
		return;
	}
	FntSetFont(boldFont);
	len = (Int16)StrLen(pf.head);
	w = FntCharsWidth(pf.head, len);
	if (w > LAY_W - 4 - x) {
		WinDrawTruncChars(pf.head, len, x, 0, (Coord)(LAY_W - 4 - x));
	} else {
		WinDrawChars(pf.head, len, (Coord)(LAY_W - 4 - w), 0);
	}
}

static void
fill(FormPtr f)
{
	if (LAY_RUNTIME) {
		pop_set(f, TrgPrRows, rows_names, 2, pf.p.list_one ? 0 : 1);
	}
	pop_set(f, TrgPrCheck, min_names, 4, min_index(pf.p.check_min));
	CtlSetValue((ControlType *)obj(f, ChkPrLaunch), !pf.p.no_launch);
	CtlSetValue((ControlType *)obj(f, ChkPrRead), !pf.p.no_mark);
	CtlSetValue((ControlType *)obj(f, ChkPrConfirm), pf.p.confirm != 0);
	CtlSetValue((ControlType *)obj(f, ChkPrAction), pf.action_on);
	pop_set(f, TrgPrFont, font_names, 2, pf.p.font);
	CtlSetValue((ControlType *)obj(f, ChkPrLog), pf.p.keep_log != 0);
	CtlSetLabel((ControlType *)obj(f, BtnPrPass), lock_on() ? "Change" : "Set");
	pop_set(f, TrgPrIdle, min_names, 4, pf.idle);
	CtlSetValue((ControlType *)obj(f, ChkPrCache), pf.cache);
	show(f, BtnPrRemove, lock_on());
	show(f, TrgPrIdle, lock_on());
	show(f, ChkPrCache, lock_on());
	if (!LAY_RUNTIME) {
		show(f, TrgPrRows, false);
	}
}

static void
draw(FormPtr f)
{
	RectangleType r;
	char s[24];
	int i, it;

	pick_items();
	fill(f);
	WinEraseWindow();
	FrmDrawForm(f);
	FntSetFont(boldFont);
	for (i = 0; i < pf.nvis; i ++) {
		it = pf.vis[i];
		if (items[it].label != NULL) {
			Coord x = label_x(f, it, &r);

			StrPrintF(s, "%s:", items[it].label);
			FntSetFont(boldFont);
			WinDrawChars(s, (Int16)StrLen(s), x, r.topLeft.y);
		}
	}
	draw_head();
	draw_mark(f, true);
}

static void
set_focus(FormPtr f, int i)
{
	if (i < 0 || i >= pf.nvis) {
		return;
	}
	draw_mark(f, false);
	pf.focus = (UInt8)i;
	draw_mark(f, true);
}

/* The lock's settings as they are now, after the passphrase form. */
static void
lock_read(void)
{
	pf.idle = min_index(lock_idle());
	pf.cache = lock_cache_on();
}

void
prefs_open(void)
{
	pf.p = prefs;
	pf.action_on = prefs_action_buttons();
	lock_read();
	pf.focus = 0;
	pf.head[0] = 0;
}

static void
ok(FormPtr f)
{
	UInt8 on;

	if (lock_on() && pf.cache != lock_cache_on()) {
		/* Not all converted, storage full say: it carries on when Accounts or Preferences opens again. */
		if (!lock_cache_set(pf.cache)) {
			lock_read();
			StrCopy(pf.head, "Cache not all converted, storage may be full");
			draw(f);
			return;
		}
	}
	if (lock_on() && mins[pf.idle] != lock_idle()) {
		lock_idle_set(mins[pf.idle]);
	}
	on = prefs.keep_log;
	prefs = pf.p;
	if (pf.action_on != prefs_action_buttons()) {
		prefs.action = (UInt8)(pf.action_on ? 1 : 2);
	}
	prefs_save();
	lay_two_set(prefs.list_one == 0);
	/* Turned on, a new log starts; turned off, the log is deleted. */
	if (prefs.keep_log != on) {
		applog_open();
	}
	applog("Preferences saved");
	setup_done();
}

static void
pass(FormPtr f, Boolean remove)
{
	if (remove && !lock_on()) {
		return;
	}
	lock_settings(remove);
	if (FrmGetActiveForm() == f) {
		lock_read();
		draw(f);
	}
}

/* A choice changed by key: Left or Right steps it, Space too. */
static void
step(FormPtr f, int it, int by)
{
	switch (it) {
	case P_ROWS:
		pf.p.list_one = (UInt8)!pf.p.list_one;
		break;
	case P_FONT:
		pf.p.font = (UInt8)!pf.p.font;
		break;
	case P_CHECK:
		pf.p.check_min = mins[(min_index(pf.p.check_min) + 4 + by) % 4];
		break;
	case P_IDLE:
		pf.idle = (UInt8)((pf.idle + 4 + by) % 4);
		break;
	case P_LAUNCH:
		pf.p.no_launch = (UInt8)!pf.p.no_launch;
		break;
	case P_READ:
		pf.p.no_mark = (UInt8)!pf.p.no_mark;
		break;
	case P_CONFIRM:
		pf.p.confirm = (UInt8)!pf.p.confirm;
		break;
	case P_ACTION:
		pf.action_on = (Boolean)!pf.action_on;
		break;
	case P_CACHE:
		pf.cache = (Boolean)!pf.cache;
		break;
	case P_LOG:
		pf.p.keep_log = (UInt8)!pf.p.keep_log;
		break;
	default:
		return;
	}
	fill(f);
}

static void
press(FormPtr f, int it)
{
	switch (it) {
	case P_PASS: pass(f, false); break;
	case P_REMOVE: pass(f, true); break;
	case P_OK: ok(f); break;
	case P_CANCEL: setup_done(); break;
	default: break;
	}
}

static int
item_of(UInt16 id)
{
	int i;

	for (i = 0; i < pf.nvis; i ++) {
		if (items[pf.vis[i]].obj == id) {
			return i;
		}
	}
	return -1;
}

Boolean
prefs_form_event(FormPtr f, EventPtr e)
{
	char ch;
	int k, i, it;

	switch (e->eType) {
	case frmOpenEvent:
		lay_fill(f);
		draw(f);
		return true;
	case frmUpdateEvent:
		draw(f);
		return true;
	case ctlSelectEvent:
		i = item_of(e->data.ctlSelect.controlID);
		if (i < 0) {
			return false;
		}
		it = pf.vis[i];
		if (i != pf.focus) {
			set_focus(f, i);
		}
		if (items[it].type == T_POP) {
			return false;   /* the form shows the list */
		}
		if (items[it].type == T_CHK) {
			/* The check box has turned itself over; pf follows. */
			step(f, it, 1);
		} else {
			press(f, it);
		}
		return true;
	case popSelectEvent:
		i = item_of(e->data.popSelect.controlID);
		k = e->data.popSelect.selection;
		if (i < 0 || k < 0) {
			return true;
		}
		switch (pf.vis[i]) {
		case P_ROWS: pf.p.list_one = (UInt8)(k == 0); break;
		case P_FONT: pf.p.font = (UInt8)k; break;
		case P_CHECK: pf.p.check_min = mins[k & 3]; break;
		case P_IDLE: pf.idle = (UInt8)(k & 3); break;
		default: break;
		}
		fill(f);
		return true;
	case keyDownEvent:
		ch = 0;
		k = setup_key(e, &ch);
		if (k == S_NONE) {
			return !(e->data.keyDown.modifiers & commandKeyMask);
		}
		if (pf.head[0] != 0) {
			pf.head[0] = 0;
			draw_head();
		}
		it = pf.vis[pf.focus];
		if (k == S_ESC) {
			setup_done();
		} else if (k == S_DOWN || k == S_TAB) {
			set_focus(f, pf.focus + 1);
		} else if (k == S_UP || k == S_BTAB) {
			set_focus(f, pf.focus - 1);
		} else if (k == S_ENTER) {
			if (items[it].type == T_BTN) {
				press(f, it);
			} else {
				set_focus(f, pf.focus + 1);
			}
		} else if (items[it].type != T_BTN
			&& (k == S_LEFT || k == S_RIGHT || (k == S_CHAR && ch == ' ')))
		{
			step(f, it, k == S_LEFT ? -1 : 1);
		}
		return true;
	default:
		return false;
	}
}
