/*
 * Screen layout numbers for the two builds. The Dana build (make) has
 * fixed numbers for its 560 x 160 screen and the calls below are the
 * plain Palm OS ones. The OS 5 build (make OS5=1, PM_ARM) and the 160 x
 * 160 68k build (make LOWRES=1, PM_LOWRES) work them out in layout.c at
 * launch and again when the input area goes up or down.
 *
 * The list, view and title row in mailview.c are drawn in row units:
 * standard pixels on the Dana, screen pixels on a double-density OS 5
 * screen (LAY_S is 2 there). The lay_ drawing calls take row units.
 * Everything else (forms, setup, compose, the progress dialog) stays in
 * standard pixels.
 */
#ifndef LAYOUT_H
#define LAYOUT_H

#include <PalmOS.h>

/* What lay_nav makes of a 5-way navigator key. */
enum { NAV_NONE, NAV_UP, NAV_DOWN, NAV_LEFT, NAV_RIGHT, NAV_SELECT, NAV_OTHER };

#if defined(PM_ARM) || defined(PM_LOWRES)
#define PM_LAYOUT 1
#endif

#ifdef PM_LAYOUT

/* LAY_RUNTIME: the numbers below come from layout.c. LAY_OS5: under PACE (the OS 5 build only). */
#define LAY_RUNTIME 1
#ifdef PM_ARM
#define LAY_OS5 1
#else
#define LAY_OS5 0
#endif

typedef struct {
	Coord w, h;          /* the display in standard pixels */
	Coord s;             /* row units to a standard pixel, 1 or 2 */
	Coord row_h;         /* a text row in row units */
	Coord list_h;        /* a list row: one text row, or two and a separator */
	Boolean two;         /* the list's rows are two lines (the List rows setting) */
	Coord col_from, w_from, col_subj, w_subj, w_date;   /* list columns, row units */
	Boolean hd;          /* the high-density calls are there */
	Boolean pins;        /* the Pen Input Manager is there (a Dynamic Input Area) */
} lay_t;

extern lay_t lay;

#define LAY_W       lay.w
#define LAY_H       lay.h
#define LAY_S       lay.s
#define LAY_ROW_H   lay.row_h
#define LAY_LIST_H  lay.list_h
#define LAY_TWO     lay.two
#define LAY_COL_FROM lay.col_from
#define LAY_W_FROM  lay.w_from
#define LAY_COL_SUBJ lay.col_subj
#define LAY_W_SUBJ  lay.w_subj
#define LAY_W_DATE  lay.w_date
#define LAY_TITLE_W 64       /* the longest title tab text, standard pixels */
#define LAY_HEAD_SPLIT 0     /* no room for the address on the title row */

/* At launch, after prefs_load: the screen's density, fonts, the input area and the List rows setting. */
void lay_init(void);

/* List rows: two lines (true) or one (the setting is kept by prefs.c). */
void lay_two_set(Boolean two);

/* The line height of the font set, in row units. */
Coord lay_line_h(void);

/*
 * A form opening: lets the input area be lowered, then sizes the form to
 * the display. Objects along the bottom (and below a form's list or body
 * field) move down with it and the list or body field grows.
 */
void lay_fill(FormPtr f);

/* winDisplayChangedEvent: lays out the active form again; true if e was one. */
Boolean lay_changed(EventPtr e);

/* A modal form before FrmDoDialog: keeps the input area as it is and sits at the bottom. */
void lay_dialog(FormPtr f);

/* NAV_ for a 5-way navigator key (NAV_OTHER for its key up), NAV_NONE for any other key. */
int lay_nav(EventPtr e);

#if defined(PM_LOWRES) || defined(PM_ARM)
/*
 * The silkscreen's keyboard on a secret field (a password typed into a
 * buffer, stars in the field). lay_kbd_key: e is the keyboard key.
 * lay_kbd_secret: it is, and the field with the focus is a secret one, so
 * main.c gives it to the form before the system opens its own keyboard.
 * lay_secret_kbd: the keyboard dialog on secret, then stars in fp again.
 */
Boolean lay_kbd_key(EventPtr e);
Boolean lay_kbd_secret(EventPtr e);
void lay_secret_kbd(FieldPtr fp, char *secret, UInt16 max, EventPtr e);
#else
#define lay_kbd_key(e) false
#define lay_kbd_secret(e) false
#define lay_secret_kbd(fp, secret, max, e)
#endif

#ifdef PM_LOWRES
/* At exit: Sony's screen mode and the screen depth back as they were, and its HR library closed. */
void lay_stop(void);
#else
#define lay_stop()
#endif

/* Drawing in row units. */
void lay_chars(const Char *s, Int16 n, Coord x, Coord y);
void lay_trunc(const Char *s, Int16 n, Coord x, Coord y, Coord w);
void lay_char(WChar c, Coord x, Coord y);
void lay_erase(RectangleType *r);
void lay_invert(RectangleType *r);
void lay_sep(Coord x1, Coord x2, Coord y);   /* a faint line across a row */
void lay_scroll(RectangleType *r, WinDirectionType dir, Coord by, RectangleType *v);
Int16 lay_width(const Char *s, Int16 n);
UInt16 lay_wrap(const Char *s, UInt16 w);

#else

#define LAY_RUNTIME 0
#define LAY_OS5 0
#define LAY_W       560
#define LAY_H       160
#define LAY_S       1
#define LAY_ROW_H   11
#define LAY_LIST_H  LAY_ROW_H
#define LAY_TWO     0
#define LAY_COL_FROM 12
#define LAY_W_FROM  150
#define LAY_COL_SUBJ 170
#define LAY_W_SUBJ  316
#define LAY_W_DATE  68
#define LAY_TITLE_W 200
#define LAY_HEAD_SPLIT 300

#define lay_init()
#define lay_stop()
#define lay_two_set(t)
#define lay_sep(x1, x2, y)
#define lay_line_h() FntLineHeight()
#define lay_fill(f) lay_fill_plain(f)
#define lay_changed(e) false
#define lay_dialog(f)
#define lay_nav(e) NAV_NONE
#define lay_kbd_key(e) false
#define lay_kbd_secret(e) false
#define lay_secret_kbd(fp, secret, max, e)

#define lay_chars WinDrawChars
#define lay_trunc WinDrawTruncChars
#define lay_char WinDrawChar
#define lay_erase(r) WinEraseRectangle(r, 0)
#define lay_invert(r) WinInvertRectangle(r, 0)
#define lay_scroll WinScrollRectangle
#define lay_width FntCharsWidth
#define lay_wrap FntWordWrap

/* The form to the whole display, 560 x 160 on a Dana with the wTap resource. */
#define lay_fill_plain(f) do { \
		RectangleType lay_r_; \
		lay_r_.topLeft.x = 0; \
		lay_r_.topLeft.y = 0; \
		WinGetDisplayExtent(&lay_r_.extent.x, &lay_r_.extent.y); \
		WinSetWindowBounds(FrmGetWindowHandle(f), &lay_r_); \
	} while (0)

#endif

/* Room for two columns of things side by side (the Dana's wide screen). */
#define LAY_WIDE (LAY_W >= 400)

#endif
