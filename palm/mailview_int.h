/*
 * Between mailview.c (the screens and what the keys do) and mailkeys.c
 * (the keys, the pen and the menu). The two are in different code
 * sections; the state below is mailview.c's.
 */
#ifndef MAILVIEW_INT_H
#define MAILVIEW_INT_H

#include <PalmOS.h>
#include "layout.h"

/*
 * Rows of the list, labels and view between the title row and the
 * buttons, in row units (layout.h): on the Dana rows from 16 to 144 of
 * 11 each. A list row is one or two text rows (LIST_H), the view's one
 * in the Message font (VIEW_H, 14 on the Dana for Large).
 */
#define ROW_TOP   (16 * LAY_S)
#define ROW_H     LAY_ROW_H
#define BTN_Y     ((LAY_H - 16) * LAY_S)   /* buttons and scroll arrows from here down */
#define ROWS      ((BTN_Y - ROW_TOP) / ROW_H)
#define LIST_H    LAY_LIST_H
#define LIST_ROWS ((BTN_Y - ROW_TOP) / LIST_H)
#define VIEW_H    view_h          /* a view row, the message font's line height */
#define VIEW_ROWS ((BTN_Y - ROW_TOP) / VIEW_H)

/* Rows of the screen shown. */
#define SCR_ROW_H (screen == SCR_LIST ? LIST_H : screen == SCR_VIEW ? VIEW_H : ROW_H)
#define SCR_ROWS  (screen == SCR_LIST ? LIST_ROWS : screen == SCR_VIEW ? VIEW_ROWS : ROWS)

/* Screen rows as bits, one a row. */
typedef UInt32 rowmask;

enum { SCR_LOG, SCR_LIST, SCR_VIEW, SCR_LABELS };
enum { RE_REPLY, RE_ALL, RE_FWD };

extern Boolean ready;           /* buffers allocated and the account loaded */
extern int screen;
extern int nhdr, sel, ltop;     /* list */
extern int lsel;                /* label screen: the folder selected */
extern char status[100];        /* right side of the title row */
extern Boolean status_err;      /* status is an error, shown across the title row */
extern Boolean head_due;        /* the title row has a status cleared but still shown */
extern Coord view_h;            /* a view row in row units (VIEW_H) */
extern UInt16 acct_n;           /* accounts there are */

/* mailview.c */
void head_refresh(void);
void list_move(int to);
void list_fix(void);             /* the list after the cache changed under it */
void list_shown(int otop, int osel);
void list_remove(int op);
void open_msg(int i);
void reload(void);
void back_to_list(void);
void switch_account(int by);
void view_scroll(int by);
void view_space(void);
void view_step(int by);
void view_remove(int op);
void load_rest(void);
Boolean view_more(void);
int view_rest_row(void);        /* the screen row of the "Load the rest" line, -1 if not shown */
void reply(int kind);
void mark_read(Boolean read);
Boolean can_archive(void);
void labels_show(void);
void labels_refresh(void);
void labels_open(void);
void labels_back(void);                 /* Cancel: the list, or back where the picker came from */
Boolean labels_picking(void);           /* the label screen picks a label to add */
void label_msg(void);                   /* L: pick a label for the message */
int labels_n(void);
void labels_head(void);
void labels_row(int i, char *name, UInt16 max, Boolean *is_open, int *waiting);

/* labels.c: the label screen's form with its Palm list */
Boolean labels_form_active(void);
void labels_enter(void);                /* swap to LabelsForm and draw it */
void labels_reset(void);                /* the folders changed: new choices, redraw */
void labels_move(int to);               /* select folder to */
void labels_page(int by);               /* the rows and the selection move by rows */
void labels_pick(int i);                /* a tap on row i of the list */
Boolean labels_form_event(EventPtr e);
void go_folder(int which);
void draw_test(void);

/* mailkeys.c */
void keys_menu_reset(void);
Boolean confirm_delete(void);   /* Confirm before delete: true for Delete */

#endif
