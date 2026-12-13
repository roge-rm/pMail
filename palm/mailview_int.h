/*
 * Between mailview.c (the screens and what the keys do) and mailkeys.c
 * (the keys, the pen and the menu). The two are in different code
 * sections; the state below is mailview.c's.
 */
#ifndef MAILVIEW_INT_H
#define MAILVIEW_INT_H

#include <PalmOS.h>

/* Rows of the list, labels and view between the title row and the buttons. */
#define ROW_TOP   16
#define ROW_H     11
#define BTN_Y     144          /* buttons and scroll arrows from here down */
#define ROWS      ((BTN_Y - ROW_TOP) / ROW_H)

enum { SCR_LOG, SCR_LIST, SCR_VIEW, SCR_LABELS };
enum { RE_REPLY, RE_ALL, RE_FWD };

extern Boolean ready;           /* buffers allocated and the account loaded */
extern int screen;
extern int nhdr, sel, ltop;     /* list */
extern int lsel, lltop;         /* label screen */
extern char status[100];        /* right side of the title row */
extern Boolean status_err;      /* status is an error, shown across the title row */
extern Boolean head_due;        /* the title row has a status cleared but still shown */
extern UInt16 acct_n;           /* accounts there are */

/* mailview.c */
void head_refresh(void);
void list_move(int to);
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
void reply(int kind);
void mark_read(Boolean read);
Boolean can_archive(void);
void labels_show(void);
void labels_move(int to);
void labels_shown(int otop, int osel);
void labels_refresh(void);
void labels_open(void);
int labels_n(void);
void go_folder(int which);
void draw_test(void);

/* mailkeys.c */
void keys_menu_reset(void);

#endif
