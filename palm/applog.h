/*
 * The "pMail Log" database (one record per line), lines on screen, and
 * the timing, heap and stack readouts the test screens log.
 */
#ifndef APPLOG_H
#define APPLOG_H

#include <PalmOS.h>

/* Text lines on screen start below the title row. */
#define LOG_TOP     16
#define LOG_LINE_H  11

/*
 * Starts a new empty log, deleting the last one. With Keep a log off, or
 * while locked, it only deletes it and nothing is written.
 */
void applog_open(void);

/* A "pMail Debug" database is there (a test run): logs as if Keep a log were on. */
extern Boolean applog_test;
void applog_close(void);

/* Adds a line to the log only. */
void applog(const char *s);

/*
 * Adds a line to the log, and draws it in two columns of lines when
 * say_on_screen is set.
 */
extern Boolean say_on_screen;
void say(const char *s);
void say_clear(void);

void say_heap(const char *when);
void say_clock(void);
void say_stack(void);

/* Ticks as "S.HH" and milliseconds as "S.MMM". */
void fmt_secs(char *s, UInt32 ticks);
void fmt_ms(char *s, UInt32 ms);

/* Paint the free stack once at launch; stack_used reads the high mark. */
void stack_paint(void);
UInt32 stack_used(void);
UInt32 stack_size(void);

#endif
