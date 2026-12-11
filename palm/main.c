/* pMail hello app: draws the name and the screen size it got. */
#include <PalmOS.h>
#include "pMailRsc.h"

#define appCreator 'pMal'

/* Grows the form to the whole display, 560 x 160 on a Dana with the wTap resource. */
static void FormFillScreen(FormPtr frm)
{
    RectangleType r;

    r.topLeft.x = 0;
    r.topLeft.y = 0;
    WinGetDisplayExtent(&r.extent.x, &r.extent.y);
    WinSetWindowBounds(FrmGetWindowHandle(frm), &r);
}

static void FormDrawAll(FormPtr frm)
{
    Coord w, h;
    char text[32];

    WinGetDisplayExtent(&w, &h);
    FrmDrawForm(frm);
    StrPrintF(text, "%d x %d", (int)w, (int)h);
    FntSetFont(largeBoldFont);
    WinDrawChars("pMail", 5, 20, 40);
    FntSetFont(stdFont);
    WinDrawChars(text, StrLen(text), 20, 70);
    WinDrawLine(0, h - 1, w - 1, h - 1);
}

static Boolean MainFormHandleEvent(EventPtr e)
{
    FormPtr frm = FrmGetActiveForm();

    switch (e->eType) {
    case frmOpenEvent:
        FormFillScreen(frm);
        FormDrawAll(frm);
        return true;
    case frmUpdateEvent:
        FormDrawAll(frm);
        return true;
    default:
        return false;
    }
}

static Boolean AppHandleEvent(EventPtr e)
{
    if (e->eType == frmLoadEvent) {
        FormPtr frm = FrmInitForm(e->data.frmLoad.formID);

        FrmSetActiveForm(frm);
        FrmSetEventHandler(frm, MainFormHandleEvent);
        return true;
    }
    return false;
}

UInt32 PilotMain(UInt16 cmd, void *params, UInt16 flags)
{
    EventType e;
    Err err;

    if (cmd != sysAppLaunchCmdNormalLaunch)
        return 0;

    FrmGotoForm(MainForm);
    do {
        EvtGetEvent(&e, evtWaitForever);
        if (SysHandleEvent(&e))
            continue;
        if (MenuHandleEvent(0, &e, &err))
            continue;
        if (AppHandleEvent(&e))
            continue;
        FrmDispatchEvent(&e);
    } while (e.eType != appStopEvent);

    FrmCloseAllForms();
    return 0;
}
