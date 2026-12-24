/*
 * pm_plat on Windows CE 2.0 (the HP 360LX): files in the object store, the
 * system clock and tick, timer and input entropy, Winsock 1.1 sockets and
 * the Remote Networking (RAS) link.
 *
 * Record stores are folders under \pMail, one file per record named r0, r1,
 * ..., as on the host. The random seed is \pMail\seed.bin.
 *
 * Built twice: as is for the app, and with PM_CE_TEST for the tests, which
 * adds the host's test switches (pm_host_fake_time and the rest) and what
 * only the tests call: pm_ce_set_dir, pm_ce_lines, pm_ce_ras_make and
 * pm_ce_prog.
 *
 * The ARM builds (PM_CE_ARM: make WM=1, make HPC=1) use it too. On Pocket PC
 * (PM_CE_WM) the stores are under \My Documents\pMail and the link is the
 * Connection Manager when cellcore.dll has it, else RAS as here. Calls a
 * Pocket PC 2003 may not have are found with GetProcAddress.
 */
#include <windows.h>
#include <winsock.h>
#include <ras.h>
#include <stdio.h>
#include <string.h>

#include "pm_plat.h"
#include "pm_prog.h"
#include "pm_dns.h"
#include "plat_ce.h"

#if defined(PM_CE_ARM) && defined(WIN32_PLATFORM_PSPC)
#define PM_CE_WM 1
#endif

#ifdef PM_CE_ARM
DWORD GetIdleTime(void);

static HMODULE coredll;

/* A coredll export by name, NULL if this CE doesn't have it. */
static FARPROC
core_proc(const WCHAR *name)
{
	if (coredll == NULL) {
		coredll = LoadLibraryW(L"coredll.dll");
		if (coredll == NULL) {
			return NULL;
		}
	}
	return GetProcAddressW(coredll, name);
}

/* The kernel random number where coredll exports it, else the tick and the performance counter. */
static DWORD
Random(void)
{
	static DWORD (*fn)(void);
	static int tried;
	LARGE_INTEGER pc;

	if (!tried) {
		tried = 1;
		fn = (DWORD (*)(void))core_proc(L"Random");
	}
	if (fn != NULL) {
		return fn();
	}
	pc.LowPart = 0;
	QueryPerformanceCounter(&pc);
	return GetTickCount() ^ (pc.LowPart << 11) ^ (pc.LowPart >> 5);
}

/*
 * Winsock found at run time (winsock.dll, else ws2.dll), so the exe loads
 * whatever this CE's Winsock exports by name.
 */
static struct {
	SOCKET (PASCAL *socket)(int, int, int);
	int (PASCAL *closesocket)(SOCKET);
	int (PASCAL *connect)(SOCKET, const struct sockaddr *, int);
	int (PASCAL *send)(SOCKET, const char *, int, int);
	int (PASCAL *recv)(SOCKET, char *, int, int);
	int (PASCAL *sendto)(SOCKET, const char *, int, int, const struct sockaddr *, int);
	int (PASCAL *recvfrom)(SOCKET, char *, int, int, struct sockaddr *, int *);
	int (PASCAL *select)(int, fd_set *, fd_set *, fd_set *, const struct timeval *);
	int (PASCAL *ioctlsocket)(SOCKET, long, u_long *);
	int (PASCAL *getsockopt)(SOCKET, int, int, char *, int *);
	struct hostent *(PASCAL *gethostbyname)(const char *);
	int (PASCAL *fdisset)(SOCKET, fd_set *);
	int (PASCAL *startup)(WORD, LPWSADATA);
} ws;

static const WCHAR *const ws_names[] = {
	L"socket", L"closesocket", L"connect", L"send", L"recv", L"sendto", L"recvfrom",
	L"select", L"ioctlsocket", L"getsockopt", L"gethostbyname", L"__WSAFDIsSet", L"WSAStartup"
};

/* 1 when every call was found and WSAStartup ran. */
static int
ws_load(void)
{
	static int state;      /* 0 not tried, 1 loaded, 2 failed */
	FARPROC *slot;
	HMODULE m;
	WSADATA wd;
	int i;

	if (state == 0) {
		state = 2;
		m = LoadLibraryW(L"winsock.dll");
		if (m == NULL) {
			m = LoadLibraryW(L"ws2.dll");
		}
		if (m != NULL) {
			slot = (FARPROC *)&ws;
			for (i = 0; i < (int)(sizeof ws_names / sizeof ws_names[0]); i++) {
				slot[i] = GetProcAddressW(m, ws_names[i]);
				if (slot[i] == NULL) {
					break;
				}
			}
			if (i == (int)(sizeof ws_names / sizeof ws_names[0]) && ws.startup(MAKEWORD(1, 1), &wd) == 0) {
				state = 1;
			}
		}
	}
	return state == 1;
}

static u_short
ws_htons(u_short v)
{
	return (u_short)((v >> 8) | (v << 8));
}

#define socket ws.socket
#define closesocket ws.closesocket
#define connect ws.connect
#define send ws.send
#define recv ws.recv
#define sendto ws.sendto
#define recvfrom ws.recvfrom
#define select ws.select
#define ioctlsocket ws.ioctlsocket
#define getsockopt ws.getsockopt
#define gethostbyname ws.gethostbyname
#define __WSAFDIsSet ws.fdisset
#undef htons
#define htons ws_htons

/*
 * RAS by name from coredll too, as its ordinals aren't the same on every
 * CE. A call this CE lacks fails with ERROR_CALL_NOT_IMPLEMENTED.
 */
#define RAS_FN(ret, name, args, call, wname) \
	static ret ras_##name args \
	{ \
		static ret (*fn) args; \
		static int tried; \
		if (!tried) { \
			tried = 1; \
			fn = (ret (*) args)core_proc(wname); \
		} \
		return fn != NULL ? fn call : ERROR_CALL_NOT_IMPLEMENTED; \
	}
RAS_FN(DWORD, RasDial, (LPRASDIALEXTENSIONS e, LPTSTR pb, LPRASDIALPARAMS p, DWORD t, LPVOID n,
	LPHRASCONN c), (e, pb, p, t, n, c), L"RasDial")
RAS_FN(DWORD, RasHangUp, (HRASCONN c), (c), L"RasHangUp")
RAS_FN(DWORD, RasEnumConnections, (LPRASCONN c, LPDWORD cb, LPDWORD n), (c, cb, n), L"RasEnumConnections")
RAS_FN(DWORD, RasEnumEntries, (LPWSTR r, LPWSTR pb, LPRASENTRYNAME e, LPDWORD cb, LPDWORD n),
	(r, pb, e, cb, n), L"RasEnumEntries")
RAS_FN(DWORD, RasGetConnectStatus, (HRASCONN c, LPRASCONNSTATUS st), (c, st), L"RasGetConnectStatus")
RAS_FN(DWORD, RasGetEntryDialParams, (LPWSTR pb, LPRASDIALPARAMS p, LPBOOL saved), (pb, p, saved),
	L"RasGetEntryDialParams")
RAS_FN(DWORD, RasGetEntryProperties, (LPWSTR pb, LPWSTR e, LPBYTE b, LPDWORD cb, LPBYTE d, LPDWORD cd),
	(pb, e, b, cb, d, cd), L"RasGetEntryProperties")
#define RasDial ras_RasDial
#define RasHangUp ras_RasHangUp
#define RasEnumConnections ras_RasEnumConnections
#define RasEnumEntries ras_RasEnumEntries
#define RasGetConnectStatus ras_RasGetConnectStatus
#define RasGetEntryDialParams ras_RasGetEntryDialParams
#define RasGetEntryProperties ras_RasGetEntryProperties
#define V_EXTRA 24
#else
/* In coredll on CE 2.0 but not in these SDK headers: the kernel random number and idle ms. */
DWORD Random(void);
DWORD GetIdleTime(void);
#define V_EXTRA 16
#endif

#define PATH_MAX_W  MAX_PATH
#define MAX_STORES  8
#define POOL_LEN    32

#ifdef PM_CE_WM
static WCHAR root[PATH_MAX_W] = L"\\My Documents\\pMail";
static WCHAR seed_file[PATH_MAX_W] = L"\\My Documents\\pMail\\seed.bin";
#else
static WCHAR root[PATH_MAX_W] = L"\\pMail";
static WCHAR seed_file[PATH_MAX_W] = L"\\pMail\\seed.bin";
#endif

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

#ifdef PM_CE_TEST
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
#endif

void
pm_ce_stir(unsigned long v)
{
	pool[pool_pos] ^= GetTickCount() ^ (v << 8) ^ (pool_count << 24);
	pool_pos = (pool_pos + 1) % POOL_LEN;
	pool_count++;
}

/* Socket waits ask pm_prog this often, so Escape stops them. */
#define SLICE_MS     100UL
/* and check the link every this many slices. */
#define LINK_SLICES  10
/* Largest single send. */
#define SEND_MAX     4096
#define MAX_SOCKS    8
/* Longest host name, as PM_TLS_HOST_MAX. */
#define HOST_MAX     64
/* Tries per DNS server, and the wait for each when there's no limit. */
#define DNS_TRIES    2
#define DNS_TRY_MS   5000UL
/* dns_lookup couldn't start (no server found, no UDP socket). */
#define DNS_NOT_RUN  1

/* ---- the link: Remote Networking (RAS) ---- */

/*
 * CE 2.0 exports the RAS API from coredll: RasEnumEntries, RasDial,
 * RasGetConnectStatus, RasEnumConnections, RasHangUp, RasGetEntryProperties
 * and RasSetEntryProperties. pMail can make an entry and dial it itself, or
 * use a connection the user started from Remote Networking.
 */

/* The RAS connection pMail dialled or found, and whether it dialled it. */
static HRASCONN ras_conn;
static int ras_ours;
static HWND ras_win;
void *pm_ce_inst;
static DWORD ras_state, ras_error;

void (*pm_ce_log)(const char *msg);

static void
say(const char *msg)
{
	if (pm_ce_log != NULL) {
		pm_ce_log(msg);
	}
}

/* ASCII to wide into a fixed field, cut to max - 1. */
static void
wcopy(WCHAR *out, int max, const char *s)
{
	int i;

	for (i = 0; s != NULL && s[i] && i + 1 < max; i++) {
		out[i] = (WCHAR)(unsigned char)s[i];
	}
	out[i] = 0;
}

static void
narrow(char *out, int max, const WCHAR *w)
{
	int i;

	for (i = 0; w[i] && i + 1 < max; i++) {
		out[i] = w[i] < 128 ? (char)w[i] : '?';
	}
	out[i] = 0;
}

static const char *ras_state_name(DWORD s);

/* RasDial's WM_RASDIALEVENT: wParam the state, lParam the error. Logs each one. */
static LRESULT CALLBACK
ras_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	char line[60];

	if (msg == WM_RASDIALEVENT) {
		ras_state = (DWORD)wp;
		ras_error = (DWORD)lp;
		sprintf(line, "Dial: %s (%lu)", ras_state_name(ras_state), (unsigned long)ras_state);
		say(line);
		return 0;
	}
	return DefWindowProcW(w, msg, wp, lp);
}

/* The connected RAS connection, if there is one (any entry). */
static HRASCONN
ras_connected(char *name, int max)
{
	RASCONN rc[4];
	RASCONNSTATUS st;
	DWORD size, n, i;

	memset(rc, 0, sizeof rc);
	rc[0].dwSize = sizeof rc[0];
	size = sizeof rc;
	n = 0;
	if (RasEnumConnections(rc, &size, &n) != 0) {
		return NULL;
	}
	for (i = 0; i < n && i < 4; i++) {
		memset(&st, 0, sizeof st);
		st.dwSize = sizeof st;
		if (RasGetConnectStatus(rc[i].hrasconn, &st) == 0 && st.rasconnstate == RASCS_Connected) {
			if (name != NULL) {
				narrow(name, max, rc[i].szEntryName);
			}
			return rc[i].hrasconn;
		}
	}
	return NULL;
}

int
pm_ce_link_state(void)
{
	RASCONNSTATUS st;

	if (ras_conn == NULL) {
		ras_conn = ras_connected(NULL, 0);
		return ras_conn != NULL ? PM_CE_LINK_UP : PM_CE_LINK_NONE;
	}
	memset(&st, 0, sizeof st);
	st.dwSize = sizeof st;
	if (RasGetConnectStatus(ras_conn, &st) != 0) {
		ras_conn = NULL;
		ras_ours = 0;
		return PM_CE_LINK_DOWN;
	}
	if (st.rasconnstate == RASCS_Connected) {
		return PM_CE_LINK_UP;
	}
	return st.rasconnstate == RASCS_Disconnected || st.dwError != 0
		? PM_CE_LINK_DOWN : PM_CE_LINK_DIALLING;
}

int
pm_ce_ras_entries(char *out, unsigned long max)
{
	RASENTRYNAME e[16];
	DWORD size, n, i;
	unsigned long at;
	char name[RAS_MaxEntryName + 1];

	memset(e, 0, sizeof e);
	e[0].dwSize = sizeof e[0];
	size = sizeof e;
	n = 0;
	if (max > 0) {
		out[0] = 0;
	}
	if (RasEnumEntries(NULL, NULL, e, &size, &n) != 0) {
		return -1;
	}
	at = 0;
	for (i = 0; i < n && i < 16; i++) {
		narrow(name, sizeof name, e[i].szEntryName);
		if (at + strlen(name) + 2 < max) {
			if (at > 0) {
				out[at++] = ',';
			}
			strcpy(out + at, name);
			at += strlen(name);
		}
	}
	return (int)n;
}

#ifdef PM_CE_TEST
int
pm_ce_ras_make(const char *entry, const char *type, const char *device,
	const char *phone)
{
	RASENTRY re;
	RASDIALPARAMS dp;
	WCHAR name[RAS_MaxEntryName + 1];
	DWORD r;

	wcopy(name, RAS_MaxEntryName + 1, entry);
	memset(&re, 0, sizeof re);
	re.dwSize = sizeof re;
	re.dwfOptions = RASEO_RemoteDefaultGateway | RASEO_IpHeaderCompression
		| RASEO_SwCompression;
	re.dwCountryID = 1;
	re.dwCountryCode = 1;
	wcopy(re.szLocalPhoneNumber, RAS_MaxPhoneNumber + 1, phone);
	re.dwfNetProtocols = RASNP_Ip;
	re.dwFramingProtocol = RASFP_Ppp;
	wcopy(re.szDeviceType, RAS_MaxDeviceType + 1, type);
	wcopy(re.szDeviceName, RAS_MaxDeviceName + 1, device);
	r = RasSetEntryProperties(NULL, name, (LPBYTE)&re, sizeof re, NULL, 0);
	if (r != 0) {
		return (int)r;
	}
	memset(&dp, 0, sizeof dp);
	dp.dwSize = sizeof dp;
	wcscpy(dp.szEntryName, name);
	return (int)RasSetEntryDialParams(NULL, &dp, FALSE);
}

static void CALLBACK
line_cb(DWORD dev, DWORD msg, DWORD inst, DWORD p1, DWORD p2, DWORD p3)
{
	(void)dev; (void)msg; (void)inst; (void)p1; (void)p2; (void)p3;
}

int
pm_ce_lines(char *out, unsigned long max)
{
	HLINEAPP app;
	DWORD n, i, ver;
	LINEEXTENSIONID ext;
	LINEDEVCAPS *caps;
	DWORD buf[256];
	char name[64];
	unsigned long at;

	if (max > 0) {
		out[0] = 0;
	}
	n = 0;
	if (lineInitialize(&app, (HINSTANCE)pm_ce_inst, line_cb, L"pMail", &n) != 0) {
		return -1;
	}
	at = 0;
	for (i = 0; i < n; i++) {
		if (lineNegotiateAPIVersion(app, i, 0x00010003, 0x00020000, &ver, &ext) != 0) {
			continue;
		}
		caps = (LINEDEVCAPS *)buf;
		memset(buf, 0, sizeof buf);
		caps->dwTotalSize = sizeof buf;
		if (lineGetDevCaps(app, i, ver, 0, caps) != 0 || caps->dwLineNameSize == 0) {
			continue;
		}
		narrow(name, sizeof name, (WCHAR *)((char *)caps + caps->dwLineNameOffset));
		if (at + strlen(name) + 2 < max) {
			if (at > 0) {
				out[at++] = ',';
			}
			strcpy(out + at, name);
			at += strlen(name);
		}
	}
	lineShutdown(app);
	return (int)n;
}
#endif

static const char *
ras_state_name(DWORD s)
{
	switch (s) {
	case RASCS_OpenPort: return "opening the port";
	case RASCS_PortOpened: return "port open";
	case RASCS_ConnectDevice: return "dialling";
	case RASCS_DeviceConnected: return "connected to the modem";
	case RASCS_AllDevicesConnected: return "starting PPP";
	case RASCS_Authenticate: return "logging on";
	case RASCS_AuthNotify: return "logon answer";
	case RASCS_AuthProject: return "setting up IP";
	case RASCS_Authenticated: return "logged on";
	case RASCS_Connected: return "connected";
	case RASCS_Disconnected: return "disconnected";
	default: return "working";
	}
}

#ifdef PM_CE_WM
/*
 * The Connection Manager (cellcore.dll, Pocket PC 2002 on), found at run
 * time. Its header isn't in the eVC 3 SDK, so what's used is declared here.
 * pMail asks for the Internet network and waits for it, polling the status
 * as the RAS dial does.
 */
typedef struct {
	DWORD cbSize;
	DWORD dwParams;
	DWORD dwFlags;
	DWORD dwPriority;
	BOOL bExclusive;
	BOOL bDisabled;
	GUID guidDestNet;
	HWND hWnd;
	UINT uMsg;
	LPARAM lParam;
	ULONG ulMaxCost;
	ULONG ulMinRcvBw;
	ULONG ulMaxConnLatency;
} CM_INFO;

#define CM_PARAM_GUIDDESTNET    0x1
#define CM_PRIORITY_USER        0x08000
#define CM_STATUS_CONNECTED     0x10

/* IID_DestNetInternet */
static const GUID cm_internet = { 0x436ef144, 0xb4fb, 0x4863,
	{ 0xa0, 0x41, 0x8f, 0x90, 0x5a, 0x62, 0xc5, 0x72 } };

static HRESULT (*cm_establish)(CM_INFO *info, HANDLE *conn);
static HRESULT (*cm_status_fn)(HANDLE conn, DWORD *status);
static HRESULT (*cm_release)(HANDLE conn, LONG cache);
static HANDLE cm_conn;
static int cm_tried;

static int
cm_load(void)
{
	HMODULE m;

	if (!cm_tried) {
		cm_tried = 1;
		m = LoadLibraryW(L"cellcore.dll");
		if (m != NULL) {
			cm_establish = (HRESULT (*)(CM_INFO *, HANDLE *))
				GetProcAddressW(m, L"ConnMgrEstablishConnection");
			cm_status_fn = (HRESULT (*)(HANDLE, DWORD *))GetProcAddressW(m, L"ConnMgrConnectionStatus");
			cm_release = (HRESULT (*)(HANDLE, LONG))GetProcAddressW(m, L"ConnMgrReleaseConnection");
			if (cm_establish == NULL || cm_status_fn == NULL || cm_release == NULL) {
				cm_establish = NULL;
			}
		}
	}
	return cm_establish != NULL;
}

static DWORD
cm_status(void)
{
	DWORD st;

	st = 0;
	if (cm_conn == NULL || cm_status_fn(cm_conn, &st) != S_OK) {
		return 0;
	}
	return st;
}

/* Waiting states are 0x40-0x42 and 0x80 up; 0x20-0x3f and 0x43-0x7f are failures. */
static int
cm_failed(DWORD st)
{
	return (st >= 0x20 && st < 0x40) || (st >= 0x43 && st < 0x80);
}

static void
cm_close(void)
{
	if (cm_conn != NULL) {
		cm_release(cm_conn, 0);
		cm_conn = NULL;
	}
}

/*
 * Asks for the Internet and waits within timeout_ms (0: no limit). A
 * failure is logged and left to the connect, as a network card may still
 * get through.
 */
static int
cm_open(unsigned long timeout_ms)
{
	CM_INFO ci;
	DWORD start, st;
	char msg[48];

	if (cm_conn != NULL && cm_status() == CM_STATUS_CONNECTED) {
		return PM_OK;
	}
	cm_close();
	memset(&ci, 0, sizeof ci);
	ci.cbSize = sizeof ci;
	ci.dwParams = CM_PARAM_GUIDDESTNET;
	ci.dwPriority = CM_PRIORITY_USER;
	ci.guidDestNet = cm_internet;
	say("Connecting to the Internet");
	if (cm_establish(&ci, &cm_conn) != S_OK) {
		cm_conn = NULL;
		say("Connection Manager: no connection");
		return PM_OK;
	}
	start = GetTickCount();
	for (;;) {
		if (pm_prog(PM_PROG_ALIVE, 0, 0)) {
			cm_close();
			return PM_ERR_CANCEL;
		}
		st = cm_status();
		if (st == CM_STATUS_CONNECTED) {
			sprintf(msg, "Connected in %lu ms", (unsigned long)(GetTickCount() - start));
			say(msg);
			return PM_OK;
		}
		if (cm_failed(st)) {
			sprintf(msg, "Connection Manager: status %lx", (unsigned long)st);
			say(msg);
			cm_close();
			return PM_OK;
		}
		if (timeout_ms != 0 && GetTickCount() - start >= timeout_ms) {
			say("Connection Manager: no connection in time");
			cm_close();
			return PM_ERR_TIMEOUT;
		}
		Sleep(SLICE_MS);
	}
}
#endif

/* CE closes the IR port about 1 s after a hang-up, and a dial inside that fails. */
#define REDIAL_MS 3000UL
static DWORD last_hangup;
static int have_hangup;

int
pm_ce_net_open(const char *entry, unsigned long timeout_ms)
{
	RASDIALPARAMS dp;
	WNDCLASSW wc;
	BOOL saved;
	DWORD r, start;
	char msg[80], name[RAS_MaxEntryName + 1];
	int st;

	st = pm_ce_link_state();
	if (st == PM_CE_LINK_UP) {
		if (ras_conn != NULL && !ras_ours) {
			ras_connected(name, sizeof name);
			sprintf(msg, "Using the connection %s", name);
			say(msg);
		}
		return PM_OK;
	}
#ifdef PM_CE_WM
	if (cm_load()) {
		return cm_open(timeout_ms);
	}
#endif
	if (entry == NULL || entry[0] == 0) {
		/* Nothing to dial: maybe a network card, which RAS doesn't see. */
		return PM_OK;
	}
	if (ras_win == NULL) {
		memset(&wc, 0, sizeof wc);
		wc.lpfnWndProc = ras_proc;
		wc.hInstance = (HINSTANCE)pm_ce_inst;
		wc.lpszClassName = L"pMailRas";
		RegisterClassW(&wc);
		ras_win = CreateWindowExW(0, L"pMailRas", L"", 0, 0, 0, 0, 0, NULL, NULL,
			wc.hInstance, NULL);
		if (ras_win == NULL) {
			return PM_ERR_CONNECT;
		}
	}
	memset(&dp, 0, sizeof dp);
	dp.dwSize = sizeof dp;
	wcopy(dp.szEntryName, RAS_MaxEntryName + 1, entry);
	saved = FALSE;
	RasGetEntryDialParams(NULL, &dp, &saved);
	sprintf(msg, "Dialling %s", entry);
	say(msg);
	while (have_hangup && GetTickCount() - last_hangup < REDIAL_MS) {
		if (pm_prog(PM_PROG_ALIVE, 0, 0)) {
			return PM_ERR_CANCEL;
		}
		Sleep(SLICE_MS);
	}
	ras_conn = NULL;
	ras_state = RASCS_OpenPort;
	ras_error = 0;
	r = RasDial(NULL, NULL, &dp, 0xFFFFFFFFUL, ras_win, &ras_conn);
	memset(&dp, 0, sizeof dp);   /* the password, if the entry kept one */
	if (r != 0) {
		sprintf(msg, "RasDial: error %lu", (unsigned long)r);
		say(msg);
		if (ras_conn != NULL) {
			RasHangUp(ras_conn);
			last_hangup = GetTickCount();
			have_hangup = 1;
			ras_conn = NULL;
		}
		return PM_ERR_CONNECT;
	}
	ras_ours = 1;
	start = GetTickCount();
	for (;;) {
		/* pm_prog pumps messages, so WM_RASDIALEVENT gets here too. */
		if (pm_prog(PM_PROG_ALIVE, 0, 0)) {
			pm_ce_net_close();
			return PM_ERR_CANCEL;
		}
		st = pm_ce_link_state();
		if (st == PM_CE_LINK_UP) {
			sprintf(msg, "Dial: up in %lu ms", (unsigned long)(GetTickCount() - start));
			say(msg);
			return PM_OK;
		}
		if (st == PM_CE_LINK_DOWN || ras_error != 0) {
			sprintf(msg, "Dial: failed, error %lu", (unsigned long)ras_error);
			say(msg);
			pm_ce_net_close();
			return PM_ERR_CONNECT;
		}
		if (timeout_ms != 0 && GetTickCount() - start >= timeout_ms) {
			say("Dial: no connection in time");
			pm_ce_net_close();
			return PM_ERR_TIMEOUT;
		}
		Sleep(SLICE_MS);
	}
}

void
pm_ce_net_close(void)
{
	DWORD start;

#ifdef PM_CE_WM
	cm_close();
#endif
	if (ras_conn != NULL && ras_ours) {
		RasHangUp(ras_conn);
		last_hangup = GetTickCount();
		have_hangup = 1;
		/* The port stays busy until the hang-up is through. */
		start = GetTickCount();
		while (pm_ce_link_state() != PM_CE_LINK_DOWN && GetTickCount() - start < 5000) {
			MSG msg;

			/* Windows still paint; keys and taps wait their turn. */
			if (PeekMessageW(&msg, NULL, WM_PAINT, WM_PAINT, PM_REMOVE)) {
				DispatchMessageW(&msg);
			} else {
				Sleep(50);
			}
		}
	}
	ras_conn = NULL;
	ras_ours = 0;
}

int
pm_plat_link_up(void)
{
#ifdef PM_CE_TEST
	if (pm_host_link_down) {
		return 0;
	}
#endif
#ifdef PM_CE_WM
	if (cm_conn != NULL) {
		return !cm_failed(cm_status());
	}
#endif
	/* Only a RAS link pMail knows of can be seen to go down. */
	return ras_conn == NULL || pm_ce_link_state() != PM_CE_LINK_DOWN;
}

/* ---- sockets: Winsock 1.1 ---- */

/* pm_plat handles are indexes here; a SOCKET may not fit a positive long. */
static SOCKET socks[MAX_SOCKS];
static int socks_used[MAX_SOCKS];

static SOCKET
sock_of(long h)
{
	return h >= 0 && h < MAX_SOCKS && socks_used[h] ? socks[h] : INVALID_SOCKET;
}

static int
map_wsa(int e, int dflt)
{
	switch (e) {
	case WSAETIMEDOUT:
		return PM_ERR_TIMEOUT;
	case WSAECONNRESET:
	case WSAECONNABORTED:
		return PM_ERR_RESET;
	case WSAENOBUFS:
		return PM_ERR_NOMEM;
	default:
		return dflt;
	}
}

static void
say_err(const char *what, int e)
{
	char s[64];

	sprintf(s, "%s: Winsock error %ld", what, (long)e);
	say(s);
}

/*
 * Waits up to ms (0: no limit) for s to have data (or room, or a connect's
 * end, for write), asking pm_prog every SLICE_MS. PM_OK when it's ready,
 * PM_ERR_TIMEOUT, PM_ERR_CANCEL, PM_ERR_LOST when the link went, or an
 * error. *failed (if given) says a connect failed, from the except set.
 */
static int
wait_sock(SOCKET s, int write, unsigned long ms, int *failed)
{
	fd_set rd, wr, ex;
	struct timeval tv;
	DWORD start;
	int n, slices;

	if (failed != NULL) {
		*failed = 0;
	}
	start = GetTickCount();
	slices = 0;
	for (;;) {
		if (pm_prog(PM_PROG_ALIVE, 0, 0)) {
			return PM_ERR_CANCEL;
		}
		if (++slices >= LINK_SLICES) {
			slices = 0;
			if (!pm_plat_link_up()) {
				say("Link down while waiting");
				return PM_ERR_LOST;
			}
		}
		FD_ZERO(&rd);
		FD_ZERO(&wr);
		FD_ZERO(&ex);
		FD_SET(s, write ? &wr : &rd);
		FD_SET(s, &ex);
		tv.tv_sec = 0;
		tv.tv_usec = SLICE_MS * 1000;
		n = select(0, &rd, &wr, &ex, &tv);
		if (n > 0) {
			if (FD_ISSET(s, &ex)) {
				if (failed != NULL) {
					*failed = 1;
					return PM_OK;
				}
				return PM_ERR_LOST;
			}
			return PM_OK;
		}
		if (n < 0) {
			say_err("Select", WSAGetLastError());
			return map_wsa(WSAGetLastError(), PM_ERR_LOST);
		}
		if (ms != 0 && GetTickCount() - start >= ms) {
			return PM_ERR_TIMEOUT;
		}
	}
}

/* Connects without blocking, asking pm_prog in each wait so it can be stopped. */
static int
connect_sock(SOCKET s, struct sockaddr_in *addr, unsigned long ms)
{
	u_long on;
	DWORD start;
	int r, e, failed, len;

	on = 1;
	if (ioctlsocket(s, FIONBIO, &on) != 0) {
		/* Can't be stopped then, but it still connects. */
		say_err("Non-blocking", WSAGetLastError());
		if (connect(s, (struct sockaddr *)addr, sizeof *addr) != 0) {
			say_err("Connect", WSAGetLastError());
			return map_wsa(WSAGetLastError(), PM_ERR_CONNECT);
		}
		return PM_OK;
	}
	if (connect(s, (struct sockaddr *)addr, sizeof *addr) == 0) {
		return PM_OK;
	}
	e = WSAGetLastError();
	if (e != WSAEWOULDBLOCK && e != WSAEINPROGRESS) {
		say_err("Connect", e);
		return map_wsa(e, PM_ERR_CONNECT);
	}
	start = GetTickCount();
	for (;;) {
		r = wait_sock(s, 1, SLICE_MS, &failed);
		if (r == PM_ERR_CANCEL) {
			return r;
		}
		if (r == PM_ERR_LOST) {
			say("Link down while connecting");
			return PM_ERR_CONNECT;
		}
		if (r == PM_OK) {
			if (!failed) {
				return PM_OK;
			}
			e = 0;
			len = sizeof e;
			getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&e, &len);
			say_err("Connect", e);
			return map_wsa(e, PM_ERR_CONNECT);
		}
		if (r != PM_ERR_TIMEOUT) {
			return PM_ERR_CONNECT;
		}
		if (ms != 0 && GetTickCount() - start >= ms) {
			say("Connect: no answer in time");
			return PM_ERR_CONNECT;
		}
	}
}

/* A DNS query ID from the entropy pool and the clock. */
static unsigned short
dns_id(void)
{
	DWORD v;
	int i;

	v = GetTickCount() ^ (Random() << 16);
	for (i = 0; i < POOL_LEN; i++) {
		v = ((v << 5) | (v >> 27)) ^ pool[i];
	}
	return (unsigned short)(v ^ (v >> 16));
}

/* "a.b.c.d" (wide) to an address in network order, 0 if it isn't one. */
static DWORD
wide_ip(const WCHAR *w)
{
	char a[20];
	unsigned char ip[4];

	narrow(a, sizeof a, w);
	if (!pm_dns_ipv4(a, ip)) {
		return 0;
	}
	return *(DWORD *)ip;
}

static void
add_srv(DWORD *srv, int *n, DWORD v)
{
	if (v != 0 && v != 0xFFFFFFFFUL && *n < 2 && (*n == 0 || srv[0] != v)) {
		srv[(*n)++] = v;
	}
}

/*
 * The DNS servers TCP/IP was given: HKLM\Comm\<adapter>\Parms\TcpIp\DNS
 * (REG_MULTI_SZ, or a string), the PPP adapter's from IPCP first if it has
 * them, then the connected RAS entry's own if it sets them.
 */
static int
dns_servers(DWORD srv[2])
{
	WCHAR key[80], sub[40], val[64];
	RASENTRY re;
	RASCONN rc[1];
	HKEY comm, k;
	DWORD i, len, type, size, n1;
	WCHAR *p;
	int n;

	n = 0;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Comm", 0, 0, &comm) == ERROR_SUCCESS) {
		for (i = 0; n < 2; i++) {
			len = sizeof sub / sizeof sub[0];
			if (RegEnumKeyExW(comm, i, sub, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) {
				break;
			}
			wsprintfW(key, L"Comm\\%s\\Parms\\TcpIp", sub);
			if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, 0, &k) != ERROR_SUCCESS) {
				continue;
			}
			size = sizeof val - sizeof val[0];
			memset(val, 0, sizeof val);
			if (RegQueryValueExW(k, L"DNS", NULL, &type, (BYTE *)val, &size) == ERROR_SUCCESS
				&& (type == REG_MULTI_SZ || type == REG_SZ))
			{
				for (p = val; *p && p < val + 60; p += wcslen(p) + 1) {
					add_srv(srv, &n, wide_ip(p));
				}
			}
			RegCloseKey(k);
		}
		RegCloseKey(comm);
	}
	if (n < 2 && ras_conn != NULL) {
		memset(rc, 0, sizeof rc);
		rc[0].dwSize = sizeof rc[0];
		size = sizeof rc;
		n1 = 0;
		memset(&re, 0, sizeof re);
		re.dwSize = sizeof re;
		size = sizeof rc;
		if (RasEnumConnections(rc, &size, &n1) == 0 && n1 > 0) {
			size = sizeof re;
			if (RasGetEntryProperties(NULL, rc[0].szEntryName, (LPBYTE)&re, &size, NULL, NULL) == 0
				&& (re.dwfOptions & RASEO_SpecificNameServers))
			{
				add_srv(srv, &n, *(DWORD *)&re.ipaddrDns);
				add_srv(srv, &n, *(DWORD *)&re.ipaddrDnsAlt);
			}
		}
	}
	return n;
}

static unsigned char dns_msg[PM_DNS_MSG_MAX];

/*
 * Looks host up over UDP, each server asked DNS_TRIES times in turn within
 * ms (0: DNS_TRY_MS a try), waiting with wait_sock so Escape stops it.
 * PM_OK with the address in addr, a PM_ERR_ code, or DNS_NOT_RUN when it
 * couldn't start. As palm/plat_palm.c's dns_lookup.
 */
static int
dns_lookup(const char *host, unsigned char addr[4], unsigned long ms)
{
	unsigned char q[PM_DNS_QUERY_MAX(HOST_MAX)];
	struct sockaddr_in to, from;
	unsigned char *b;
	char msg[48];
	DWORD srv[2], start, tstart, gone, each;
	SOCKET s;
	unsigned short id;
	int nsrv, qlen, i, tries, r, res, n, fromlen;
	u_long on;

	nsrv = dns_servers(srv);
	if (nsrv == 0) {
		say("DNS: no server found, Winsock looks it up");
		return DNS_NOT_RUN;
	}
	id = dns_id();
	qlen = pm_dns_query(q, sizeof q, host, id);
	if (qlen < 0) {
		return PM_ERR_DNS;
	}
	s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s == INVALID_SOCKET) {
		say_err("DNS socket", WSAGetLastError());
		return DNS_NOT_RUN;
	}
	on = 1;
	ioctlsocket(s, FIONBIO, &on);
	start = GetTickCount();
	tries = nsrv * DNS_TRIES;
	res = PM_ERR_TIMEOUT;
	for (i = 0; i < tries; i++) {
		each = DNS_TRY_MS;
		if (ms != 0) {
			gone = GetTickCount() - start;
			if (gone >= ms) {
				break;
			}
			each = (ms - gone) / (tries - i);
		}
		b = (unsigned char *)&srv[i % nsrv];
		sprintf(msg, "Asking DNS server %u.%u.%u.%u", b[0], b[1], b[2], b[3]);
		say(msg);
		memset(&to, 0, sizeof to);
		to.sin_family = AF_INET;
		to.sin_port = htons(53);
		to.sin_addr.s_addr = srv[i % nsrv];
		if (sendto(s, (char *)q, qlen, 0, (struct sockaddr *)&to, sizeof to) != qlen) {
			say_err("DNS send", WSAGetLastError());
			res = PM_ERR_DNS;
			continue;
		}
		tstart = GetTickCount();
		for (;;) {
			gone = GetTickCount() - tstart;
			if (gone >= each) {
				res = PM_ERR_TIMEOUT;
				break;
			}
			r = wait_sock(s, 0, each - gone, NULL);
			if (r == PM_ERR_TIMEOUT) {
				res = r;
				break;
			}
			if (r != PM_OK) {
				res = r;
				goto done;
			}
			memset(&from, 0, sizeof from);
			fromlen = sizeof from;
			n = recvfrom(s, (char *)dns_msg, sizeof dns_msg, 0, (struct sockaddr *)&from,
				&fromlen);
			if (n < 0) {
				if (WSAGetLastError() == WSAEWOULDBLOCK) {
					continue;
				}
				/* An ICMP unreachable, etc.: on to the next try. */
				say_err("DNS receive", WSAGetLastError());
				res = PM_ERR_DNS;
				break;
			}
			pm_ce_stir((unsigned long)n);
			if (from.sin_port != htons(53) || (from.sin_addr.s_addr != srv[0]
				&& (nsrv < 2 || from.sin_addr.s_addr != srv[1])))
			{
				continue;
			}
			r = pm_dns_reply(dns_msg, (unsigned long)n, host, id, addr);
			if (r == PM_OK || r == PM_ERR_DNS) {
				res = r;
				goto done;
			}
			if (r == PM_DNS_FAIL) {
				say("DNS: server failed");
				res = PM_ERR_DNS;
				break;
			}
		}
	}
done:
	closesocket(s);
	return res;
}

long
pm_plat_connect(const char *host, unsigned short port, unsigned long timeout_ms)
{
	struct sockaddr_in addr;
	struct hostent *he;
	unsigned char ip[4];
	char msg[24 + HOST_MAX];
	SOCKET s;
	long h;
	int cr;

	for (h = 0; h < MAX_SOCKS && socks_used[h]; h++) {
	}
	if (h == MAX_SOCKS) {
		return PM_ERR_NOMEM;
	}
	if (strlen(host) >= HOST_MAX) {
		return PM_ERR_PARAM;
	}
#ifdef PM_CE_ARM
	if (!ws_load()) {
		say("No Winsock");
		return PM_ERR_CONNECT;
	}
#endif
	sprintf(msg, "Looking up %s", host);
	say(msg);
	pm_ce_stir(1);
	if (!pm_dns_ipv4(host, ip)) {
		/* Winsock's own lookup has the hosts table, so names with no dot go there. */
		cr = DNS_NOT_RUN;
		if (strchr(host, '.') != NULL) {
			cr = dns_lookup(host, ip, timeout_ms);
		}
		if (cr != PM_OK && cr != DNS_NOT_RUN && cr != PM_ERR_DNS) {
			return cr;
		}
		if (cr != PM_OK) {
			he = gethostbyname(host);
			if (he == NULL || he->h_addr_list == NULL || he->h_addr_list[0] == NULL) {
				say_err("gethostbyname", WSAGetLastError());
				return PM_ERR_DNS;
			}
			memcpy(ip, he->h_addr_list[0], 4);
		}
	}
	pm_ce_stir(2);
	sprintf(msg, "Connecting to %u.%u.%u.%u port %u", ip[0], ip[1], ip[2], ip[3],
		(unsigned)port);
	say(msg);
	s = socket(AF_INET, SOCK_STREAM, 0);
	if (s == INVALID_SOCKET) {
		say_err("Socket", WSAGetLastError());
		return map_wsa(WSAGetLastError(), PM_ERR_CONNECT);
	}
	memset(&addr, 0, sizeof addr);
	addr.sin_family = AF_INET;
	addr.sin_port = htons(port);
	memcpy(&addr.sin_addr, ip, 4);
	cr = connect_sock(s, &addr, timeout_ms);
	if (cr != PM_OK) {
		closesocket(s);
		return cr;
	}
	pm_ce_stir(3);
	socks[h] = s;
	socks_used[h] = 1;
	return h;
}

long
pm_plat_send(long sock, const void *buf, unsigned long len, unsigned long timeout_ms)
{
	SOCKET s;
	DWORD start, gone;
	int n, r, e;

	s = sock_of(sock);
	if (s == INVALID_SOCKET) {
		return PM_ERR_PARAM;
	}
	if (len > SEND_MAX) {
		len = SEND_MAX;
	}
	start = GetTickCount();
	for (;;) {
		n = send(s, (const char *)buf, (int)len, 0);
		if (n > 0) {
			pm_ce_stir((unsigned long)n);
			return n;
		}
		e = n < 0 ? WSAGetLastError() : 0;
		if (n == 0 || e != WSAEWOULDBLOCK) {
			say_err("Send", e);
			return map_wsa(e, PM_ERR_LOST);
		}
		gone = GetTickCount() - start;
		if (timeout_ms != 0 && gone >= timeout_ms) {
			return PM_ERR_TIMEOUT;
		}
		r = wait_sock(s, 1, timeout_ms != 0 ? timeout_ms - gone : 0, NULL);
		if (r != PM_OK) {
			return r;
		}
	}
}

long
pm_plat_recv(long sock, void *buf, unsigned long len, unsigned long timeout_ms)
{
	SOCKET s;
	int n, r, e;

	s = sock_of(sock);
	if (s == INVALID_SOCKET) {
		return PM_ERR_PARAM;
	}
	if (len > 0x7FFF) {
		len = 0x7FFF;
	}
	for (;;) {
		r = wait_sock(s, 0, timeout_ms, NULL);
		if (r != PM_OK) {
			return r;
		}
		n = recv(s, (char *)buf, (int)len, 0);
		if (n > 0) {
			pm_ce_stir((unsigned long)n);
			return n;
		}
		if (n == 0) {
			return PM_ERR_CLOSED;
		}
		e = WSAGetLastError();
		if (e != WSAEWOULDBLOCK) {
			say_err("Receive", e);
			return map_wsa(e, PM_ERR_LOST);
		}
	}
}

void
pm_plat_close(long sock)
{
	SOCKET s;

	s = sock_of(sock);
	if (s != INVALID_SOCKET) {
		closesocket(s);
		socks_used[sock] = 0;
	}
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
	DWORD v[POOL_LEN + V_EXTRA];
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
#ifdef PM_CE_ARM
	/* CeGenRandom, WM5 on: 8 words from the kernel's generator. */
	{
		static BOOL (*gen)(DWORD len, BYTE *buf);
		static int tried;

		if (!tried) {
			tried = 1;
			gen = (BOOL (*)(DWORD, BYTE *))core_proc(L"CeGenRandom");
		}
		if (gen != NULL && gen(8 * sizeof v[0], (BYTE *)&v[k])) {
			k += 8;
		}
	}
#endif
	/* How far a loop gets before the tick moves: timer and bus jitter. */
	for (i = 0; i < 4 && k < POOL_LEN + V_EXTRA; i++) {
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

static int
exists(const WCHAR *path)
{
	return GetFileAttributesW(path) != 0xffffffffUL;
}

/* Record idx's path with ".tmp" (being written) or ".new" (whole, to take its place) added. */
static void
side_path(long h, unsigned long idx, const WCHAR *ext, WCHAR *out)
{
	wsprintfW(out, L"%s\\r%lu%s", stores[h].dir, idx, ext);
}

#define LEFT_MAX 4

/*
 * The store's count (one past its highest record, gaps and all), once what
 * a cut-short write left is dealt with: a .new takes its record's place
 * and a .tmp goes.
 */
static long
store_scan(long h)
{
	struct {
		unsigned long idx;
		int whole;
	} left[LEFT_MAX];
	WCHAR path[PATH_MAX_W], side[PATH_MAX_W];
	WIN32_FIND_DATAW fd;
	HANDLE fh;
	const WCHAR *p;
	unsigned long idx;
	long count = 0;
	int i, n = 0;

	wsprintfW(path, L"%s\\r*", stores[h].dir);
	fh = FindFirstFileW(path, &fd);
	if (fh == INVALID_HANDLE_VALUE) {
		return 0;
	}
	do {
		p = fd.cFileName + 1;
		if (*p < L'0' || *p > L'9') {
			continue;
		}
		for (idx = 0; *p >= L'0' && *p <= L'9'; p++) {
			idx = idx * 10 + (unsigned long)(*p - L'0');
		}
		if (*p == 0) {
			if ((long)idx >= count) {
				count = (long)idx + 1;
			}
		} else if ((!wcscmp(p, L".new") || !wcscmp(p, L".tmp")) && n < LEFT_MAX) {
			left[n].idx = idx;
			left[n++].whole = p[1] == L'n';
		}
	} while (FindNextFileW(fh, &fd));
	FindClose(fh);
	for (i = 0; i < n; i++) {
		side_path(h, left[i].idx, left[i].whole ? L".new" : L".tmp", side);
		if (!left[i].whole) {
			DeleteFileW(side);
			continue;
		}
		rec_path(h, left[i].idx, path);
		DeleteFileW(path);
		if (MoveFileW(side, path) && (long)left[i].idx >= count) {
			count = (long)left[i].idx + 1;
		}
	}
	return count;
}

long
pm_plat_store_open(const char *name)
{
	WCHAR wname[64];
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
	stores[h].count = store_scan(h);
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
		if (!ReadFile(f, buf, max < size ? max : size, &n, NULL) || n != (max < size ? max : size)) {
			CloseHandle(f);
			return PM_ERR_STORE;
		}
	}
	CloseHandle(f);
	*len = size;
	return PM_OK;
}

#ifdef PM_CE_TEST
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
#endif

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

/* A new file of a then b (b NULL: blen zeros). 1 once it's all written. */
static int
write_file(const WCHAR *path, const void *a, unsigned long alen, const void *b,
	unsigned long blen)
{
	static const unsigned char zeros[256];
	unsigned long k;
	HANDLE f;
	int ok;

	f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	if (f == INVALID_HANDLE_VALUE) {
		return 0;
	}
	ok = write_all(f, a, alen);
	if (b != NULL) {
		ok = ok && write_all(f, b, blen);
	} else {
		for (k = 0; ok && k < blen; k += sizeof zeros) {
			ok = write_all(f, zeros, blen - k < sizeof zeros ? blen - k : sizeof zeros);
		}
	}
	return CloseHandle(f) && ok;
}

#define STUB_MAX 4

/*
 * The record is written to rN.tmp, renamed rN.new once whole, and then
 * takes rN's place, so a write cut short leaves the old record or the new.
 */
int
pm_plat_store_put(long h, unsigned long idx, const void *a, unsigned long alen,
	const void *b, unsigned long blen)
{
	WCHAR path[PATH_MAX_W], tmp[PATH_MAX_W], whole[PATH_MAX_W];
	unsigned long old;
	int ok;

	if (!valid(h) || alen + blen > PM_STORE_REC_MAX || (long)idx > stores[h].count) {
		return PM_ERR_PARAM;
	}
	rec_path(h, idx, path);
	old = (long)idx < stores[h].count ? file_size(path) : 0;
#ifdef PM_CE_TEST
	/* The tests can make a write that needs more room fail, as on a full Palm. */
	if (alen + blen > old && (pm_plat_alloc_fails()
		|| (pm_posix_store_cap > 0
			&& store_bytes() - old + alen + blen > pm_posix_store_cap)))
	{
		return PM_ERR_STORE;
	}
#endif
	side_path(h, idx, L".tmp", tmp);
	side_path(h, idx, L".new", whole);
	ok = write_file(tmp, a, alen, b, blen);
	if (ok) {
		DeleteFileW(whole);
		ok = MoveFileW(tmp, whole);
	}
	if (ok) {
		DeleteFileW(path);
		if (!MoveFileW(whole, path)) {
			/* With rN gone, rN.new is the only copy: the next open takes it. */
			if (exists(path) || (long)idx == stores[h].count) {
				DeleteFileW(whole);
			}
			return PM_ERR_STORE;
		}
	} else {
		DeleteFileW(tmp);
		/*
		 * No room for two copies, so the store is full and the old record
		 * stays. Only a stub as small as the cache's free record is written
		 * in place, as what it replaces is being thrown away and a full
		 * cache can't be trimmed without it.
		 */
		if (alen + blen > STUB_MAX || alen + blen > old
			|| !write_file(path, a, alen, b, blen))
		{
			return PM_ERR_STORE;
		}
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
		side_path(h, (unsigned long)stores[h].count, L".new", path);
		DeleteFileW(path);
	}
	return PM_OK;
}

/*
 * Takes record idx out, the ones after it moving down by a rename each, so
 * a cut-short remove leaves a gap and never two of a record.
 */
int
pm_ce_store_remove(long h, unsigned long idx)
{
	WCHAR from[PATH_MAX_W], to[PATH_MAX_W];
	long j;

	if (!valid(h) || (long)idx >= stores[h].count) {
		return PM_ERR_PARAM;
	}
	/*
	 * A .new left behind would replace whatever moves to its number, so it
	 * goes first. One that is its record's only copy takes its place.
	 */
	for (j = (long)idx; j < stores[h].count; j++) {
		rec_path(h, (unsigned long)j, to);
		side_path(h, (unsigned long)j, L".new", from);
		if (!exists(from)) {
			continue;
		}
		if (j == (long)idx || exists(to)) {
			if (!DeleteFileW(from)) {
				return PM_ERR_STORE;
			}
		} else if (!MoveFileW(from, to)) {
			return PM_ERR_STORE;
		}
	}
	rec_path(h, idx, to);
	if (!DeleteFileW(to) && exists(to)) {
		return PM_ERR_STORE;
	}
	for (j = (long)idx + 1; j < stores[h].count; j++) {
		rec_path(h, (unsigned long)j, from);
		rec_path(h, (unsigned long)(j - 1), to);
		/* A gap (no file to move) moves down with the rest. */
		if (!MoveFileW(from, to) && exists(from)) {
			return PM_ERR_STORE;
		}
	}
	stores[h].count--;
	return PM_OK;
}

void
pm_ce_store_delete(const char *name)
{
	WCHAR dir[PATH_MAX_W];
	long h;

	h = pm_plat_store_open(name);
	if (h < 0) {
		return;
	}
	pm_plat_store_cut(h, 0);
	wcscpy(dir, stores[h].dir);
	pm_plat_store_close(h);
	RemoveDirectoryW(dir);
}

int
pm_ce_store_exists(const char *name)
{
	WCHAR dir[PATH_MAX_W], wname[64];

	if (!widen(wname, 64, name) || wcslen(root) + wcslen(wname) + 2 > PATH_MAX_W) {
		return 0;
	}
	wsprintfW(dir, L"%s\\%s", root, wname);
	return GetFileAttributesW(dir) != 0xffffffffUL;
}

/* ---- the progress hook ---- */

#ifdef PM_CE_TEST
/*
 * A pm_prog_fn for the net tests: lets the window repaint, stirs input timing
 * into the entropy pool, and says stop when Escape is pressed.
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
#endif
