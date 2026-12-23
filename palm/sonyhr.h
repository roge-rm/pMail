/*
 * Declarations from Sony CLIE SDK 5.0 SonyHRLib.h (2002-07-17), as in
 * PalmBolo's src/sonyhr.h. Trap offsets are relative to sysLibTrapCustom.
 * Library name and creator from SonySystemResources.h.
 */
#ifndef SONYHR_H
#define SONYHR_H

#define sonyHRLibName    "Sony HR Library"
#define sonyHRLibType    'libr'
#define sonyHRLibCreator 'SlHr'
#define hrFontOffset     8           /* hrStdFont is stdFont + 8, and so on */

extern Err HROpen(UInt16 refNum) SYS_TRAP(sysLibTrapOpen);
extern Err HRClose(UInt16 refNum) SYS_TRAP(sysLibTrapClose);
extern Err HRGetAPIVersion(UInt16 refNum, UInt16 *versionP) SYS_TRAP(sysLibTrapCustom + 0);
extern Err HRWinScreenMode(UInt16 refNum, WinScreenModeOperation operation, UInt32 *widthP,
	UInt32 *heightP, UInt32 *depthP, Boolean *enableColorP) SYS_TRAP(sysLibTrapCustom + 48);
extern void HRWinDrawChars(UInt16 refNum, const Char *chars, Int16 len, Coord x, Coord y)
	SYS_TRAP(sysLibTrapCustom + 9);
extern void HRWinDrawLine(UInt16 refNum, Coord x1, Coord y1, Coord x2, Coord y2)
	SYS_TRAP(sysLibTrapCustom + 13);
extern void HRWinEraseRectangle(UInt16 refNum, RectangleType *rP, UInt16 cornerDiam)
	SYS_TRAP(sysLibTrapCustom + 21);
extern void HRWinGetDisplayExtent(UInt16 refNum, Coord *extentX, Coord *extentY)
	SYS_TRAP(sysLibTrapCustom + 26);
extern void HRWinInvertRectangle(UInt16 refNum, RectangleType *rP, UInt16 cornerDiam)
	SYS_TRAP(sysLibTrapCustom + 35);
extern void HRWinScrollRectangle(UInt16 refNum, RectangleType *rP, WinDirectionType direction,
	Coord distance, RectangleType *vacatedP) SYS_TRAP(sysLibTrapCustom + 49);
extern FontID HRFntSetFont(UInt16 refNum, FontID font) SYS_TRAP(sysLibTrapCustom + 57);

#endif
