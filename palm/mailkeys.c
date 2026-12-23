/*
 * Keys, the pen and the menu for the list, view and labels (mailview.c),
 * in their own code section.
 *
 * The keys follow Gmail's: C compose, R reply, A reply all, F forward,
 * E archive, # or D delete, L label, J and N older, K and P newer (the selection on the
 * list and labels, the next or previous message in the view), O or Enter
 * opens, U or Escape goes back to the list, Space pages and at the end of
 * a cut message loads the rest, Shift-N gets mail (lists the labels again
 * on the label screen), Shift-I and Shift-U mark read and unread, G then
 * I, L, D, T or A goes to the Inbox, the labels, the newest draft, Sent
 * or All Mail, and ? shows the keys. Tab and Shift-Tab switch account.
 * The arrows move or scroll, Fn with them a page. Settings is on the menu.
 */
#include <PalmOS.h>
#include "mailview.h"
#include "mailview_int.h"
#include "pMailRsc.h"
#include "applog.h"
#include "compose.h"
#include "plat_palm.h"
#include "setup.h"
#include "pm_imap.h"
#include "pm_queue.h"
#include "px.h"

/* Dana keyboard events: chr AS_VIRTUAL_KEY, keyCode an icode with modifiers. */
#define AS_VIRTUAL_KEY    0x2000
#define ICODE_DOWN_ARROW  0x0D
#define ICODE_UP_ARROW    0x4B
#define ICODE_RETURN      0x40
#define ICODE_ESC         0x48
#define ICODE_TAB         0x06
#define ICODE_FUNCTION    0x2000

#define G_WAIT_MS  2000UL      /* for the key after G */
#define HOLD_MS    500UL       /* the pen held this long on a list row pops up its actions */

enum { K_NONE, K_UP, K_DOWN, K_PGUP, K_PGDN, K_SPACE, K_OLDER, K_NEWER, K_OPEN,
	K_BACK, K_SYNC, K_READ, K_UNREAD, K_COMPOSE, K_REPLY, K_REPLYALL, K_FORWARD,
	K_ARCHIVE, K_DELETE, K_LABEL, K_GO, K_ACCT, K_ACCTPREV, K_HELP, K_REST, K_IGNORE };

static Boolean g_late;          /* G timed out and no key or pen since */
static UInt32 g_at;             /* ticks when G was pressed, 0 if none is waiting */

/* A capital from Shift; Caps Lock alone doesn't count where the Dana says so. */
static Boolean
shifted(EventPtr e)
{
	UInt16 m = e->data.keyDown.modifiers;

	return (m & shiftKeyMask) != 0 || (m & capsLockMask) == 0;
}

static int
map_key(EventPtr e)
{
	WChar c;
	UInt16 code;
	Boolean shift;

	/*
	 * The 5-way navigator (OS 5): up and down move the selection or page
	 * the view (down at the end of a cut message loads the rest), left
	 * and right the newer and older message in the view or back from the
	 * labels, centre opens or, in the view, loads the rest when the "Load
	 * the rest" line is on screen and otherwise goes back to the list.
	 */
	switch (lay_nav(e)) {
	case NAV_UP:
		return screen == SCR_VIEW ? K_PGUP : K_UP;
	case NAV_DOWN:
		return screen == SCR_VIEW ? K_SPACE : K_DOWN;
	case NAV_LEFT:
		return screen == SCR_VIEW ? K_NEWER : screen == SCR_LABELS ? K_BACK : K_IGNORE;
	case NAV_RIGHT:
		return screen == SCR_VIEW ? K_OLDER : K_IGNORE;
	case NAV_SELECT:
		return screen != SCR_VIEW ? K_OPEN : view_rest_row() >= 0 ? K_REST : K_BACK;
	case NAV_OTHER:
		return K_IGNORE;
	default:
		break;
	}
	c = e->data.keyDown.chr;
	code = e->data.keyDown.keyCode;
	if (c == AS_VIRTUAL_KEY) {
		switch (code & 0xFF) {
		case ICODE_UP_ARROW:
			return (code & ICODE_FUNCTION) ? K_PGUP : K_UP;
		case ICODE_DOWN_ARROW:
			return (code & ICODE_FUNCTION) ? K_PGDN : K_DOWN;
		case ICODE_RETURN:
			return K_OPEN;
		case ICODE_ESC:
			return K_BACK;
		case ICODE_TAB:
			return (e->data.keyDown.modifiers & shiftKeyMask) ? K_ACCTPREV : K_ACCT;
		default:
			return K_NONE;
		}
	}
	shift = c >= 'A' && c <= 'Z' && shifted(e);
	switch (c) {
	case chrUpArrow:
		return K_UP;
	case chrDownArrow:
		return K_DOWN;
	case vchrPageUp:
		return K_PGUP;
	case vchrPageDown:
		return K_PGDN;
	case ' ':
		return K_SPACE;
	case chrLineFeed:
	case chrCarriageReturn:
	case 'o':
	case 'O':
		return K_OPEN;
	case chrEscape:
	case chrBackspace:
	case 'u':
		return K_BACK;
	case 'U':
		return shift ? K_UNREAD : K_BACK;
	case 'i':
		return K_NONE;
	case 'I':
		return shift ? K_READ : K_NONE;
	case 'j':
	case 'J':
	case 'n':
		return K_OLDER;
	case 'N':
		return shift ? K_SYNC : K_OLDER;
	case 'k':
	case 'K':
	case 'p':
	case 'P':
		return K_NEWER;
	case 'c':
	case 'C':
		return K_COMPOSE;
	case 'r':
	case 'R':
		return K_REPLY;
	case 'a':
	case 'A':
		return K_REPLYALL;
	case 'f':
	case 'F':
		return K_FORWARD;
	case 'e':
	case 'E':
		return K_ARCHIVE;
	case '#':
	case 'd':
	case 'D':
	case chrDelete:
		return K_DELETE;
	case 'l':
	case 'L':
		return K_LABEL;
	case 'g':
	case 'G':
		return K_GO;
	case '?':
		return K_HELP;
	case chrHorizontalTabulation:
	case vchrNextField:
		/* The Dana's Tab is the next field character, Shift-Tab the previous one. */
		return (e->data.keyDown.modifiers & shiftKeyMask) ? K_ACCTPREV : K_ACCT;
	case vchrPrevField:
		return K_ACCTPREV;
	default:
		return K_NONE;
	}
}

/* Enter, Escape or Space close the keys dialog. */
static Boolean
help_event(EventPtr e)
{
	FormPtr f;

	if (e->eType != keyDownEvent || (e->data.keyDown.modifiers & commandKeyMask)) {
		return false;
	}
	f = FrmGetActiveForm();
	CtlHitControl((ControlType *)FrmGetObjectPtr(f, FrmGetObjectIndex(f, BtnKeysOk)));
	return true;
}

/* ? or Options > Keys: the list of keys. */
static void
keys_help(void)
{
	FormPtr back, d;

	back = FrmGetActiveForm();
	d = FrmInitForm(KeysForm);
	FrmSetEventHandler(d, help_event);
	applog("Showing keys");
	lay_dialog(d);
	FrmDoDialog(d);
	FrmEraseForm(d);
	FrmDeleteForm(d);
	FrmSetActiveForm(back);
}

/* The G waiting for its second key is over: its mark goes from the title row. */
static void
g_done(void)
{
	g_at = 0;
	if (status[0] == 'G' && status[1] == 0) {
		status[0] = 0;
		if (screen != SCR_LOG) {
			head_refresh();
		}
	}
}

/* The key after G. True if it was one of G's. */
static Boolean
g_key(EventPtr e)
{
	WChar c;

	c = e->data.keyDown.chr;
	g_done();
	if (c >= 'A' && c <= 'Z') {
		c = (WChar)(c - 'A' + 'a');
	}
	switch (c) {
	case 'i':
		go_folder(0);
		break;
	case 'l':
		labels_show();
		break;
	case 'd':
		compose_draft();
		head_refresh();
		break;
	case 't':
		go_folder(PM_BOX_SENT);
		break;
	case 'a':
		go_folder(PM_BOX_ALL);
		break;
	case chrEscape:
		break;
	default:
		return e->data.keyDown.chr == AS_VIRTUAL_KEY
			&& (e->data.keyDown.keyCode & 0xFF) == ICODE_ESC;
	}
	return true;
}

/* Ticks left for the key after G, evtWaitForever with none waiting. */
static Int32
g_wait(void)
{
	UInt32 t, wait;

	if (g_at == 0) {
		return evtWaitForever;
	}
	wait = G_WAIT_MS * SysTicksPerSecond() / 1000;
	t = TimGetTicks() - g_at;
	return t >= wait ? 1 : (Int32)(wait - t);
}

Int32
mail_wait(void)
{
	Int32 g, c;

	g = g_wait();
	c = mail_check_wait();
	if (g == evtWaitForever) {
		return c;
	}
	return c == evtWaitForever || g < c ? g : c;
}

void
mail_tick(void)
{
	if (g_at != 0 && (UInt32)g_wait() <= 1) {
		g_done();
		g_late = true;
	}
	mail_check_tick();
}

/* Enter deletes, Escape doesn't, on the Dana's form. */
static Boolean
delmsg_event(EventPtr e)
{
	char ch;
	int k;

	if (e->eType != keyDownEvent) {
		return false;
	}
	k = setup_key(e, &ch);
	if (k == S_ENTER || k == S_ESC) {
		CtlHitControl((ControlType *)FrmGetObjectPtr(FrmGetActiveForm(),
			FrmGetObjectIndex(FrmGetActiveForm(), k == S_ENTER ? BtnDelMsgYes : BtnDelMsgNo)));
		return true;
	}
	return !(e->data.keyDown.modifiers & commandKeyMask);
}

Boolean
confirm_delete(void)
{
	FormPtr back, d;
	UInt16 b;

	if (LAY_RUNTIME) {
		return FrmAlert(DelMsgAlert) == 0;
	}
	back = FrmGetActiveForm();
	d = FrmInitForm(DelMsgForm);
	FrmSetEventHandler(d, delmsg_event);
	b = FrmDoDialog(d);
	FrmEraseForm(d);
	FrmDeleteForm(d);
	FrmSetActiveForm(back);
	return b == BtnDelMsgYes;
}

Boolean
mail_key(EventPtr e)
{
	char s[48];
	int k;
	Boolean late;

	late = g_late;
	g_late = false;
	if ((pm_palm_debug_flags & PM_PALM_DEBUG_DRAW)
		&& (e->data.keyDown.chr == 'z' || e->data.keyDown.chr == 'Z'))
	{
		draw_test();
		return true;
	}
	if (g_at != 0 && !(e->data.keyDown.modifiers & commandKeyMask)) {
		if (g_key(e)) {
			return true;
		}
	}
	if (late && ready && (e->data.keyDown.chr == 'd' || e->data.keyDown.chr == 'D')
		&& !(e->data.keyDown.modifiers & commandKeyMask)
		&& (screen == SCR_LIST || screen == SCR_VIEW || screen == SCR_LABELS))
	{
		/* A D straight after a G that timed out still means G D, never delete. */
		compose_draft();
		head_refresh();
		return true;
	}
	k = map_key(e);
	if (k == K_IGNORE) {
		return true;
	}
	if (k != K_NONE && screen != SCR_LOG && status[0] != 0) {
		status[0] = 0;
		status_err = false;
		head_due = true;
	}
	if (k == K_NONE) {
		/* System keys (Home, Find and so on) go on to Palm OS. */
		if (e->data.keyDown.modifiers & commandKeyMask) {
			return false;
		}
		StrPrintF(s, "Key 0x%lx code 0x%lx mods 0x%lx",
			(unsigned long)e->data.keyDown.chr,
			(unsigned long)e->data.keyDown.keyCode,
			(unsigned long)e->data.keyDown.modifiers);
		applog(s);
		return true;
	}
	if (k == K_HELP) {
		keys_help();
		return true;
	}
	if (k == K_ACCT || k == K_ACCTPREV) {
		if (ready || screen == SCR_LOG) {
			switch_account(k == K_ACCT ? 1 : -1);
		}
		return true;
	}
	if (!ready) {
		return true;
	}
	if (k == K_GO && (screen == SCR_LIST || screen == SCR_VIEW || screen == SCR_LABELS)) {
		g_at = TimGetTicks();
		if (g_at == 0) {
			g_at = 1;
		}
		StrCopy(status, "G");
		status_err = false;
		head_refresh();
		return true;
	}
	switch (screen) {
	case SCR_LIST:
		if (k == K_UP || k == K_NEWER) {
			list_move(sel - 1);
		} else if (k == K_DOWN || k == K_OLDER) {
			list_move(sel + 1);
		} else if (k == K_PGUP) {
			list_move(sel - (LIST_ROWS - 1));
		} else if (k == K_PGDN || k == K_SPACE) {
			list_move(sel + (LIST_ROWS - 1));
		} else if (k == K_OPEN) {
			open_msg(sel);
		} else if (k == K_SYNC) {
			say_on_screen = false;
			reload();
		} else if (k == K_COMPOSE) {
			compose_new();
		} else if (k == K_ARCHIVE) {
			list_remove(PM_Q_ARCHIVE);
		} else if (k == K_DELETE) {
			list_remove(PM_Q_TRASH);
		} else if (k == K_LABEL) {
			label_msg();
		} else if (k == K_READ || k == K_UNREAD) {
			mark_read(k == K_READ);
		} else if (head_due) {
			head_refresh();
		}
		break;
	case SCR_LABELS:
		if (k == K_UP || k == K_NEWER) {
			labels_move(lsel - 1);
		} else if (k == K_DOWN || k == K_OLDER) {
			labels_move(lsel + 1);
		} else if (k == K_PGUP) {
			labels_move(lsel - (ROWS - 1));
		} else if (k == K_PGDN || k == K_SPACE) {
			labels_move(lsel + (ROWS - 1));
		} else if (k == K_OPEN) {
			labels_open();
		} else if (k == K_SYNC) {
			labels_refresh();
		} else if (k == K_BACK) {
			labels_back();
		} else if (head_due) {
			head_refresh();
		}
		break;
	case SCR_VIEW:
		if (k == K_UP) {
			view_scroll(-1);
		} else if (k == K_DOWN) {
			view_scroll(1);
		} else if (k == K_PGUP) {
			view_scroll(-(VIEW_ROWS - 1));
		} else if (k == K_PGDN) {
			view_scroll(VIEW_ROWS - 1);
		} else if (k == K_SPACE) {
			view_space();
		} else if (k == K_REST) {
			load_rest();
		} else if (k == K_OLDER) {
			view_step(1);
		} else if (k == K_NEWER) {
			view_step(-1);
		} else if (k == K_SYNC) {
			say_on_screen = false;
			reload();
		} else if (k == K_COMPOSE) {
			compose_new();
		} else if (k == K_REPLY) {
			reply(RE_REPLY);
		} else if (k == K_REPLYALL) {
			reply(RE_ALL);
		} else if (k == K_FORWARD) {
			reply(RE_FWD);
		} else if (k == K_ARCHIVE) {
			view_remove(PM_Q_ARCHIVE);
		} else if (k == K_DELETE) {
			view_remove(PM_Q_TRASH);
		} else if (k == K_LABEL) {
			label_msg();
		} else if (k == K_READ || k == K_UNREAD) {
			mark_read(k == K_READ);
		} else if (k == K_BACK) {
			back_to_list();
		} else if (head_due) {
			head_refresh();
		}
		break;
	default:
		if (k == K_OPEN || k == K_SYNC) {
			say_clear();
			reload();
		} else if (k == K_BACK && nhdr > 0) {
			back_to_list();
		}
		break;
	}
	return true;
}

enum { PEN_OFF, PEN_TAP, PEN_HOLD };

/*
 * The pen is down on screen row r: PEN_TAP if it comes up on the same
 * row, PEN_HOLD (with hold) once it has stayed on the row for HOLD_MS,
 * still down, else PEN_OFF.
 */
static int
pen_wait(int r, Boolean hold)
{
	Coord x, y;
	Boolean down, on, left;
	UInt32 t0, wait;

	t0 = TimGetTicks();
	wait = HOLD_MS * SysTicksPerSecond() / 1000;
	left = false;
	do {
		EvtGetPen(&x, &y, &down);
		y = (Coord)(y * LAY_S);
		on = y >= ROW_TOP + r * SCR_ROW_H && y < ROW_TOP + (r + 1) * SCR_ROW_H;
		if (!on) {
			left = true;
		}
		if (down && hold && !left && TimGetTicks() - t0 >= wait) {
			return PEN_HOLD;
		}
	} while (down);
	return on ? PEN_TAP : PEN_OFF;
}

/* What the row pop-up offers. */
enum { A_ARCHIVE, A_DELETE, A_LABEL, A_READ, A_UNREAD, A_REPLY, A_FORWARD };

/*
 * The selected list row's actions as a pop-up list beside row r, under it
 * or over it where there's room, at the pen's x. Reply and Forward open
 * the message first, as they need it.
 */
static void
row_pop(int r, Coord px)
{
	static const char *const names[] = { "Archive", "Delete", "Label...", "Mark as read",
		"Mark as unread", "Reply", "Forward" };
	const char *items[7];
	UInt8 acts[7];
	pm_imap_hdr h;
	FormPtr f;
	ListPtr lp;
	RectangleType b;
	UInt16 li;
	Int16 n, i;
	Coord x, y, top, bottom;
	unsigned long uid;
	char s[48];

	if (px_hdr(sel, &h) != PM_OK) {
		return;
	}
	n = 0;
	if (can_archive()) {
		acts[n ++] = A_ARCHIVE;
	}
	acts[n ++] = A_DELETE;
	acts[n ++] = A_LABEL;
	acts[n ++] = (h.flags & PM_IMAP_SEEN) ? A_UNREAD : A_READ;
	acts[n ++] = A_REPLY;
	acts[n ++] = A_FORWARD;
	for (i = 0; i < n; i ++) {
		items[i] = names[acts[i]];
	}
	f = FrmGetActiveForm();
	li = FrmGetObjectIndex(f, LstRowPop);
	lp = (ListPtr)FrmGetObjectPtr(f, li);
	LstSetListChoices(lp, (Char **)items, n);
	LstSetHeight(lp, n);
	FrmGetObjectBounds(f, li, &b);
	top = (Coord)((ROW_TOP + r * LIST_H) / LAY_S);
	bottom = (Coord)((ROW_TOP + (r + 1) * LIST_H) / LAY_S);
	y = bottom + b.extent.y <= BTN_Y / LAY_S ? bottom : (Coord)(top - b.extent.y);
	if (y < 0) {
		y = 0;
	}
	x = px;
	if (x + b.extent.x > LAY_W - 2) {
		x = (Coord)(LAY_W - 2 - b.extent.x);
	}
	FrmSetObjectPosition(f, li, x, y);
	LstSetSelection(lp, 0);
	StrPrintF(s, "Row pop-up, %ld actions at %ld,%ld", (long)n, (long)x, (long)y);
	applog(s);
	i = LstPopupList(lp);
	if (i < 0 || i >= n) {
		return;
	}
	uid = h.uid;
	switch (acts[i]) {
	case A_ARCHIVE:
		list_remove(PM_Q_ARCHIVE);
		break;
	case A_DELETE:
		list_remove(PM_Q_TRASH);
		break;
	case A_LABEL:
		label_msg();
		break;
	case A_READ:
	case A_UNREAD:
		mark_read(acts[i] == A_READ);
		break;
	default:
		open_msg(sel);
		if (screen == SCR_VIEW && pm_eng_v.cur.uid == uid) {
			reply(acts[i] == A_REPLY ? RE_REPLY : RE_FWD);
		}
		break;
	}
}

/*
 * A tap on a row of the list or labels selects it at once and opens it
 * when the pen comes up on the same row, as Palm lists do. A tap on the
 * view's "Load the rest" line loads it. Taps above and below the rows go
 * to the form (the title's menu, the buttons).
 */
Boolean
mail_pen(Coord x, Coord y)
{
	int r, i;

	y = (Coord)(y * LAY_S);   /* row units */
	g_late = false;
	if (g_at != 0) {
		g_done();
	}
	if (y < ROW_TOP || y >= ROW_TOP + SCR_ROWS * SCR_ROW_H || !ready || screen == SCR_LABELS) {
		return false;
	}
	r = (y - ROW_TOP) / SCR_ROW_H;
	if (screen == SCR_LIST) {
		i = ltop + r;
		if (i >= nhdr) {
			return true;
		}
		status[0] = 0;
		status_err = false;
		if (i != sel) {
			list_move(i);
		}
		switch (pen_wait(r, true)) {
		case PEN_TAP:
			open_msg(i);
			break;
		case PEN_HOLD:
			row_pop(r, x);
			break;
		default:
			break;
		}
	} else if (screen == SCR_VIEW && r == view_rest_row() && pen_wait(r, false) == PEN_TAP) {
		load_rest();
	}
	return screen != SCR_LOG;
}

/* The Reply pop-up over its button in the view: Reply, Reply all or Forward. */
static void
reply_pop(void)
{
	static const UInt8 kinds[] = { RE_REPLY, RE_ALL, RE_FWD };
	FormPtr f;
	RectangleType b, l;
	UInt16 li;
	ListPtr lp;
	Int16 i;

	f = FrmGetActiveForm();
	li = FrmGetObjectIndex(f, LstReplyPop);
	lp = (ListPtr)FrmGetObjectPtr(f, li);
	/* Just above the button, wherever the layout moved it. */
	FrmGetObjectBounds(f, FrmGetObjectIndex(f, BtnReplyPop), &b);
	FrmGetObjectBounds(f, li, &l);
	FrmSetObjectPosition(f, li, b.topLeft.x, (Coord)(b.topLeft.y - l.extent.y - 2));
	LstSetSelection(lp, 0);
	i = LstPopupList(lp);
	if (i >= 0 && i < 3) {
		reply(kinds[i]);
	}
}

/* A page of the list: the rows and the selection move together. */
static void
page(int *top, int *at, int n, int by)
{
	int t, max;

	max = n > LIST_ROWS ? n - LIST_ROWS : 0;
	t = *top + by;
	if (t > max) {
		t = max;
	}
	if (t < 0) {
		t = 0;
	}
	*at += t - *top;
	*top = t;
}

/* Any key but a system one closes the About form, Enter and Escape too. */
static Boolean
about_event(EventPtr e)
{
	FormPtr f;

	if (e->eType != keyDownEvent || (e->data.keyDown.modifiers & commandKeyMask)) {
		return false;
	}
	f = FrmGetActiveForm();
	CtlHitControl((ControlType *)FrmGetObjectPtr(f, FrmGetObjectIndex(f, BtnAboutOk)));
	return true;
}

/* Options > About pMail. */
static void
about(void)
{
	FormPtr back, d;
	MemHandle h;
	UInt32 freeb, maxb;
	char v[40];

	back = FrmGetActiveForm();
	d = FrmInitForm(AboutForm);
	MemHeapFreeBytes(0, &freeb, &maxb);
	StrPrintF(v, "Heap with the About form: %lu free", (unsigned long)freeb);
	applog(v);
	h = DmGetResource('tver', 1);
	StrCopy(v, "Version ");
	if (h != NULL) {
		StrNCopy(v + 8, (const char *)MemHandleLock(h), sizeof v - 9);
		v[sizeof v - 1] = 0;
		MemHandleUnlock(h);
		DmReleaseResource(h);
	}
	v[25] = 0;   /* the label's room in pMail.rcp */
	FrmCopyLabel(d, LblAboutVersion, v);
	FrmSetEventHandler(d, about_event);
	lay_dialog(d);
	FrmDoDialog(d);
	FrmEraseForm(d);
	FrmDeleteForm(d);
	FrmSetActiveForm(back);
}

Boolean
mail_cmd(UInt16 id)
{
	int k, t, at;

	if (g_at != 0) {
		g_done();
	}
	if (screen != SCR_LOG && status[0] != 0) {
		status[0] = 0;
		status_err = false;
		if (ready) {
			head_refresh();
		}
	}
	if (id == MnSettings) {
		setup_settings();
		return true;
	}
	if (id == MnPrefs) {
		setup_prefs();
		return true;
	}
	if (id == MnAbout) {
		about();
		return true;
	}
	if (id == MnKeys) {
		keys_help();
		return true;
	}
	if (!ready) {
		return true;
	}
	switch (id) {
	case BtnGetMail:
	case MnGetMail:
		if (screen == SCR_LOG) {
			say_clear();
		} else {
			say_on_screen = false;
		}
		reload();
		break;
	case BtnNew:
	case BtnNewA:
	case MnNew:
		compose_new();
		break;
	case BtnLabels:
	case BtnLabelsA:
	case MnLabels:
		labels_show();
		break;
	case BtnDone:
	case BtnLblCancel:
		if (screen == SCR_LABELS) {
			labels_back();
		} else if (screen != SCR_LOG) {
			back_to_list();
		}
		break;
	case BtnLblOpen:
		if (screen == SCR_LABELS) {
			labels_open();
		}
		break;
	case BtnReply:
	case MnReply:
	case MnReplyAll:
	case MnForward:
		if (screen == SCR_VIEW) {
			reply(id == MnReplyAll ? RE_ALL : id == MnForward ? RE_FWD : RE_REPLY);
		}
		break;
	case BtnReplyPop:
		if (screen == SCR_VIEW) {
			reply_pop();
		}
		break;
	case BtnPrev:
	case BtnNext:
	case BtnPrevA:
	case BtnNextA:
		if (screen == SCR_VIEW) {
			view_step(id == BtnNext || id == BtnNextA ? 1 : -1);
		}
		break;
	case MnArchive:
	case MnDelete:
	case BtnMsgArchive:
	case BtnMsgDelete:
		t = id == MnArchive || id == BtnMsgArchive ? PM_Q_ARCHIVE : PM_Q_TRASH;
		if (screen == SCR_VIEW) {
			view_remove(t);
		} else if (screen == SCR_LIST) {
			list_remove(t);
		}
		break;
	case MnDraft:
		if (screen != SCR_LOG) {
			compose_draft();
			head_refresh();
		}
		break;
	case MnPrevMsg:
	case MnNextMsg:
		if (screen == SCR_VIEW) {
			view_step(id == MnNextMsg ? 1 : -1);
		}
		break;
	case MnInbox:
	case MnSent:
	case MnAllMail:
		if (screen != SCR_LOG) {
			go_folder(id == MnInbox ? 0 : id == MnSent ? PM_BOX_SENT : PM_BOX_ALL);
		}
		break;
	case MnRefresh:
		if (screen != SCR_LOG) {
			labels_refresh();
			list_fix();
		}
		break;
	case MnLabel:
		label_msg();
		break;
	case MnLoadRest:
		if (screen == SCR_VIEW) {
			load_rest();
		}
		break;
	case MnRead:
	case MnUnread:
		mark_read(id == MnRead);
		break;
	case MnNextAcct:
	case MnPrevAcct:
		switch_account(id == MnNextAcct ? 1 : -1);
		break;
	case BtnScrUp:
	case BtnScrDown:
		k = id == BtnScrUp ? -(SCR_ROWS - 1) : SCR_ROWS - 1;
		if (screen == SCR_LIST) {
			t = ltop;
			at = sel;
			page(&ltop, &sel, nhdr, k);
			list_shown(t, at);
		} else if (screen == SCR_LABELS) {
			labels_page(k);
		} else if (screen == SCR_VIEW) {
			view_scroll(k);
		}
		break;
	default:
		return false;
	}
	return true;
}

/* The command toolbar (after the Command stroke) on the list and the view, as the menu. */
void
mail_cmdbar(void)
{
	if (!ready || (screen != SCR_LIST && screen != SCR_VIEW)) {
		return;
	}
	if (screen == SCR_VIEW) {
		MenuCmdBarAddButton(menuCmdBarOnLeft, BmpCmdReply, menuCmdBarResultMenuItem, MnReply, 0);
		MenuCmdBarAddButton(menuCmdBarOnLeft, BmpCmdReplyAll, menuCmdBarResultMenuItem, MnReplyAll, 0);
		MenuCmdBarAddButton(menuCmdBarOnLeft, BmpCmdForward, menuCmdBarResultMenuItem, MnForward, 0);
	}
	if (can_archive()) {
		MenuCmdBarAddButton(menuCmdBarOnRight, BmpCmdArchive, menuCmdBarResultMenuItem, MnArchive, 0);
	}
	MenuCmdBarAddButton(menuCmdBarOnRight, BmpCmdLabel, menuCmdBarResultMenuItem, MnLabel, 0);
	MenuCmdBarAddButton(menuCmdBarOnRight, BarDeleteBitmap, menuCmdBarResultMenuItem, MnDelete, 0);
}

/* The menu items mail_menu_open can hide, and which of them are hidden now. */
static const UInt16 menu_ids[] = {
	MnReply, MnReplyAll, MnForward, MnArchive, MnDelete, MnRead, MnUnread,
	MnGetMail, MnLabels, MnNextAcct, MnPrevAcct, MnLoadRest, MnLabel,
	MnDraft, MnPrevMsg, MnNextMsg, MnInbox, MnSent, MnAllMail, MnRefresh
};
#define MENU_IDS  (sizeof menu_ids / sizeof menu_ids[0])
static UInt32 menu_hidden;
static MenuBarType *menu_for;   /* the menu bar menu_hidden is about */

void
keys_menu_reset(void)
{
	menu_for = NULL;
}

/*
 * Only items whose state changes are touched, as showing or hiding one
 * makes Palm OS send menuOpenEvent again. A new menu bar has them all shown.
 */
void
mail_menu_open(void)
{
	MenuBarType *m;
	Boolean msg, row, on[MENU_IDS];
	UInt16 i;
	UInt32 want, freeb, maxb;
	char s[48];

	if (g_at != 0) {
		g_done();
	}
	m = MenuGetActiveMenu();
	if (m == NULL) {
		return;
	}
	if (m != menu_for) {
		menu_for = m;
		menu_hidden = 0;
	}
	msg = ready && screen == SCR_VIEW;
	row = msg || (ready && screen == SCR_LIST && nhdr > 0);
	on[0] = on[1] = on[2] = msg;
	on[3] = row && can_archive();
	on[4] = on[5] = on[6] = row;
	on[7] = on[8] = ready;
	on[9] = on[10] = ready && acct_n > 1;
	on[11] = msg && view_more();
	on[12] = row;
	on[13] = ready;
	on[14] = on[15] = msg;
	on[16] = on[17] = on[18] = on[19] = ready;
	want = 0;
	for (i = 0; i < MENU_IDS; i ++) {
		if (!on[i]) {
			want |= 1UL << i;
		}
	}
	if (want == menu_hidden) {
		return;
	}
	MemHeapFreeBytes(0, &freeb, &maxb);
	StrPrintF(s, "Menu open, heap %lu free", (unsigned long)freeb);
	applog(s);
	for (i = 0; i < MENU_IDS; i ++) {
		if ((want ^ menu_hidden) & (1UL << i)) {
			if (on[i]) {
				MenuShowItem(menu_ids[i]);
			} else {
				MenuHideItem(menu_ids[i]);
			}
		}
	}
	menu_hidden = want;
}
