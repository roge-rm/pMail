/*
 * The ARM build's first window (make WM=1, make HPC=1): shows "pMail", the
 * result of a core self-test (SHA-256 and X25519 from core/ and SHA-512
 * from Mbed TLS against known answers), then a network check over
 * ce/plat_ce.c: the link (Connection Manager or RAS), then TLS to
 * imap.gmail.com:993 up to the IMAP greeting. The log goes to hello.txt
 * beside the exe, with "== self-test: passed" or "FAILED" and
 * "== net: passed" or "== net: FAILED".
 */
#include <windows.h>
#include <string.h>
#include <stdio.h>

#include "pm_crypto.h"
#include "mbedtls/sha512.h"
#include "pm_plat.h"

#include "pm_tls.h"
#include "pm_rand.h"
#include "pm_prog.h"
#include "plat_ce.h"

#define LOG_MAX 2048

static int passed, tested;
static int net_state;            /* 0 working, 1 passed, 2 failed */
static WCHAR net_line[80] = L"Network: starting";
static char hlog[LOG_MAX];
static HWND main_win;
static const char *clock_note;
static char clock_line[80];
static pm_tls tls;
static unsigned char tls_buf[PM_TLS_BUFSIZE];

static void
log_add(const char *s)
{
	if (strlen(hlog) + strlen(s) + 3 < LOG_MAX) {
		strcat(hlog, s);
		strcat(hlog, "\r\n");
	}
}

/* Messages from plat_ce.c and core waits: keeps the window painting. */
static int
prog(int what, unsigned long n, unsigned long total)
{
	MSG m;

	while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) {
		TranslateMessage(&m);
		DispatchMessage(&m);
	}
	return 0;
}

static void
set_net(int state, const char *text)
{
	int i;

	net_state = state;
	for (i = 0; text[i] && i < 79; i++)
		net_line[i] = (WCHAR)(unsigned char)text[i];
	net_line[i] = 0;
	if (main_win)
		InvalidateRect(main_win, NULL, TRUE);
}

/*
 * A file beside the exe, else in \<card>\2577 on a storage card: the Pocket
 * PC shell copies a card's autorun.exe to \Windows before running it.
 */
static int
card_path(WCHAR *path, const WCHAR *name, int must_exist)
{
	WIN32_FIND_DATA fd;
	HANDLE h;
	WCHAR *p;
	DWORD n;

	n = GetModuleFileName(NULL, path, MAX_PATH);
	p = n > 0 && n < MAX_PATH ? wcsrchr(path, L'\\') : NULL;
	if (p && wcsncmp(path, L"\\Windows\\", 9) != 0) {
		wcscpy(p + 1, name);
		return 1;
	}
	h = FindFirstFile(L"\\*", &fd);
	if (h == INVALID_HANDLE_VALUE)
		return 0;
	do {
		if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		    && (fd.dwFileAttributes & FILE_ATTRIBUTE_TEMPORARY)
		    && wcslen(fd.cFileName) + wcslen(name) < MAX_PATH - 8) {
			wcscpy(path, L"\\");
			wcscat(path, fd.cFileName);
			wcscat(path, L"\\2577\\");
			wcscat(path, name);
			if (!must_exist || GetFileAttributes(path) != 0xFFFFFFFF) {
				FindClose(h);
				return 1;
			}
		}
	} while (FindNextFile(h, &fd));
	FindClose(h);
	return 0;
}

/*
 * Test aid: with the clock before the build date and clock.txt beside the
 * exe (seconds since 1970, UTC, written by tools/frond-run.py), sets the
 * clock from it so the certificate check can pass in an emulator.
 */
static const char *
clock_from_file(void)
{
	WCHAR path[MAX_PATH];
	char buf[24];
	unsigned long t, days, y, m, d, era, doe, yoe, doy, mp;
	SYSTEMTIME st;
	HANDLE f;
	DWORD n;
	int i;

	if (pm_plat_time() >= PM_BUILD_TIME)
		return "clock already set";
	if (!card_path(path, L"clock.txt", 1))
		return "no clock.txt";
	f = CreateFile(path, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
	if (f == INVALID_HANDLE_VALUE)
		return "no clock.txt";
	n = 0;
	ReadFile(f, buf, sizeof buf - 1, &n, NULL);
	CloseHandle(f);
	buf[n] = 0;
	t = 0;
	for (i = 0; buf[i] >= '0' && buf[i] <= '9'; i++)
		t = t * 10 + (buf[i] - '0');
	if (t < PM_BUILD_TIME)
		return "clock.txt too old";
	/* Days to a civil date, as days_from_civil in plat_ce.c the other way. */
	days = t / 86400 + 719468;
	era = days / 146097;
	doe = days - era * 146097;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	y = yoe + era * 400;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	d = doy - (153 * mp + 2) / 5 + 1;
	m = mp < 10 ? mp + 3 : mp - 9;
	memset(&st, 0, sizeof st);
	st.wYear = (WORD)(y + (m <= 2));
	st.wMonth = (WORD)m;
	st.wDay = (WORD)d;
	st.wHour = (WORD)(t % 86400 / 3600);
	st.wMinute = (WORD)(t % 3600 / 60);
	st.wSecond = (WORD)(t % 60);
	if (!SetSystemTime(&st))
		return "SetSystemTime failed";
	log_add("Clock set from clock.txt");
	return "clock set";
}

/* Link, then TLS to Gmail and its greeting's first line. */
static void
net_test(void)
{
	static pm_rand r;
	char line[160], *p;
	long n, got;
	int err;

	set_net(0, "Network: clock");
	prog(0, 0, 0);
	clock_note = clock_from_file();
	sprintf(clock_line, "%s, %lu", clock_note, pm_plat_time());
	log_add(clock_line);
	set_net(0, "Network: link");
	prog(0, 0, 0);
#ifndef WIN32_PLATFORM_PSPC
	/* H/PC 2000: a dial-up entry on the modem line on COM1 (Frond's --serial modem), then dial it. */
	{
		static char lines[512];
		char *at, *end;

		pm_ce_lines(lines, sizeof lines);
		log_add(lines);
		err = PM_ERR_CONNECT;
		for (at = lines; at != NULL && *at; at = end != NULL ? end + 1 : NULL) {
			end = strchr(at, ',');
			if (end != NULL)
				*end = 0;
			if (strstr(at, "COM1") != NULL && strstr(at, "Serial") == NULL) {
				err = pm_ce_ras_make("pMail Modem", "modem", at, "5551234");
				sprintf(line, "Entry on %s: %d", at, err);
				log_add(line);
				break;
			}
		}
		if (err == PM_OK)
			err = pm_ce_net_open("pMail Modem", 90000UL);
	}
#else
	err = pm_ce_net_open(NULL, 60000UL);
#endif
	if (err == PM_OK) {
		set_net(0, "Network: seed");
		prog(0, 0, 0);
		err = pm_rand_init(&r);
	}
	if (err == PM_OK) {
		set_net(0, "Network: TLS");
		prog(0, 0, 0);
		pm_tls_init(&tls, tls_buf, sizeof tls_buf);
		err = pm_tls_open(&tls, &r, "imap.gmail.com", 993, NULL, 60000UL);
	}
	got = 0;
	if (err == PM_OK) {
		sprintf(line, "TLS: %s %s", pm_tls_version(&tls), pm_tls_suite_name(pm_tls_suite(&tls)));
		log_add(line);
		while (got < 100) {
			n = pm_tls_read(&tls, line + got, 100 - got);
			if (n <= 0) {
				err = n < 0 ? (int)n : PM_ERR_CONNECT;
				break;
			}
			got += n;
			line[got] = 0;
			if (strstr(line, "\r\n"))
				break;
		}
		pm_tls_close(&tls);
	}
	if (err == PM_OK && strncmp(line, "* OK", 4) == 0) {
		p = strstr(line, "\r\n");
		if (p)
			*p = 0;
		line[40] = 0;
		log_add(line);
		set_net(1, line);
		log_add("== net: passed");
	} else {
		sprintf(line, "Network: %s", err != PM_OK ? pm_err_text(err) : "no greeting");
		set_net(2, line);
		log_add(line);
		log_add("== net: FAILED");
	}
	pm_ce_net_close();
}



static int
hex_eq(const unsigned char *b, const char *hex, int n)
{
	static const char digits[] = "0123456789abcdef";
	int i;

	for (i = 0; i < n; i++)
		if (hex[2 * i] != digits[b[i] >> 4] || hex[2 * i + 1] != digits[b[i] & 15])
			return 0;
	return 1;
}

static void
unhex(unsigned char *b, const char *hex, int n)
{
	int i, v;

	for (i = 0; i < 2 * n; i++) {
		v = hex[i] <= '9' ? hex[i] - '0' : hex[i] - 'a' + 10;
		b[i / 2] = (unsigned char)(i & 1 ? b[i / 2] | v : v << 4);
	}
}

static int
self_test(char *hlog)
{
	unsigned char out[64], k[32], u[32];
	int ok = 1;

	pm_sha256_hash("abc", 3, out);
	if (!hex_eq(out, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", 32)) {
		strcat(hlog, "sha256 wrong\r\n");
		ok = 0;
	}
	/* RFC 7748 5.2, the first vector */
	unhex(k, "a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", 32);
	unhex(u, "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c", 32);
	if (pm_x25519(out, k, u) != 0 ||
	    !hex_eq(out, "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552", 32)) {
		strcat(hlog, "x25519 wrong\r\n");
		ok = 0;
	}
	if (mbedtls_sha512((const unsigned char *)"abc", 3, out, 0) != 0 ||
	    !hex_eq(out, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
	                 "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f", 64)) {
		strcat(hlog, "sha512 wrong\r\n");
		ok = 0;
	}
	strcat(hlog, ok ? "== self-test: passed\r\n" : "== self-test: FAILED\r\n");
	return ok;
}

static void
write_log(const char *hlog)
{
	WCHAR path[MAX_PATH];
	HANDLE f;
	DWORD n;

	if (!card_path(path, L"hello.txt", 0))
		return;
	f = CreateFile(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (f == INVALID_HANDLE_VALUE)
		return;
	WriteFile(f, hlog, strlen(hlog), &n, NULL);
	CloseHandle(f);
}

static LRESULT CALLBACK
wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	PAINTSTRUCT ps;
	RECT r;
	HDC dc;
	int i;

	switch (msg) {
	case WM_PAINT:
		dc = BeginPaint(hwnd, &ps);
		GetClientRect(hwnd, &r);
		r.bottom = r.top + 40;
		r.top += 10;
		DrawText(dc, L"pMail", -1, &r, DT_CENTER | DT_SINGLELINE);
		r.top += 30;
		r.bottom += 30;
		DrawText(dc, !tested ? L"Self-test: not run" : passed ? L"Self-test: passed" : L"Self-test: FAILED", -1, &r,
		         DT_CENTER | DT_SINGLELINE);
		r.top += 30;
		r.bottom += 30;
		DrawText(dc, net_line, -1, &r, DT_CENTER | DT_SINGLELINE);
		if (clock_line[0]) {
			WCHAR w[80];
			int j;

			for (j = 0; clock_line[j] && j < 79; j++)
				w[j] = (WCHAR)(unsigned char)clock_line[j];
			w[j] = 0;
			GetClientRect(hwnd, &r);
			r.top = 180;
			r.bottom = 200;
			DrawText(dc, w, -1, &r, DT_CENTER | DT_SINGLELINE);
		}
		/* A 16 px square under it once the check is done: filled for passed, an outline for failed. */
		if (net_state != 0) {
			GetClientRect(hwnd, &r);
			r.left = r.right / 2 - 8;
			r.right = r.left + 16;
			r.top = 140;
			r.bottom = 156;
			FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
			if (net_state == 2) {
				InflateRect(&r, -2, -2);
				FillRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
			}
		}
		EndPaint(hwnd, &ps);
		return 0;
	case WM_TIMER:
		/* Once: a second with the window up, then the self-test and the network check. */
		KillTimer(hwnd, 1);
		set_net(0, "Network: self-test");
		prog(0, 0, 0);
		passed = self_test(hlog);
		tested = 1;
		set_net(0, "Network: waiting");
		for (i = 0; i < 30; i++) {
			prog(0, 0, 0);
			Sleep(100);
		}
		net_test();
		write_log(hlog);
		return 0;
	case WM_LBUTTONDOWN:
	case WM_KEYDOWN:
		if (msg == WM_LBUTTONDOWN || wp == VK_ESCAPE)
			DestroyWindow(hwnd);
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProc(hwnd, msg, wp, lp);
}

int WINAPI
WinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show)
{
	WNDCLASS wc;
	HWND hwnd;
	MSG m;

	pm_ce_inst = inst;
	pm_ce_log = log_add;
	pm_prog_fn = prog;
	strcpy(hlog, "pMail ARM hello\r\n");

	/* The window first; the work runs from a timer after the first paint. */
	memset(&wc, 0, sizeof wc);
	wc.lpfnWndProc = wnd_proc;
	wc.hInstance = inst;
	wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
	wc.lpszClassName = L"pMail";
	RegisterClass(&wc);
	hwnd = CreateWindow(L"pMail", L"pMail", WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
	                    CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, inst, NULL);
	if (!hwnd)
		return 1;
	main_win = hwnd;
	ShowWindow(hwnd, show);
	UpdateWindow(hwnd);
	SetTimer(hwnd, 1, 1000, NULL);
	while (GetMessage(&m, NULL, 0, 0)) {
		TranslateMessage(&m);
		DispatchMessage(&m);
	}
	return 0;
}
