/* Log database, lines on screen, timings, heap and stack readouts. */
#include <PalmOS.h>
#include "applog.h"
#include "progress.h"
#include "layout.h"
#include "lock.h"
#include "prefs.h"
#include "pm_plat.h"

#define appCreator   'RMRF'
#define LOG_DB_NAME  "pMail Log"
#define LOG_DB_TYPE  'log '

#define COLS       (LAY_WIDE ? 2 : 1)
#define COL_W      (LAY_W / COLS)
#define MAX_LINES  ((LAY_H - LOG_TOP) / LOG_LINE_H)

#define STACK_FILL  0x55

Boolean say_on_screen = true;
Boolean applog_test;

static UInt16 line_no;
static DmOpenRef log_db;

/* Stack bounds from SysGetStackInfo. */
static UInt8 *stack_lo, *stack_hi;

void
applog_open(void)
{
	LocalID id;

	applog_close();
	id = DmFindDatabase(0, LOG_DB_NAME);
	if (id != 0) {
		DmDeleteDatabase(0, id);
	}
	if ((!prefs.keep_log && !applog_test) || lock_blocked()) {
		return;
	}
	if (DmCreateDatabase(0, LOG_DB_NAME, appCreator, LOG_DB_TYPE, false)
		!= errNone)
	{
		return;
	}
	id = DmFindDatabase(0, LOG_DB_NAME);
	if (id != 0) {
		log_db = DmOpenDatabase(0, id, dmModeReadWrite);
	}
}

void
applog_close(void)
{
	if (log_db != NULL) {
		DmCloseDatabase(log_db);
		log_db = NULL;
	}
}

void
applog(const char *s)
{
	UInt16 len, tl, at;
	MemHandle h;
	char tag[16];
	void *p;

	if (log_db == NULL || lock_blocked()) {
		return;
	}
	len = (UInt16)StrLen(s);
	/* With the memory test switch on, each line ends with what's left of it. */
	tl = 0;
	tag[0] = '\0';
	if (pm_plat_fail_after >= 0) {
		tl = (UInt16)StrPrintF(tag, " [%ld]", pm_plat_fail_after);
	}
	at = dmMaxRecordIndex;
	h = DmNewRecord(log_db, &at, (UInt32)len + tl + 1);
	if (h != NULL) {
		p = MemHandleLock(h);
		if (len > 0) {
			DmWrite(p, 0, s, len);
		}
		DmWrite(p, len, tag, (UInt32)tl + 1);
		MemHandleUnlock(h);
		DmReleaseRecord(log_db, at, true);
	}
}

void
say(const char *s)
{
	RectangleType r;
	Coord x, y;

	applog(s);
	if (!say_on_screen || prog_shown()) {
		return;
	}
	if (line_no >= COLS * MAX_LINES) {
		line_no = 0;
	}
	x = (Coord)(line_no < MAX_LINES ? 4 : COL_W + 4);
	y = (Coord)(LOG_TOP + (line_no % MAX_LINES) * LOG_LINE_H);
	r.topLeft.x = x;
	r.topLeft.y = y;
	r.extent.x = COL_W - 6;
	r.extent.y = LOG_LINE_H;
	WinEraseRectangle(&r, 0);
	FntSetFont(stdFont);
	WinDrawTruncChars(s, (Int16)StrLen(s), x, y, COL_W - 6);
	line_no ++;
}

void
say_clear(void)
{
	RectangleType r;

	r.topLeft.x = 0;
	r.topLeft.y = LOG_TOP;
	r.extent.x = LAY_W;
	r.extent.y = LAY_H - LOG_TOP;
	WinEraseRectangle(&r, 0);
	line_no = 0;
}

void
say_heap(const char *when)
{
	char s[80];
	UInt32 freeb, maxb;

	MemHeapFreeBytes(0, &freeb, &maxb);
	StrPrintF(s, "Heap %s: %lu free, %lu max chunk", when,
		(unsigned long)freeb, (unsigned long)maxb);
	say(s);
}

void
say_clock(void)
{
	char s[64];
	DateTimeType dt;
	unsigned long now;

	now = pm_plat_time();
	TimSecondsToDateTime(TimGetSeconds(), &dt);
	StrPrintF(s, "Clock %ld-%s%ld-%s%ld %s%ld:%s%ld (unix %lu)",
		(long)dt.year, dt.month < 10 ? "0" : "", (long)dt.month,
		dt.day < 10 ? "0" : "", (long)dt.day,
		dt.hour < 10 ? "0" : "", (long)dt.hour,
		dt.minute < 10 ? "0" : "", (long)dt.minute, now);
	say(s);
}

void
say_stack(void)
{
	char s[48];

	StrPrintF(s, "Stack used %lu of %lu", (unsigned long)stack_used(),
		(unsigned long)stack_size());
	say(s);
}

void
fmt_secs(char *s, UInt32 ticks)
{
	UInt32 tps, cs;

	tps = SysTicksPerSecond();
	cs = (ticks / tps) * 100 + (ticks % tps) * 100 / tps;
	StrPrintF(s, "%lu.%s%lu", (unsigned long)(cs / 100),
		cs % 100 < 10 ? "0" : "", (unsigned long)(cs % 100));
}

void
fmt_ms(char *s, UInt32 ms)
{
	StrPrintF(s, "%lu.%s%lu", (unsigned long)(ms / 1000),
		ms % 1000 < 100 ? (ms % 1000 < 10 ? "00" : "0") : "",
		(unsigned long)(ms % 1000));
}

/*
 * Fills the unused part of the stack with STACK_FILL, below the
 * current frame with some room to spare.
 */
void
stack_paint(void)
{
	MemPtr lo, hi;
	UInt8 here, *p;

	if (!SysGetStackInfo(&lo, &hi)) {
		stack_lo = NULL;
		return;
	}
	stack_lo = (UInt8 *)lo;
	stack_hi = (UInt8 *)hi;
	if (stack_lo > stack_hi) {
		p = stack_lo;
		stack_lo = stack_hi;
		stack_hi = p;
	}
	for (p = stack_lo + 32; p < &here - 256; p ++) {
		*p = STACK_FILL;
	}
}

/* Bytes of stack used so far, from the top to the lowest touched byte. */
UInt32
stack_used(void)
{
	UInt8 *p;

	if (stack_lo == NULL) {
		return 0;
	}
	for (p = stack_lo + 32; p < stack_hi && *p == STACK_FILL; p ++) {
	}
	return (UInt32)(stack_hi - p);
}

UInt32
stack_size(void)
{
	return (UInt32)(stack_hi - stack_lo);
}
