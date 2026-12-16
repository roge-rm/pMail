/*
 * pmtests.exe: the host tests (host/test_*.c, each main renamed) and the
 * timings (ce/bench.c) on Windows CE, one after the other in one process.
 * Each test's output goes to results.txt next to the exe, followed by a
 * line "== NAME: passed", "FAILED (N)" or "CRASHED (code)", and at the end
 * "== done: P passed, F failed". A crash or exit() in one test is caught
 * and the next one runs.
 *
 * The window lists the tests as they go; when all are done a black block
 * fills its lower part, which tools/frond-run.py waits for. With a command
 * line, only the tests whose names are in it run; "net" runs only when named.
 * "dump" (only when named) copies pMail's stores in \pMail to dumpN beside
 * the exe, the first N free, so frond-run.py can read them off the card.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "testce.h"
#include "plat_ce.h"

int test_core_main(int argc, char **argv);
int test_dns_main(int argc, char **argv);
int test_crypto_main(int argc, char **argv);
int test_lock_main(int argc, char **argv);
int test_psk_main(int argc, char **argv);
int test_imap_main(int argc, char **argv);
int test_smtp_main(int argc, char **argv);
int bench_main(int argc, char **argv);
int net_main(int argc, char **argv);
static int dump_main(int argc, char **argv);

static const struct {
	const char *name;
	int (*fn)(int argc, char **argv);
} tests[] = {
	{ "core", test_core_main },
	{ "dns", test_dns_main },
	{ "crypto", test_crypto_main },
	{ "lock", test_lock_main },
	{ "psk", test_psk_main },
	{ "imap", test_imap_main },
	{ "smtp", test_smtp_main },
	{ "bench", bench_main },
	{ "net", net_main },   /* only when named: it needs frond-run.py's servers */
	{ "dump", dump_main },   /* only when named */
};
#define NTESTS (sizeof tests / sizeof tests[0])

#define LINES 14
static char screen[LINES][80];
static int nlines, done;
static HWND win;
static HANDLE results;

static void
to_file(const char *s, unsigned long len)
{
	DWORD n;

	if (results != INVALID_HANDLE_VALUE) {
		WriteFile(results, s, len, &n, NULL);
	}
}

static void
show(const char *s)
{
	if (nlines == LINES) {
		memmove(screen[0], screen[1], sizeof screen[0] * (LINES - 1));
		nlines--;
	}
	strncpy(screen[nlines], s, sizeof screen[0] - 1);
	nlines++;
	InvalidateRect(win, NULL, TRUE);
	UpdateWindow(win);
}

static LRESULT CALLBACK
wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	PAINTSTRUCT ps;
	RECT r;
	WCHAR t[80];
	HDC dc;
	int i, j;

	switch (msg) {
	case WM_PAINT:
		dc = BeginPaint(w, &ps);
		GetClientRect(w, &r);
		for (i = 0; i < nlines; i++) {
			for (j = 0; screen[i][j]; j++) {
				t[j] = (WCHAR)(unsigned char)screen[i][j];
			}
			ExtTextOutW(dc, 8, 4 + i * 14, 0, NULL, t, j, NULL);
		}
		if (done) {
			r.left = 320;
			r.top = 60;
			FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
		}
		EndPaint(w, &ps);
		return 0;
	case WM_KEYDOWN:
		/* Escape closes it when done, so a test run can start pMail after it. */
		if (done && wp == VK_ESCAPE) {
			DestroyWindow(w);
		}
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(w, msg, wp, lp);
}

/*
 * A device clock before the build stops pm_tls_open, which test_core counts on
 * getting past. Frond's 360LX session starts at 1 Jan 1997, so this sets it to
 * a day after the build (UTC seconds, -DPM_BUILD_TIME from the Makefile).
 */
static void
clock_after_build(void)
{
	SYSTEMTIME st;
	FILETIME ft;
	unsigned __int64 t;

	GetSystemTime(&st);
	SystemTimeToFileTime(&st, &ft);
	t = ((unsigned __int64)ft.dwHighDateTime << 32 | ft.dwLowDateTime) / 10000000
		- 11644473600ui64;
	if (t >= PM_BUILD_TIME) {
		return;
	}
	t = (PM_BUILD_TIME + 86400ui64 + 11644473600ui64) * 10000000;
	ft.dwLowDateTime = (DWORD)t;
	ft.dwHighDateTime = (DWORD)(t >> 32);
	if (FileTimeToSystemTime(&ft, &st) && SetSystemTime(&st)) {
		printf("clock set to %04u-%02u-%02u, after the build\n",
			(unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay);
	}
}

void
pm_ce_press_escape(void)
{
	keybd_event(VK_ESCAPE, 0, 0, 0);
	keybd_event(VK_ESCAPE, 0, KEYEVENTF_KEYUP, 0);
}

int
pm_ce_set_clock(unsigned long t)
{
	SYSTEMTIME st;
	FILETIME ft;
	unsigned __int64 v;

	v = ((unsigned __int64)t + 11644473600ui64) * 10000000;
	ft.dwLowDateTime = (DWORD)v;
	ft.dwHighDateTime = (DWORD)(v >> 32);
	return FileTimeToSystemTime(&ft, &st) && SetSystemTime(&st);
}

/* Prints the values of one registry key, and its subkeys below it, indented. */
static void
dump_key(HKEY k, int depth)
{
	WCHAR name[64], wval[128];
	BYTE data[256];
	char line[200], v[128], pad[8];
	DWORD i, nlen, dlen, type;
	HKEY sub;

	memset(pad, ' ', sizeof pad);
	pad[depth * 2 < 7 ? depth * 2 : 7] = 0;

	for (i = 0;; i++) {
		nlen = 64;
		dlen = sizeof data;
		if (RegEnumValue(k, i, name, &nlen, NULL, &type, data, &dlen) != ERROR_SUCCESS) {
			break;
		}
		if (type == REG_DWORD) {
			sprintf(v, "dword %lu", (unsigned long)*(DWORD *)data);
		} else if (type == REG_SZ || type == REG_MULTI_SZ) {
			memset(wval, 0, sizeof wval);
			memcpy(wval, data, dlen < sizeof wval - 2 ? dlen : sizeof wval - 2);
			WideCharToMultiByte(CP_ACP, 0, wval, -1, v, sizeof v, NULL, NULL);
		} else {
			sprintf(v, "type %lu, %lu bytes", (unsigned long)type, (unsigned long)dlen);
		}
		WideCharToMultiByte(CP_ACP, 0, name, -1, line, 64, NULL, NULL);
		printf("  %s%s = %s\n", pad, line, v);
	}
	for (i = 0;; i++) {
		nlen = 64;
		if (RegEnumKeyEx(k, i, name, &nlen, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) {
			break;
		}
		WideCharToMultiByte(CP_ACP, 0, name, -1, line, 64, NULL, NULL);
		printf("  %s[%s]\n", pad, line);
		if (depth < 3 && RegOpenKeyEx(k, name, 0, 0, &sub) == ERROR_SUCCESS) {
			dump_key(sub, depth + 1);
			RegCloseKey(sub);
		}
	}
}

void
pm_ce_reg_dump(const char *path)
{
	WCHAR w[128];
	HKEY k;

	MultiByteToWideChar(CP_ACP, 0, path, -1, w, 128);
	printf("  HKLM\\%s:\n", path);
	if (RegOpenKeyEx(HKEY_LOCAL_MACHINE, w, 0, 0, &k) != ERROR_SUCCESS) {
		printf("  (none)\n");
		return;
	}
	dump_key(k, 1);
	RegCloseKey(k);
}

static int
set_sz(HKEY k, const WCHAR *name, const char *val)
{
	WCHAR w[128];
	int n;

	n = MultiByteToWideChar(CP_ACP, 0, val, -1, w, 128);
	return n > 0 && RegSetValueEx(k, name, 0, REG_SZ, (BYTE *)w, n * sizeof(WCHAR)) == ERROR_SUCCESS;
}

int
pm_ce_ext_modem(const char *key, const char *port, const char *friendly)
{
	WCHAR w[128];
	char path[100];
	HKEY k;
	DWORD disp, one = 1;
	int ok;

	sprintf(path, "ExtModems\\%.80s", key);
	MultiByteToWideChar(CP_ACP, 0, path, -1, w, 128);
	if (RegCreateKeyEx(HKEY_LOCAL_MACHINE, w, 0, NULL, 0, 0, NULL, &k, &disp) != ERROR_SUCCESS) {
		return 0;
	}
	ok = set_sz(k, L"Port", port) && set_sz(k, L"FriendlyName", friendly)
		&& set_sz(k, L"Tsp", "unimodem.dll")
		&& RegSetValueEx(k, L"DeviceType", 0, REG_DWORD, (BYTE *)&one, sizeof one) == ERROR_SUCCESS;
	RegCloseKey(k);
	return ok;
}

/* Copies file from to to; 1 if it all went. */
static int
copy_file(const WCHAR *from, const WCHAR *to)
{
	static char buf[4096];
	HANDLE f, t;
	DWORD n, w;
	int ok = 1;

	f = CreateFileW(from, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (f == INVALID_HANDLE_VALUE) {
		return 0;
	}
	t = CreateFileW(to, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	if (t == INVALID_HANDLE_VALUE) {
		CloseHandle(f);
		return 0;
	}
	while (ok && ReadFile(f, buf, sizeof buf, &n, NULL) && n > 0) {
		ok = WriteFile(t, buf, n, &w, NULL) && w == n;
	}
	CloseHandle(f);
	CloseHandle(t);
	return ok;
}

/* \pMail's folders (the stores) and their files to dumpN beside the exe. */
static int
dump_main(int argc, char **argv)
{
	WIN32_FIND_DATAW fd, rd;
	WCHAR out[MAX_PATH], dir[MAX_PATH], from[MAX_PATH], to[MAX_PATH];
	HANDLE h, r;
	int n, files = 0, bad = 0;

	(void)argc;
	(void)argv;
	for (n = 1; n < 100; n++) {
		wsprintfW(out, L"%s\\dump%d", pm_ce_exe_dir, n);
		if (GetFileAttributesW(out) == 0xffffffffUL) {
			break;
		}
	}
	CreateDirectoryW(out, NULL);
	h = FindFirstFileW(L"\\pMail\\*", &fd);
	while (h != INVALID_HANDLE_VALUE) {
		wsprintfW(from, L"\\pMail\\%s", fd.cFileName);
		wsprintfW(to, L"%s\\%s", out, fd.cFileName);
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
			CreateDirectoryW(to, NULL);
			wsprintfW(dir, L"\\pMail\\%s\\*", fd.cFileName);
			r = FindFirstFileW(dir, &rd);
			while (r != INVALID_HANDLE_VALUE) {
				wsprintfW(from, L"\\pMail\\%s\\%s", fd.cFileName, rd.cFileName);
				wsprintfW(to, L"%s\\%s\\%s", out, fd.cFileName, rd.cFileName);
				if (copy_file(from, to)) {
					files++;
				} else {
					bad++;
				}
				if (!FindNextFileW(r, &rd)) {
					FindClose(r);
					r = INVALID_HANDLE_VALUE;
				}
			}
		} else if (copy_file(from, to)) {
			files++;
		} else {
			bad++;
		}
		if (!FindNextFileW(h, &fd)) {
			FindClose(h);
			h = INVALID_HANDLE_VALUE;
		}
	}
	printf("dump%d: %d files, %d not copied\n", n, files, bad);
	return bad != 0;
}

static DWORD code, status;

static int
filter(EXCEPTION_POINTERS *e)
{
	code = e->ExceptionRecord->ExceptionCode;
	status = code == PM_CE_EXIT && e->ExceptionRecord->NumberParameters > 0
		? e->ExceptionRecord->ExceptionInformation[0] : 0;
	return EXCEPTION_EXECUTE_HANDLER;
}

static int
run(int k, char *line)
{
	static char *argv[] = { "pmtests", NULL };
	DWORD t;
	int r;

	pm_ce_test_reset();
	printf("== %s\n", tests[k].name);
	t = GetTickCount();
	code = 0;
	__try {
		r = tests[k].fn(1, argv);
	} __except (filter(GetExceptionInformation())) {
		r = -1;
	}
	t = GetTickCount() - t;
	if (code == PM_CE_EXIT) {
		r = (int)status;
		code = 0;
	}
	if (code != 0) {
		sprintf(line, "== %s: CRASHED (%08lx) in %lu.%01lu s", tests[k].name,
			(unsigned long)code, (unsigned long)t / 1000, (unsigned long)t % 1000 / 100);
	} else if (r != 0) {
		sprintf(line, "== %s: FAILED (%d) in %lu.%01lu s", tests[k].name, r,
			(unsigned long)t / 1000, (unsigned long)t % 1000 / 100);
	} else {
		sprintf(line, "== %s: passed in %lu.%01lu s", tests[k].name,
			(unsigned long)t / 1000, (unsigned long)t % 1000 / 100);
	}
	printf("%s\n", line);
	if (results != INVALID_HANDLE_VALUE) {
		FlushFileBuffers(results);
	}
	return code == 0 && r == 0;
}

static int
wanted(const WCHAR *cmd, const char *name)
{
	int i, j;

	for (i = 0; cmd[i]; i++) {
		for (j = 0; name[j] && cmd[i + j] == (WCHAR)name[j]; j++) {
		}
		if (name[j] == 0 && (cmd[i + j] == 0 || cmd[i + j] == L' ')
			&& (i == 0 || cmd[i - 1] == L' '))
		{
			return 1;
		}
	}
	return 0;
}

int WINAPI
WinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show_cmd)
{
	WNDCLASSW wc;
	WCHAR path[MAX_PATH];
	char line[120];
	unsigned k;
	int i, passed = 0, failed = 0, all;
	MSG msg;

	(void)prev;
	pm_ce_inst = inst;
	GetModuleFileNameW(inst, path, MAX_PATH);
	for (i = wcslen(path); i > 0 && path[i] != L'\\'; i--) {
	}
	path[i] = 0;
	wcscpy(pm_ce_exe_dir, path);
	wcscat(path, L"\\results.txt");
	results = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	pm_ce_out = to_file;
	clock_after_build();

	memset(&wc, 0, sizeof wc);
	wc.lpfnWndProc = wndproc;
	wc.hInstance = inst;
	wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
	wc.lpszClassName = L"pmtests";
	RegisterClassW(&wc);
	win = CreateWindowExW(0, L"pmtests", L"pMail tests", WS_VISIBLE, 0, 0,
		GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) - 26,
		NULL, NULL, inst, NULL);
	ShowWindow(win, show_cmd);
	UpdateWindow(win);

	all = cmd == NULL || cmd[0] == 0;
	for (k = 0; k < NTESTS; k++) {
		if (all ? strcmp(tests[k].name, "net") == 0 || strcmp(tests[k].name, "dump") == 0
			: !wanted(cmd, tests[k].name))
		{
			continue;
		}
		sprintf(line, "%s...", tests[k].name);
		show(line);
		if (run((int)k, line)) {
			passed++;
		} else {
			failed++;
		}
		nlines--;
		show(line + 3);
	}
	sprintf(line, "== done: %d passed, %d failed", passed, failed);
	printf("%s\n", line);
	pm_ce_out = NULL;
	if (results != INVALID_HANDLE_VALUE) {
		FlushFileBuffers(results);
		CloseHandle(results);
		results = INVALID_HANDLE_VALUE;
	}
	done = 1;
	show(line + 3);

	while (GetMessageW(&msg, NULL, 0, 0)) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	return 0;
}
