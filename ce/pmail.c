/* pMail for Windows CE 2.0 (the HP 360LX): a window that fills the screen,
 * a command bar with a File menu holding Quit, and a line of text.
 * Unicode Win32 only. The entry point is WinMain itself: CE calls a
 * process's entry with WinMain's arguments, and there's no C runtime. */
#include <windows.h>
#include <commctrl.h>

#define ID_QUIT 100

static const WCHAR kClass[] = L"pMail";
static HINSTANCE g_inst;
static HWND g_bar;

static void make_bar(HWND w)
{
    HMENU menu = CreateMenu();
    HMENU file = CreatePopupMenu();

    AppendMenuW(file, MF_STRING, ID_QUIT, L"Quit");
    AppendMenuW(menu, MF_POPUP | MF_STRING, (UINT)file, L"File");
    g_bar = CommandBar_Create(g_inst, w, 1);
    /* With no instance the menu argument is the menu's handle. */
    CommandBar_InsertMenubarEx(g_bar, NULL, (LPTSTR)menu, 0);
    CommandBar_AddAdornments(g_bar, 0, 0);
}

static LRESULT CALLBACK wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        make_bar(w);
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == ID_QUIT) {
            DestroyWindow(w);
            return 0;
        }
        break;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT r;
        HDC dc = BeginPaint(w, &ps);

        GetClientRect(w, &r);
        r.top = CommandBar_Height(g_bar) + 8;
        r.left = 8;
        DrawTextW(dc, L"pMail for Windows CE", -1, &r, DT_LEFT | DT_TOP | DT_SINGLELINE);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show)
{
    WNDCLASSW wc;
    HWND w;
    MSG m;

    (void)prev;
    (void)cmd;
    g_inst = inst;
    InitCommonControls();
    wc.style = 0;
    wc.lpfnWndProc = wndproc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = inst;
    wc.hIcon = NULL;
    wc.hCursor = NULL;
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = kClass;
    if (!RegisterClassW(&wc))
        return 0;
    w = CreateWindowExW(0, kClass, L"pMail", WS_VISIBLE, 0, 0,
                        GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                        NULL, NULL, inst, NULL);
    if (!w)
        return 0;
    ShowWindow(w, show);
    UpdateWindow(w);
    while (GetMessageW(&m, NULL, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return (int)m.wParam;
}
