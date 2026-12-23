/*
 * The label screen: LabelsForm with a Palm list of the folders, Open and
 * Cancel, and scroll arrows. The keys, the menu and the buttons go through
 * mailview.c and mailkeys.c as on the other screens; this is the list.
 */
#include <PalmOS.h>
#include "pMailRsc.h"
#include "applog.h"
#include "mailview.h"
#include "px.h"
#include "mailview_int.h"
#include "layout.h"
#include "pm_imap.h"

#define COL_MARK  3
#define COL_NAME  12
#define W_QUEUE   (LAY_WIDE ? 120 : 44)   /* "12 to send" */

static UInt8 arrows_now;        /* scroll arrows shown: 1 up, 2 down, 0x80 set */

static void *
obj(FormPtr f, UInt16 id)
{
	return FrmGetObjectPtr(f, FrmGetObjectIndex(f, id));
}

Boolean
labels_form_active(void)
{
	FormPtr f;

	f = FrmGetActiveForm();
	return f != NULL && FrmGetFormId(f) == LabelsForm;
}

/* A row: the open folder in bold with a bullet, and how many changes wait in it. */
static void
label_item(Int16 i, RectangleType *b, Char **text)
{
	char name[PM_IMAP_BOX], w[24];
	Boolean is_open;
	int waiting;
	Coord x;
	Int16 tw;

	(void)text;
	labels_row(i, name, sizeof name, &is_open, &waiting);
	if (is_open) {
		FntSetFont(boldFont);
		WinDrawChar(0x95, (Coord)(b->topLeft.x + COL_MARK), b->topLeft.y);
	} else {
		FntSetFont(stdFont);
	}
	WinDrawTruncChars(name, (Int16)StrLen(name), (Coord)(b->topLeft.x + COL_NAME), b->topLeft.y,
		(Coord)(b->extent.x - COL_NAME - W_QUEUE));
	if (waiting > 0) {
		FntSetFont(stdFont);
		StrPrintF(w, "%ld to send", (long)waiting);
		tw = FntCharsWidth(w, (Int16)StrLen(w));
		x = (Coord)(b->topLeft.x + b->extent.x - 3 - tw);
		WinDrawChars(w, (Int16)StrLen(w), x, b->topLeft.y);
	}
}

/* The scroll arrows: black when there's more that way, grey and off when not. */
static void
arrows(FormPtr f)
{
	ListPtr lp;
	Boolean up, down;
	UInt8 now;
	ControlType *c;

	lp = (ListPtr)obj(f, LstLabels);
	up = px_top_item(lp) > 0;
	down = px_top_item(lp) + LstGetVisibleItems(lp) < labels_n();
	now = (UInt8)(0x80 | (up ? 1 : 0) | (down ? 2 : 0));
	if (now == arrows_now) {
		return;
	}
	arrows_now = now;
	c = (ControlType *)obj(f, BtnScrUp);
	CtlSetLabel(c, up ? "\001" : "\003");
	CtlSetEnabled(c, up);
	c = (ControlType *)obj(f, BtnScrDown);
	CtlSetLabel(c, down ? "\002" : "\004");
	CtlSetEnabled(c, down);
}

/* The list's choices and selection, before it's drawn. */
static void
list_set(FormPtr f)
{
	ListPtr lp;

	/* The picker: "Label as" on the tab and a Label button. FrmSetTitle keeps the pointer. */
	FrmSetTitle(f, labels_picking() ? "Label as" : "Labels");
	CtlSetLabel((ControlType *)obj(f, BtnLblOpen), labels_picking() ? "Label" : "Open");
	lp = (ListPtr)obj(f, LstLabels);
	LstSetDrawFunction(lp, label_item);
	LstSetListChoices(lp, NULL, (Int16)labels_n());
	if (labels_n() > 0) {
		LstSetSelection(lp, (Int16)lsel);
		LstMakeItemVisible(lp, (Int16)lsel);
	} else {
		LstSetSelection(lp, noListSelection);
	}
}

static void
form_draw(FormPtr f)
{
	WinEraseWindow();
	FrmDrawForm(f);
	arrows_now = 0;
	arrows(f);
	labels_head();
}

void
labels_enter(void)
{
	FormPtr f;
	UInt32 freeb, maxb;
	char s[48];

	if (!labels_form_active()) {
		form_swap(LabelsForm);
		keys_menu_reset();
		f = FrmGetActiveForm();
		list_set(f);
		form_draw(f);
		MemHeapFreeBytes(0, &freeb, &maxb);
		StrPrintF(s, "Heap with the labels form: %lu free", (unsigned long)freeb);
		applog(s);
	} else {
		labels_move(lsel);
	}
}

/* The folders were listed again. */
void
labels_reset(void)
{
	FormPtr f;

	if (labels_form_active()) {
		f = FrmGetActiveForm();
		if (lsel >= labels_n()) {
			lsel = labels_n() > 0 ? labels_n() - 1 : 0;
		}
		list_set(f);
		LstDrawList((ListPtr)obj(f, LstLabels));
		arrows(f);
		labels_head();
	}
}

void
labels_move(int to)
{
	FormPtr f;
	ListPtr lp;

	if (to >= labels_n()) {
		to = labels_n() - 1;
	}
	if (to < 0) {
		to = 0;
	}
	lsel = to;
	if (!labels_form_active()) {
		return;
	}
	f = FrmGetActiveForm();
	lp = (ListPtr)obj(f, LstLabels);
	LstSetSelection(lp, (Int16)lsel);
	LstMakeItemVisible(lp, (Int16)lsel);
	arrows(f);
	labels_head();
}

/* The rows shown move by a page, and the selection with them. */
void
labels_page(int by)
{
	FormPtr f;
	ListPtr lp;
	int top, nt, max, vis;

	if (!labels_form_active()) {
		return;
	}
	f = FrmGetActiveForm();
	lp = (ListPtr)obj(f, LstLabels);
	top = px_top_item(lp);
	vis = LstGetVisibleItems(lp);
	max = labels_n() > vis ? labels_n() - vis : 0;
	nt = top + by;
	if (nt > max) {
		nt = max;
	}
	if (nt < 0) {
		nt = 0;
	}
	lsel += nt - top;
	if (lsel >= labels_n()) {
		lsel = labels_n() - 1;
	}
	if (lsel < 0) {
		lsel = 0;
	}
	LstSetTopItem(lp, (Int16)nt);
	LstSetSelection(lp, (Int16)lsel);
	LstDrawList(lp);
	arrows(f);
	labels_head();
}

void
labels_pick(int i)
{
	if (i >= 0 && i < labels_n()) {
		status[0] = 0;
		status_err = false;
		lsel = i;
		labels_open();
	}
}

Boolean
labels_form_event(EventPtr e)
{
	switch (e->eType) {
	case frmUpdateEvent:
		form_draw(FrmGetActiveForm());
		return true;
	case lstSelectEvent:
		labels_pick(e->data.lstSelect.selection);
		return true;
	case keyDownEvent:
		return mail_key(e);
	case penDownEvent:
		return mail_pen(e->screenX, e->screenY);
	case ctlSelectEvent:
		return mail_cmd(e->data.ctlSelect.controlID);
	case ctlRepeatEvent:
		/* False so the scroll arrow keeps repeating. */
		mail_cmd(e->data.ctlRepeat.controlID);
		return false;
	case menuEvent:
		MenuEraseStatus(0);
		return mail_cmd(e->data.menu.itemID);
	case menuOpenEvent:
		mail_menu_open();
		return true;
	default:
		return false;
	}
}
