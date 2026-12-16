/*
 * The log: \pMail\log.txt, started again at each launch and cut at
 * LOG_MAX bytes. With a pmail-log.txt beside the exe (a test's card) it
 * goes there instead. A line at a time, opened and closed each time, so
 * nothing is lost if pMail stops.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "app.h"

#define LOG_MAX  65536UL

static WCHAR path[MAX_PATH];
static unsigned long written;
static int on;

void
applog_open(void)
{
	HANDLE f;
	int i;

	GetModuleFileNameW(app_inst, path, MAX_PATH);
	for (i = wcslen(path); i > 0 && path[i] != L'\\'; i--) {
	}
	wcscpy(path + i, L"\\pmail-log.txt");
	if (GetFileAttributesW(path) == 0xffffffffUL) {
		CreateDirectoryW(L"\\pMail", NULL);
		wcscpy(path, L"\\pMail\\log.txt");
	}
	f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	if (f != INVALID_HANDLE_VALUE) {
		CloseHandle(f);
		on = 1;
	}
	written = 0;
}

void
applog(const char *s)
{
	char line[300];
	HANDLE f;
	DWORD n, t;
	int len;

	if (!on || written >= LOG_MAX) {
		return;
	}
	t = GetTickCount();
	len = sprintf(line, "%lu.%02lu ", (unsigned long)(t / 1000), (unsigned long)(t % 1000 / 10));
	while (*s != 0 && len < (int)sizeof line - 3) {
		line[len++] = *s++;
	}
	line[len++] = '\r';
	line[len++] = '\n';
	f = CreateFileW(path, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, 0, NULL);
	if (f == INVALID_HANDLE_VALUE) {
		return;
	}
	SetFilePointer(f, 0, NULL, FILE_END);
	WriteFile(f, line, (DWORD)len, &n, NULL);
	CloseHandle(f);
	written += (unsigned long)len;
}

int
applog_beside(const WCHAR *name)
{
	WCHAR p[MAX_PATH];
	int i;

	GetModuleFileNameW(app_inst, p, MAX_PATH);
	for (i = wcslen(p); i > 0 && p[i] != L'\\'; i--) {
	}
	if (i + 2 + (int)wcslen(name) >= MAX_PATH) {
		return 0;
	}
	p[i] = L'\\';
	wcscpy(p + i + 1, name);
	return GetFileAttributesW(p) != 0xffffffffUL;
}

void
applog_close(void)
{
	on = 0;
}

/* mbedTLS's buffer allocator calls exit() when its heap is broken. */
void
exit(int status)
{
	applog("Exit from mbedTLS");
	TerminateProcess(GetCurrentProcess(), (DWORD)status);
	for (;;) {
		Sleep(1000);
	}
}
