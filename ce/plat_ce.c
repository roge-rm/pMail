/*
 * pm_plat on Windows CE 2.0 (the HP 360LX): files in the object store, the
 * system clock and tick, timer and input entropy. No network yet (11b2):
 * the socket calls fail.
 *
 * Record stores are folders under \pMail, one file per record named r0, r1,
 * ..., as on the host. The random seed is \pMail\seed.bin.
 *
 * Built twice: as is for the app, and with PM_CE_TEST for the tests, which
 * adds the host's test switches (pm_host_fake_time and the rest) and lets
 * pm_ce_set_dir move the stores and seed elsewhere.
 */
#include <windows.h>
#include <string.h>

#include "pm_plat.h"
#include "pm_prog.h"
#include "plat_ce.h"

/* In coredll on CE 2.0 but not in these SDK headers: the kernel random number and idle ms. */
DWORD Random(void);
DWORD GetIdleTime(void);

#define PATH_MAX_W  MAX_PATH
#define MAX_STORES  4
#define POOL_LEN    32

static WCHAR root[PATH_MAX_W] = L"\\pMail";
static WCHAR seed_file[PATH_MAX_W] = L"\\pMail\\seed.bin";

static DWORD pool[POOL_LEN];
static int pool_pos;
static DWORD pool_count;

#ifdef PM_CE_TEST
unsigned long pm_host_fake_time;
int pm_host_link_down;
unsigned long pm_posix_store_gets;
unsigned long pm_posix_store_cap;
#endif

/* ASCII path to wide; / becomes \. Returns 0 if it doesn't fit. */
static int
widen(WCHAR *out, int max, const char *s)
{
	int i;

	for (i = 0; s[i]; i++) {
		if (i + 1 >= max) {
			return 0;
		}
		out[i] = s[i] == '/' ? L'\\' : (WCHAR)(unsigned char)s[i];
	}
	out[i] = 0;
	return 1;
}

void
pm_ce_set_dir(const char *dir, const char *seed)
{
	if (dir != NULL) {
		widen(root, PATH_MAX_W, dir);
	}
	if (seed != NULL) {
		widen(seed_file, PATH_MAX_W, seed);
	}
}

void
pm_ce_stir(unsigned long v)
{
	pool[pool_pos] ^= GetTickCount() ^ (v << 8) ^ (pool_count << 24);
	pool_pos = (pool_pos + 1) % POOL_LEN;
	pool_count++;
}

/* ---- sockets, until 11b2 ---- */

long
pm_plat_connect(const char *host, unsigned short port, unsigned long timeout_ms)
{
	(void)host;
	(void)port;
	(void)timeout_ms;
	return PM_ERR_CONNECT;
}

long
pm_plat_send(long sock, const void *buf, unsigned long len, unsigned long timeout_ms)
{
	(void)sock;
	(void)buf;
	(void)len;
	(void)timeout_ms;
	return PM_ERR_LOST;
}

long
pm_plat_recv(long sock, void *buf, unsigned long len, unsigned long timeout_ms)
{
	(void)sock;
	(void)buf;
	(void)len;
	(void)timeout_ms;
	return PM_ERR_LOST;
}

void
pm_plat_close(long sock)
{
	(void)sock;
}

int
pm_plat_link_up(void)
{
#ifdef PM_CE_TEST
	if (pm_host_link_down) {
		return 0;
	}
#endif
	return 1;
}

/* ---- clock ---- */

/* Days from 1970-01-01 to y-m-d (proleptic Gregorian), in 32-bit sums. */
static long
days_from_civil(long y, unsigned long m, unsigned long d)
{
	unsigned long era, yoe, doy, doe;

	y -= m <= 2;
	era = (unsigned long)(y >= 0 ? y : y - 399) / 400;
	yoe = (unsigned long)(y - (long)era * 400);
	doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return (long)(era * 146097 + doe) - 719468;
}

unsigned long
pm_plat_time(void)
{
	SYSTEMTIME st;
	long days;

#ifdef PM_CE_TEST
	if (pm_host_fake_time != 0) {
		return pm_host_fake_time;
	}
#endif
	/* GetSystemTime is UTC: CE keeps the clock in local time and the zone. */
	GetSystemTime(&st);
	days = days_from_civil(st.wYear, st.wMonth, st.wDay);
	if (days < 0) {
		return 0;
	}
	return (unsigned long)days * 86400UL + st.wHour * 3600UL + st.wMinute * 60UL + st.wSecond;
}

unsigned long
pm_plat_msec(void)
{
	return GetTickCount();
}

/* ---- entropy ---- */

static void
put32(unsigned char *p, DWORD v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

unsigned long
pm_plat_entropy(unsigned char *buf, unsigned long len)
{
	DWORD v[POOL_LEN + 16];
	unsigned long i, n, m, r;
	LARGE_INTEGER pc;
	MEMORYSTATUS ms;
	SYSTEMTIME st;
	DWORD t, spins;
	int k;

	memcpy(v, pool, sizeof pool);
	k = POOL_LEN;
	v[k++] = GetTickCount();
	v[k++] = Random();
	v[k++] = pool_count;
	if (QueryPerformanceCounter(&pc)) {
		v[k++] = pc.LowPart;
		v[k++] = pc.HighPart;
	}
	GetSystemTime(&st);
	v[k++] = ((DWORD)st.wMilliseconds << 16) ^ st.wSecond ^ ((DWORD)st.wMinute << 8);
	ms.dwLength = sizeof ms;
	GlobalMemoryStatus(&ms);
	v[k++] = ms.dwAvailPhys ^ (ms.dwAvailVirtual << 7);
	v[k++] = (DWORD)&ms;
	v[k++] = GetIdleTime();
	/* How far a loop gets before the tick moves: timer and bus jitter. */
	for (i = 0; i < 4 && k < POOL_LEN + 16; i++) {
		t = GetTickCount();
		spins = 0;
		while (GetTickCount() == t && spins < 100000) {
			spins++;
		}
		if (QueryPerformanceCounter(&pc)) {
			spins ^= pc.LowPart << 12;
		}
		v[k++] = spins ^ (Random() << 20);
	}

	/*
	 * Folded into as many words as fit, so the fresh samples count however
	 * short buf is, then packed as bytes; pm_rand hashes whatever it gets.
	 */
	m = len / 4 < (unsigned long)k ? len / 4 : (unsigned long)k;
	if (m == 0) {
		return 0;
	}
	for (i = (unsigned long)k; i-- > m; ) {
		r = (i / m) & 31;
		v[i % m] ^= r ? (v[i] << r) | (v[i] >> (32 - r)) : v[i];
	}
	n = 0;
	for (i = 0; i < m; i++) {
		put32(buf + n, v[i]);
		n += 4;
	}
	memset(pool, 0, sizeof pool);
	return n;
}

/* ---- the seed ---- */

static int
make_root(void)
{
	WCHAR p[PATH_MAX_W];
	int i;

	/* Each folder on the way, as CreateDirectory makes only the last. */
	for (i = 0; root[i]; i++) {
		p[i] = root[i];
		if (i > 0 && root[i] == L'\\') {
			p[i] = 0;
			CreateDirectoryW(p, NULL);
			p[i] = L'\\';
		}
	}
	p[i] = 0;
	CreateDirectoryW(p, NULL);
	return (GetFileAttributesW(p) & FILE_ATTRIBUTE_DIRECTORY) != 0
		&& GetFileAttributesW(p) != 0xffffffffUL;
}

unsigned long
pm_plat_seed_load(unsigned char *buf, unsigned long len)
{
	HANDLE f;
	DWORD n;

	f = CreateFileW(seed_file, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
	if (f == INVALID_HANDLE_VALUE) {
		return 0;
	}
	if (!ReadFile(f, buf, len, &n, NULL)) {
		n = 0;
	}
	CloseHandle(f);
	return n;
}

int
pm_plat_seed_save(const unsigned char *buf, unsigned long len)
{
	HANDLE f;
	DWORD n;
	BOOL ok;

	make_root();
	f = CreateFileW(seed_file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	if (f == INVALID_HANDLE_VALUE) {
		return PM_ERR_PARAM;
	}
	ok = WriteFile(f, buf, len, &n, NULL) && n == len;
	ok = CloseHandle(f) && ok;
	return ok ? PM_OK : PM_ERR_PARAM;
}

/* ---- record stores ---- */

static struct {
	int used;
	WCHAR dir[PATH_MAX_W];
	long count;
} stores[MAX_STORES];

static void
rec_path(long h, unsigned long idx, WCHAR *out)
{
	wsprintfW(out, L"%s\\r%lu", stores[h].dir, idx);
}

static int
valid(long h)
{
	return h >= 0 && h < MAX_STORES && stores[h].used;
}

long
pm_plat_store_open(const char *name)
{
	WCHAR path[PATH_MAX_W], wname[64];
	long h;

	for (h = 0; h < MAX_STORES && stores[h].used; h++) {
	}
	if (h == MAX_STORES || strchr(name, '/') != NULL || strchr(name, '\\') != NULL
		|| !widen(wname, 64, name) || wcslen(root) + wcslen(wname) + 16 > PATH_MAX_W)
	{
		return PM_ERR_PARAM;
	}
	if (!make_root()) {
		return PM_ERR_STORE;
	}
	wsprintfW(stores[h].dir, L"%s\\%s", root, wname);
	CreateDirectoryW(stores[h].dir, NULL);
	if (GetFileAttributesW(stores[h].dir) == 0xffffffffUL) {
		return PM_ERR_STORE;
	}
	stores[h].count = 0;
	for (;;) {
		rec_path(h, (unsigned long)stores[h].count, path);
		if (GetFileAttributesW(path) == 0xffffffffUL) {
			break;
		}
		stores[h].count++;
	}
	stores[h].used = 1;
	return h;
}

void
pm_plat_store_close(long h)
{
	if (h >= 0 && h < MAX_STORES) {
		stores[h].used = 0;
	}
}

long
pm_plat_store_count(long h)
{
	if (!valid(h)) {
		return PM_ERR_PARAM;
	}
	return stores[h].count;
}

int
pm_plat_store_get(long h, unsigned long idx, void *buf, unsigned long max,
	unsigned long *len)
{
	WCHAR path[PATH_MAX_W];
	HANDLE f;
	DWORD size, n;

	if (!valid(h)) {
		return PM_ERR_PARAM;
	}
	if ((long)idx >= stores[h].count) {
		return PM_ERR_NOENT;
	}
#ifdef PM_CE_TEST
	pm_posix_store_gets++;
#endif
	rec_path(h, idx, path);
	f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (f == INVALID_HANDLE_VALUE) {
		return PM_ERR_STORE;
	}
	size = GetFileSize(f, NULL);
	if (max > 0 && buf != NULL) {
		if (!ReadFile(f, buf, max < size ? max : size, &n, NULL)) {
			CloseHandle(f);
			return PM_ERR_STORE;
		}
	}
	CloseHandle(f);
	*len = size;
	return PM_OK;
}

long pm_plat_fail_after = -1;

int
pm_plat_alloc_fails(void)
{
	if (pm_plat_fail_after < 0) {
		return 0;
	}
	if (pm_plat_fail_after == 0) {
		return 1;
	}
	pm_plat_fail_after--;
	return 0;
}

static unsigned long
file_size(const WCHAR *path)
{
	WIN32_FIND_DATAW fd;
	HANDLE fh;

	fh = FindFirstFileW(path, &fd);
	if (fh == INVALID_HANDLE_VALUE) {
		return 0;
	}
	FindClose(fh);
	return fd.nFileSizeLow;
}

#ifdef PM_CE_TEST
/* Bytes in the records of the open stores, for pm_posix_store_cap. */
static unsigned long
store_bytes(void)
{
	WCHAR path[PATH_MAX_W];
	unsigned long total;
	long h, i;

	total = 0;
	for (h = 0; h < MAX_STORES; h++) {
		for (i = 0; stores[h].used && i < stores[h].count; i++) {
			rec_path(h, (unsigned long)i, path);
			total += file_size(path);
		}
	}
	return total;
}
#endif

static int
write_all(HANDLE f, const void *p, unsigned long len)
{
	DWORD n;

	return len == 0 || (WriteFile(f, p, len, &n, NULL) && n == len);
}

int
pm_plat_store_put(long h, unsigned long idx, const void *a, unsigned long alen,
	const void *b, unsigned long blen)
{
	static const unsigned char zeros[256];
	WCHAR path[PATH_MAX_W];
	unsigned long old, k;
	HANDLE f;
	int ok;

	if (!valid(h) || alen + blen > PM_STORE_REC_MAX || (long)idx > stores[h].count) {
		return PM_ERR_PARAM;
	}
	rec_path(h, idx, path);
	old = (long)idx < stores[h].count ? file_size(path) : 0;
	/* A write that needs more room can fail, as on a full Palm. */
	if (alen + blen > old && (pm_plat_alloc_fails()
#ifdef PM_CE_TEST
		|| (pm_posix_store_cap > 0
			&& store_bytes() - old + alen + blen > pm_posix_store_cap)
#endif
		))
	{
		return PM_ERR_STORE;
	}
	f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	if (f == INVALID_HANDLE_VALUE) {
		return PM_ERR_STORE;
	}
	ok = write_all(f, a, alen);
	if (b != NULL) {
		ok = ok && write_all(f, b, blen);
	} else {
		for (k = 0; ok && k < blen; k += sizeof zeros) {
			ok = write_all(f, zeros, blen - k < sizeof zeros ? blen - k : sizeof zeros);
		}
	}
	ok = CloseHandle(f) && ok;
	if (!ok) {
		return PM_ERR_STORE;
	}
	if ((long)idx == stores[h].count) {
		stores[h].count++;
	}
	return PM_OK;
}

int
pm_plat_store_write(long h, unsigned long idx, unsigned long off,
	const void *data, unsigned long len)
{
	WCHAR path[PATH_MAX_W];
	HANDLE f;
	int ok;

	if (!valid(h) || (long)idx >= stores[h].count) {
		return PM_ERR_PARAM;
	}
	rec_path(h, idx, path);
	f = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
	if (f == INVALID_HANDLE_VALUE) {
		return PM_ERR_STORE;
	}
	if (off + len > GetFileSize(f, NULL)) {
		CloseHandle(f);
		return PM_ERR_PARAM;
	}
	ok = SetFilePointer(f, (LONG)off, NULL, FILE_BEGIN) == off && write_all(f, data, len);
	ok = CloseHandle(f) && ok;
	return ok ? PM_OK : PM_ERR_STORE;
}

int
pm_plat_store_cut(long h, unsigned long n)
{
	WCHAR path[PATH_MAX_W];

	if (!valid(h)) {
		return PM_ERR_PARAM;
	}
	while (stores[h].count > (long)n) {
		stores[h].count--;
		rec_path(h, (unsigned long)stores[h].count, path);
		DeleteFileW(path);
	}
	return PM_OK;
}

/* ---- the progress hook ---- */

/*
 * A pm_prog_fn for the app: lets the window repaint, stirs input timing into
 * the entropy pool, and says stop when Escape is pressed.
 */
int
pm_ce_prog(int what, unsigned long n, unsigned long total)
{
	MSG msg;
	int stop = 0;

	(void)n;
	(void)total;
	pm_ce_stir((unsigned long)what);
	while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
		pm_ce_stir(msg.message ^ (msg.wParam << 12));
		if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
			stop = 1;
			continue;
		}
		if (msg.message == WM_QUIT) {
			PostQuitMessage((int)msg.wParam);
			stop = 1;
			break;
		}
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	return stop;
}
