/*
 * The ARM build's first window (make WM=1, make HPC=1): shows "pMail" and
 * the result of a core self-test, SHA-256 and X25519 from core/ and SHA-512
 * from Mbed TLS against known answers. The result also goes to hello.txt
 * beside the exe, ending in "== self-test: passed" or "FAILED".
 */
#include <windows.h>
#include <string.h>

#include "pm_crypto.h"
#include "mbedtls/sha512.h"
#include "pm_plat.h"

/* The platform layer comes in step 14b; until then core/ gets no network and no seed. */
long pm_plat_connect(const char *host, unsigned short port, unsigned long timeout_ms) { return PM_ERR_CONNECT; }
long pm_plat_send(long sock, const void *buf, unsigned long len, unsigned long timeout_ms) { return PM_ERR_CONNECT; }
long pm_plat_recv(long sock, void *buf, unsigned long len, unsigned long timeout_ms) { return PM_ERR_CONNECT; }
void pm_plat_close(long sock) { }
unsigned long pm_plat_time(void) { return 0; }
unsigned long pm_plat_msec(void) { return GetTickCount(); }
unsigned long pm_plat_entropy(unsigned char *buf, unsigned long len) { return 0; }
unsigned long pm_plat_seed_load(unsigned char *buf, unsigned long len) { return 0; }
int pm_plat_seed_save(const unsigned char *buf, unsigned long len) { return 0; }

static int passed;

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
self_test(char *log)
{
	unsigned char out[64], k[32], u[32];
	int ok = 1;

	pm_sha256_hash("abc", 3, out);
	if (!hex_eq(out, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", 32)) {
		strcat(log, "sha256 wrong\r\n");
		ok = 0;
	}
	/* RFC 7748 5.2, the first vector */
	unhex(k, "a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", 32);
	unhex(u, "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c", 32);
	if (pm_x25519(out, k, u) != 0 ||
	    !hex_eq(out, "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552", 32)) {
		strcat(log, "x25519 wrong\r\n");
		ok = 0;
	}
	if (mbedtls_sha512((const unsigned char *)"abc", 3, out, 0) != 0 ||
	    !hex_eq(out, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
	                 "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f", 64)) {
		strcat(log, "sha512 wrong\r\n");
		ok = 0;
	}
	strcat(log, ok ? "== self-test: passed\r\n" : "== self-test: FAILED\r\n");
	return ok;
}

static void
write_log(const char *log)
{
	WCHAR path[MAX_PATH], *p;
	HANDLE f;
	DWORD n;

	n = GetModuleFileName(NULL, path, MAX_PATH);
	if (n == 0 || n >= MAX_PATH)
		return;
	p = wcsrchr(path, L'\\');
	if (!p)
		return;
	wcscpy(p + 1, L"hello.txt");
	f = CreateFile(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (f == INVALID_HANDLE_VALUE)
		return;
	WriteFile(f, log, strlen(log), &n, NULL);
	CloseHandle(f);
}

static LRESULT CALLBACK
wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	PAINTSTRUCT ps;
	RECT r;
	HDC dc;

	switch (msg) {
	case WM_PAINT:
		dc = BeginPaint(hwnd, &ps);
		GetClientRect(hwnd, &r);
		r.bottom = r.top + 40;
		r.top += 10;
		DrawText(dc, L"pMail", -1, &r, DT_CENTER | DT_SINGLELINE);
		r.top += 30;
		r.bottom += 30;
		DrawText(dc, passed ? L"Self-test: passed" : L"Self-test: FAILED", -1, &r,
		         DT_CENTER | DT_SINGLELINE);
		EndPaint(hwnd, &ps);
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
	static char log[256];
	WNDCLASS wc;
	HWND hwnd;
	MSG m;

	strcpy(log, "pMail ARM hello\r\n");
	passed = self_test(log);
	write_log(log);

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
	ShowWindow(hwnd, show);
	UpdateWindow(hwnd);
	while (GetMessage(&m, NULL, 0, 0)) {
		TranslateMessage(&m);
		DispatchMessage(&m);
	}
	return 0;
}
