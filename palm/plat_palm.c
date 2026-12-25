/*
 * pm_plat on Palm OS 4: NetLib sockets, the RTC, tick-count entropy and
 * the random seed in a small database.
 */
#include <PalmOS.h>
#include "plat_palm.h"
#include "pm_plat.h"
#include "pm_conn.h"
#include "pm_prog.h"
#include "pm_dns.h"
#include "px.h"

#define SEED_DB_NAME  "pMail Seed"
#define SEED_DB_TYPE  'seed'
#define SEED_CREATOR  'RMRF'

/* Seconds from 1904-01-01 (Palm OS) to 1970-01-01. */
#define EPOCH_1904_TO_1970  2082844800UL

/* Largest single NetLibSend; NetLib takes a UInt16 length. */
#define SEND_MAX  4096

/* Socket waits ask pm_prog this often, so Escape or Cancel stops them. */
#define SLICE_MS  100UL

/* Socket waits check the link every this many slices. */
#define LINK_SLICES  10

/* Tries per DNS server, and the wait for each when there's no limit. */
#define DNS_TRIES    2
#define DNS_TRY_MS   5000UL

/* dns_lookup couldn't start (no server set, no UDP socket). */
#define DNS_NOT_RUN  1

/* Interfaces looked at, and how many can have their idle timeout held off. */
#define IF_MAX    4
#define KEEP_MAX  2

/* Tick samples gathered by pm_palm_stir, drained by pm_plat_entropy. */
#define POOL_LEN  32

UInt16 pm_palm_netref;
void (*pm_palm_status)(const char *msg);

static Boolean net_open;
static Boolean net_found;       /* pm_palm_netref is set */
static Boolean net_down;        /* NetLib said its interface has gone */
static UInt32 net_ticks, net_secs;  /* when the link was last known up and in use */

/*
 * Interfaces whose idle timeout pMail turns off: the user's seconds, kept
 * for the whole run so a 0 read after a reopen isn't taken as theirs, and
 * whether it's off now and still has to be put back.
 */
static struct {
	UInt32 creator;
	UInt16 instance;
	UInt16 secs;
	Boolean off;
} kept[KEEP_MAX];
static UInt16 kept_n;
static UInt32 pool[POOL_LEN];
static UInt16 pool_pos;
static UInt32 pool_count;
static NetHostInfoBufType hostbuf;
static UInt8 dns_msg[PM_DNS_MSG_MAX];

static void
status(const char *msg)
{
	if (pm_palm_status != NULL) {
		pm_palm_status(msg);
	}
}

#ifdef PM_PALM_TRACE
static void
trace(const char *what, long n, Err err)
{
	char s[48];

	StrPrintF(s, "%s %ld err 0x%lx t %lu", what, n, (unsigned long)err,
		(unsigned long)TimGetTicks());
	status(s);
}
#else
#define trace(what, n, err)
#endif

void
pm_palm_stir(UInt32 v)
{
	pool[pool_pos] ^= TimGetTicks() ^ (v << 8) ^ (pool_count << 24);
	pool_pos = (UInt16)((pool_pos + 1) % POOL_LEN);
	pool_count ++;
}

/* Turns a timeout in ms into NetLib ticks; 0 means no limit. */
static Int32
ticks_for(unsigned long ms)
{
	UInt32 tps;

	if (ms == 0) {
		return -1;
	}
	tps = SysTicksPerSecond();
	return (Int32)((ms / 1000) * tps + (ms % 1000) * tps / 1000 + 1);
}

/*
 * Errors that mean the link under NetLib (PPP over IR, etc.) has gone,
 * as after the device sleeps. They leave NetLib open with its
 * interface down, so pm_palm_net_open has to bring it up again.
 */
static Boolean
link_gone(Err err)
{
	switch (err) {
	case netErrNotOpen:
	case netErrNoInterfaces:
	case netErrInterfaceDown:
	case netErrInterfaceNotFound:
	case netErrPPPTimeout:
	case netErrPPPBroughtDown:
		return true;
	default:
		return false;
	}
}

static int
map_net_err(Err err, int dflt)
{
	if (link_gone(err)) {
		net_down = true;
	}
	switch (err) {
	case netErrTimeout:
	case netErrDNSTimeout:
		return PM_ERR_TIMEOUT;
	case netErrSocketClosedByRemote:
		return PM_ERR_RESET;
	case netErrSocketInputShutdown:
		return PM_ERR_CLOSED;
	case netErrOutOfMemory:
	case netErrDNSAllocationFailure:
		return PM_ERR_NOMEM;
	default:
		return dflt;
	}
}

static void
net_fine(void)
{
	net_ticks = TimGetTicks();
	net_secs = TimGetSeconds();
}

/*
 * Has the device slept since net_fine? Ticks stop in sleep and the RTC
 * doesn't. PPP over IrCOMM doesn't last a sleep, and NetLib may not
 * notice, so a link from before one is dialled again. net_fine runs on
 * each send and receive, so only a clock change or drift since the last
 * one counts.
 */
static Boolean
net_slept(void)
{
	UInt32 secs, ticks;

	secs = TimGetSeconds();
	if (secs < net_secs) {
		return false;
	}
	ticks = (TimGetTicks() - net_ticks) / SysTicksPerSecond();
	return secs - net_secs > ticks + 10;
}

/*
 * Is the link up? Down only when an attached interface other than
 * loopback answers that it's down and none answers up; one that can't be
 * asked counts as up, as does finding none. With keep set, also turns
 * off the idle timeout of each one (Prefs > Network > Details, 1 minute
 * usually), which otherwise takes PPP down under an open session, and
 * logs them.
 */
static Boolean
ifs_up(Boolean keep)
{
	UInt32 creator;
	UInt16 i, k, inst, len, secs, off;
	UInt8 up;
	Boolean any_up, any_down;
	char msg[48];

	any_up = any_down = false;
	for (i = 0; i < IF_MAX; i ++) {
		if (NetLibIFGet(pm_palm_netref, i, &creator, &inst) != errNone) {
			break;
		}
		if (creator == netIFCreatorLoop) {
			continue;
		}
		up = 0;
		len = sizeof up;
		if (NetLibIFSettingGet(pm_palm_netref, creator, inst, netIFSettingUp,
			&up, &len) != errNone || up)
		{
			any_up = true;
		} else {
			any_down = true;
		}
		if (!keep) {
			continue;
		}
		secs = 0;
		len = sizeof secs;
		if (NetLibIFSettingGet(pm_palm_netref, creator, inst,
			netIFSettingInactivityTimeout, &secs, &len) != errNone)
		{
			continue;
		}
		StrPrintF(msg, "Interface %lx %lu: up %lu, idle timeout %lu s",
			(unsigned long)creator, (unsigned long)inst, (unsigned long)up,
			(unsigned long)secs);
		status(msg);
		for (k = 0; k < kept_n; k ++) {
			if (kept[k].creator == creator && kept[k].instance == inst) {
				break;
			}
		}
		/* A 0 on one we've seen is our own, left from before a reopen. */
		if (secs == 0 && k < kept_n) {
			kept[k].off = true;
			continue;
		}
		if (secs == 0 || (pm_palm_debug_flags & PM_PALM_DEBUG_IDLE)) {
			continue;
		}
		if (k == kept_n) {
			if (kept_n == KEEP_MAX) {
				continue;
			}
			kept[k].creator = creator;
			kept[k].instance = inst;
			kept_n ++;
		}
		kept[k].secs = secs;
		off = 0;
		kept[k].off = NetLibIFSettingSet(pm_palm_netref, creator, inst,
			netIFSettingInactivityTimeout, &off, sizeof off) == errNone;
	}
	return any_up || !any_down;
}

/*
 * Puts back the idle timeouts ifs_up turned off. One that can't be put
 * back (its interface gone, after a sleep) stays marked, for the next
 * reopen or the close on exit.
 */
static void
ifs_restore(void)
{
	UInt16 i;
	Err err;
	char msg[48];

	if (!net_found) {
		return;
	}
	for (i = 0; i < kept_n; i ++) {
		if (!kept[i].off) {
			continue;
		}
		err = NetLibIFSettingSet(pm_palm_netref, kept[i].creator,
			kept[i].instance, netIFSettingInactivityTimeout, &kept[i].secs,
			sizeof kept[i].secs);
		if (err == errNone) {
			kept[i].off = false;
			StrPrintF(msg, "Interface %lx %lu: idle timeout back to %lu s",
				(unsigned long)kept[i].creator, (unsigned long)kept[i].instance,
				(unsigned long)kept[i].secs);
		} else {
			StrPrintF(msg, "Interface %lx %lu: timeout not put back 0x%lx",
				(unsigned long)kept[i].creator, (unsigned long)kept[i].instance,
				(unsigned long)err);
		}
		status(msg);
	}
}

/* Is any idle timeout still to be put back? */
static Boolean
ifs_pending(void)
{
	UInt16 i;

	for (i = 0; i < kept_n; i ++) {
		if (kept[i].off) {
			return true;
		}
	}
	return false;
}

/* The link is gone if NetLib said so, the device slept or no interface is up. */
int
pm_plat_link_up(void)
{
	if (!net_open || net_down || net_slept()) {
		return 0;
	}
	if (!ifs_up(false)) {
		net_down = true;
		return 0;
	}
	return 1;
}

Err
pm_palm_net_open(void)
{
	UInt16 iferr;
	Err err;

	if (net_open && !net_down && !net_slept()) {
		UInt8 up;

		/* Checks the link, dialling again if it has dropped. */
		up = 0;
		iferr = 0;
		err = NetLibConnectionRefresh(pm_palm_netref, true, &up, &iferr);
		if (err == errNone && iferr == 0 && up) {
			ifs_up(true);
			net_fine();
			return errNone;
		}
	}
	if (net_open) {
		/* Down and not back: close at once and open afresh. */
		ifs_restore();
		NetLibClose(pm_palm_netref, true);
		net_open = false;
	}
	net_down = false;
	err = SysLibFind("Net.lib", &pm_palm_netref);
	if (err != errNone) {
		return err;
	}
	net_found = true;
	iferr = 0;
	err = NetLibOpen(pm_palm_netref, &iferr);
	if (err == netErrAlreadyOpen) {
		err = errNone;
	}
	if (err == errNone && iferr != 0) {
		ifs_restore();
		NetLibClose(pm_palm_netref, true);
		return iferr;
	}
	if (err == errNone) {
		net_open = true;
		ifs_up(true);
		net_fine();
	}
	return err;
}

/*
 * Closes NetLib, putting the idle timeouts back first. One left after a
 * failed reopen gets one more try, which NetLib may refuse when it isn't
 * open.
 */
void
pm_palm_net_close(void)
{
	if (net_open) {
		ifs_restore();
		NetLibClose(pm_palm_netref, false);
		net_open = false;
		net_down = false;
	}
	if (ifs_pending()) {
		ifs_restore();
	}
}

static void say_err(const char *what, Err err);

/*
 * Waits up to ms (0: no limit) for sock to have data (or room, for a
 * connect), asking pm_prog every SLICE_MS. PM_OK when it's ready,
 * PM_ERR_TIMEOUT, PM_ERR_CANCEL or the error.
 */
static int
wait_sock(NetSocketRef sock, Boolean write, unsigned long ms)
{
	NetFDSetType rd, wr, ex, *set;
	UInt32 start, tps, limit;
	UInt16 slices;
	Int16 n;
	Err err;

	tps = SysTicksPerSecond();
	start = TimGetTicks();
	limit = ms / 1000 * tps + ms % 1000 * tps / 1000;
	slices = 0;
	for (;;) {
		if (pm_prog(PM_PROG_ALIVE, 0, 0)) {
			return PM_ERR_CANCEL;
		}
		if (++ slices >= LINK_SLICES) {
			/* NetLib leaves the socket waiting when the interface goes down. */
			slices = 0;
			if (!pm_plat_link_up()) {
				status("Link down while waiting");
				return PM_ERR_LOST;
			}
		}
		netFDZero(&rd);
		netFDZero(&wr);
		netFDZero(&ex);
		set = write ? &wr : &rd;
		netFDSet(sock, set);
		err = 0;
		n = NetLibSelect(pm_palm_netref, (UInt16)(sock + 1), &rd, &wr, &ex,
			ticks_for(SLICE_MS), &err);
		if (n > 0) {
			net_fine();
			return PM_OK;
		}
		if (n < 0 && err != netErrTimeout) {
			say_err("Select", err);
			return map_net_err(err, PM_ERR_LOST);
		}
		if (ms != 0 && TimGetTicks() - start >= limit) {
			return PM_ERR_TIMEOUT;
		}
	}
}

/* A NetLib error in the connect, logged. */
static void
say_err(const char *what, Err err)
{
	char s[48];

	StrPrintF(s, "%s: NetLib error 0x%lx", what, (unsigned long)err);
	status(s);
}

/* Still connecting, from a non-blocking NetLibSocketConnect. */
static Boolean
in_progress(Err err)
{
	return err == netErrWouldBlock || err == netErrSocketBusy
		|| err == netErrAlreadyInProgress || err == netErrTimeout;
}

/*
 * Connects without blocking where NetLib allows, asking pm_prog between
 * tries so the connect can be stopped. Falls back to a blocking connect
 * if the socket can't be made non-blocking. Each NetLib call still gets
 * a short timeout: it covers the call to NetLib's own task too.
 */
static int
connect_sock(NetSocketRef sock, NetSocketAddrINType *addr, unsigned long ms)
{
	UInt32 start, tps, limit;
	UInt16 slices;
	Boolean on;
	Err err;
	int werr;

	on = true;
	err = 0;
	if (NetLibSocketOptionSet(pm_palm_netref, sock, netSocketOptLevelSocket,
		netSocketOptSockNonBlocking, &on, sizeof on, ticks_for(ms), &err) < 0)
	{
		say_err("Non-blocking", err);
		err = 0;
		if (NetLibSocketConnect(pm_palm_netref, sock, (NetSocketAddrType *)addr,
			sizeof *addr, ticks_for(ms), &err) < 0)
		{
			return map_net_err(err, PM_ERR_CONNECT);
		}
		return PM_OK;
	}
	tps = SysTicksPerSecond();
	start = TimGetTicks();
	limit = ms / 1000 * tps + ms % 1000 * tps / 1000;
	err = 0;
	if (NetLibSocketConnect(pm_palm_netref, sock, (NetSocketAddrType *)addr,
		sizeof *addr, ticks_for(SLICE_MS), &err) < 0)
	{
		if (!in_progress(err)) {
			say_err("Connect", err);
			return map_net_err(err, PM_ERR_CONNECT);
		}
		/*
		 * Writable once it's connected (or failed): connect again to find
		 * out which. Each wait is one slice, so the link is checked here.
		 */
		slices = 0;
		for (;;) {
			if (++ slices >= LINK_SLICES) {
				slices = 0;
				if (!pm_plat_link_up()) {
					status("Link down while connecting");
					return PM_ERR_CONNECT;
				}
			}
			werr = wait_sock(sock, true, SLICE_MS);
			if (werr == PM_ERR_CANCEL) {
				return werr;
			}
			if (werr != PM_OK && werr != PM_ERR_TIMEOUT) {
				return PM_ERR_CONNECT;
			}
			err = 0;
			if (NetLibSocketConnect(pm_palm_netref, sock, (NetSocketAddrType *)addr,
				sizeof *addr, ticks_for(SLICE_MS), &err) >= 0
				|| err == netErrSocketAlreadyConnected)
			{
				break;
			}
			if (!in_progress(err)) {
				say_err("Connect again", err);
				return map_net_err(err, PM_ERR_CONNECT);
			}
			if (ms != 0 && TimGetTicks() - start >= limit) {
				status("Connect: no answer in time");
				return PM_ERR_CONNECT;
			}
		}
	}
	on = false;
	NetLibSocketOptionSet(pm_palm_netref, sock, netSocketOptLevelSocket,
		netSocketOptSockNonBlocking, &on, sizeof on, ticks_for(ms), &err);
	return PM_OK;
}

/* Where NetLib keeps DNS servers, in the order they're tried. */
static const UInt16 dns_settings[4] = {
	netSettingRTPrimaryDNS, netSettingRTSecondaryDNS,
	netSettingPrimaryDNS, netSettingSecondaryDNS
};

/* A DNS query ID from the entropy pool and the clock. */
static UInt16
dns_id(void)
{
	UInt32 v;
	UInt16 i;

	v = TimGetTicks() ^ ((UInt32)SysRandom(0) << 16);
	for (i = 0; i < POOL_LEN; i ++) {
		v = ((v << 5) | (v >> 27)) ^ pool[i];
	}
	return (UInt16)(v ^ (v >> 16));
}

/* ms since start, in ticks from TimGetTicks. */
static unsigned long
ms_since(UInt32 start)
{
	UInt32 t, tps;

	t = TimGetTicks() - start;
	tps = SysTicksPerSecond();
	return (unsigned long)((t / tps) * 1000 + (t % tps) * 1000 / tps);
}

/*
 * Looks host up over UDP on NetLib's DNS servers, each asked DNS_TRIES
 * times in turn within ms (0: DNS_TRY_MS a try), waiting with wait_sock
 * so Escape or Cancel stops it. PM_OK with the address in addr, a
 * PM_ERR_ code, or DNS_NOT_RUN when it couldn't start. The socket is
 * closed on every way out.
 */
static int
dns_lookup(const char *host, UInt8 addr[4], unsigned long ms)
{
	UInt8 q[PM_DNS_QUERY_MAX(PM_TLS_HOST_MAX)];
	char say[40];
	UInt32 srv[2], v, start, tstart;
	NetSocketAddrINType to, from;
	NetSocketRef sock;
	UInt16 len, nsrv, id, fromlen, i, tries;
	Int16 n;
	int qlen, r, res;
	unsigned long gone, each;
	Err err, cerr;

	/*
	 * The servers the interface was given (DHCP, PPP) come first, then
	 * those set in Preferences; the first two different ones are asked.
	 */
	nsrv = 0;
	for (i = 0; i < 4 && nsrv < 2; i ++) {
		v = 0;
		len = sizeof v;
		if (NetLibSettingGet(pm_palm_netref, dns_settings[i], &v, &len) == errNone
			&& len == sizeof v && v != 0 && (nsrv == 0 || v != srv[0]))
		{
			srv[nsrv ++] = v;
		}
	}
	if (nsrv == 0) {
		status("DNS: no server set, NetLib looks it up");
		return DNS_NOT_RUN;
	}
	id = dns_id();
	qlen = pm_dns_query(q, sizeof q, host, id);
	if (qlen < 0) {
		return PM_ERR_DNS;
	}
	err = 0;
	sock = NetLibSocketOpen(pm_palm_netref, netSocketAddrINET,
		netSocketTypeDatagram, 0, ticks_for(DNS_TRY_MS), &err);
	if (sock < 0) {
		say_err("DNS socket", err);
		return DNS_NOT_RUN;
	}
	start = TimGetTicks();
	tries = (UInt16)(nsrv * DNS_TRIES);
	res = PM_ERR_TIMEOUT;
	for (i = 0; i < tries; i ++) {
		/* What's left is shared by the tries still to go. */
		each = DNS_TRY_MS;
		if (ms != 0) {
			gone = ms_since(start);
			if (gone >= ms) {
				break;
			}
			each = (ms - gone) / (tries - i);
		}
		v = srv[i % nsrv];
		StrPrintF(say, "Asking DNS server %ld.%ld.%ld.%ld", (long)(v >> 24),
			(long)((v >> 16) & 0xFF), (long)((v >> 8) & 0xFF), (long)(v & 0xFF));
		status(say);
		MemSet(&to, sizeof to, 0);
		to.family = netSocketAddrINET;
		to.port = 53;               /* big-endian host, so already NBO */
		to.addr = v;
		err = 0;
		n = NetLibSend(pm_palm_netref, sock, q, (UInt16)qlen, 0, &to, sizeof to,
			ticks_for(each > 0 ? each : 1), &err);
		if (n < 0) {
			say_err("DNS send", err);
			res = map_net_err(err, PM_ERR_DNS);
			if (link_gone(err)) {
				goto done;
			}
			continue;
		}
		tstart = TimGetTicks();
		for (;;) {
			gone = ms_since(tstart);
			if (gone >= each) {
				res = PM_ERR_TIMEOUT;
				break;
			}
			r = wait_sock(sock, false, each - gone);
			if (r == PM_ERR_TIMEOUT) {
				res = r;
				break;
			}
			if (r != PM_OK) {
				res = r;
				goto done;
			}
			MemSet(&from, sizeof from, 0);
			fromlen = sizeof from;
			err = 0;
			/* What's left of the try, a tick at least. */
			gone = ms_since(tstart);
			n = NetLibReceive(pm_palm_netref, sock, dns_msg, sizeof dns_msg, 0,
				&from, &fromlen, ticks_for(gone < each ? each - gone : 1), &err);
			if (n < 0) {
				if (in_progress(err)) {
					continue;
				}
				/* An ICMP unreachable, etc.: on to the next try. */
				say_err("DNS receive", err);
				res = map_net_err(err, PM_ERR_DNS);
				if (link_gone(err)) {
					goto done;
				}
				break;
			}
			pm_palm_stir((UInt32)n);
			/* Only from port 53 of a server asked. */
			if (fromlen < sizeof from || from.port != 53
				|| (from.addr != srv[0] && (nsrv < 2 || from.addr != srv[1])))
			{
				continue;
			}
			r = pm_dns_reply(dns_msg, (unsigned long)n, host, id, addr);
			if (r == PM_OK || r == PM_ERR_DNS) {
				res = r;
				goto done;
			}
			if (r == PM_DNS_FAIL) {
				status("DNS: server failed");
				res = PM_ERR_DNS;
				break;
			}
		}
	}
done:
	NetLibSocketClose(pm_palm_netref, sock, ticks_for(pm_palm_close_ms), &cerr);
	return res;
}

long
pm_plat_connect(const char *host, unsigned short port,
	unsigned long timeout_ms)
{
	NetHostInfoPtr hi;
	NetSocketAddrINType addr;
	NetSocketRef sock;
	char msg[16 + PM_TLS_HOST_MAX];
	UInt8 ip[4];
	UInt8 *a;
	Err err;
	int cr;

	if (!net_open && pm_palm_net_open() != errNone) {
		return PM_ERR_CONNECT;
	}
	StrPrintF(msg, "Looking up %s", host);
	status(msg);
	pm_palm_stir(1);
	err = 0;
	if (pm_dns_ipv4(host, ip)) {
		a = ip;
	} else {
		/*
		 * NetLib's own lookup also has the host table and the default
		 * domain, so a name with no dot goes to it, and so does one our
		 * lookup didn't find.
		 */
		cr = DNS_NOT_RUN;
		if (StrChr(host, '.') != NULL) {
			cr = dns_lookup(host, ip, timeout_ms);
		}
		if (cr == PM_OK) {
			a = ip;
		} else if (cr != DNS_NOT_RUN && cr != PM_ERR_DNS) {
			return cr;
		} else {
			hi = NetLibGetHostByName(pm_palm_netref, host, &hostbuf,
				ticks_for(timeout_ms), &err);
			if (hi == NULL || hi->addrListP == NULL || hi->addrListP[0] == NULL) {
				return map_net_err(err, PM_ERR_DNS);
			}
			a = hi->addrListP[0];
		}
	}
	pm_palm_stir(2);
	/* Palm's StrPrintF takes %ld for 32-bit values; int is 32 bits here. */
	StrPrintF(msg, "Connecting to %ld.%ld.%ld.%ld port %ld", (long)a[0],
		(long)a[1], (long)a[2], (long)a[3], (long)port);
	status(msg);

	sock = NetLibSocketOpen(pm_palm_netref, netSocketAddrINET,
		netSocketTypeStream, 0, ticks_for(timeout_ms), &err);
	trace("socket", sock, err);
	if (sock < 0) {
		return map_net_err(err, PM_ERR_CONNECT);
	}
	MemSet(&addr, sizeof addr, 0);
	addr.family = netSocketAddrINET;
	addr.port = port;               /* big-endian host, so already NBO */
	MemMove(&addr.addr, a, 4);
	cr = connect_sock(sock, &addr, timeout_ms);
	if (cr != PM_OK) {
		Err cerr;

		NetLibSocketClose(pm_palm_netref, sock, ticks_for(pm_palm_close_ms), &cerr);
		return cr;
	}
	trace("connected", sock, err);
	pm_palm_stir(3);
	return (long)sock;
}

long
pm_plat_send(long sock, const void *buf, unsigned long len,
	unsigned long timeout_ms)
{
	Int16 n;
	Err err;

	if (len > SEND_MAX) {
		len = SEND_MAX;
	}
	err = 0;
	n = NetLibSend(pm_palm_netref, (NetSocketRef)sock, (void *)buf,
		(UInt16)len, 0, NULL, 0, ticks_for(timeout_ms), &err);
	trace("send", n, err);
	pm_palm_stir((UInt32)n);
	if (n < 0) {
		return map_net_err(err, PM_ERR_LOST);
	}
	if (n == 0) {
		return PM_ERR_LOST;
	}
	net_fine();
	return (long)n;
}

long
pm_plat_recv(long sock, void *buf, unsigned long len,
	unsigned long timeout_ms)
{
	Int16 n;
	Err err;

	if (len > 0x7FFF) {
		len = 0x7FFF;
	}
	n = (Int16)wait_sock((NetSocketRef)sock, false, timeout_ms);
	if (n != PM_OK) {
		return n;
	}
	err = 0;
	n = NetLibReceive(pm_palm_netref, (NetSocketRef)sock, buf, (UInt16)len,
		0, NULL, NULL, ticks_for(timeout_ms), &err);
	trace("recv", n, err);
	pm_palm_stir((UInt32)n);
	if (n < 0) {
		return map_net_err(err, PM_ERR_LOST);
	}
	if (n == 0) {
		return PM_ERR_CLOSED;
	}
	return (long)n;
}

UInt32 pm_palm_close_ms = 5000;
UInt32 pm_palm_drain_ms = 0;

/*
 * FIN, then what the far end still sends (its close_notify) is read and
 * dropped until its FIN, within ms. The connection is then closed both
 * ways, with nothing left for a link that goes down to turn into a reset.
 */
static void
drain(NetSocketRef sock, UInt32 ms)
{
	UInt8 buf[64];
	UInt32 start, limit, gone;
	Int16 n;
	Err err;

	start = TimGetTicks();
	limit = (UInt32)ticks_for(ms);
	if (NetLibSocketShutdown(pm_palm_netref, sock, netSocketDirOutput,
		(Int32)limit, &err) < 0)
	{
		return;
	}
	for (;;) {
		gone = TimGetTicks() - start;
		if (gone >= limit) {
			return;
		}
		n = NetLibReceive(pm_palm_netref, sock, buf, sizeof buf, 0, NULL, NULL,
			(Int32)(limit - gone), &err);
		if (n <= 0) {
			return;
		}
	}
}

void
pm_plat_close(long sock)
{
	Err err;

	if (sock >= 0) {
		if (pm_palm_drain_ms != 0 && pm_plat_link_up()) {
			drain((NetSocketRef)sock, pm_palm_drain_ms);
		}
		NetLibSocketClose(pm_palm_netref, (NetSocketRef)sock,
			ticks_for(pm_palm_close_ms), &err);
	}
}

unsigned long
pm_plat_time(void)
{
	UInt32 local;
	Int32 off;

	local = TimGetSeconds();
	/* The RTC runs on local time; minutes east of GMT plus DST. */
	off = (Int32)px_zone_minutes();
	if (local < EPOCH_1904_TO_1970) {
		return 0;
	}
	return (unsigned long)(local - EPOCH_1904_TO_1970 - off * 60);
}

unsigned long
pm_plat_msec(void)
{
	UInt32 t, tps;

	t = TimGetTicks();
	tps = SysTicksPerSecond();
	return (unsigned long)((t / tps) * 1000 + (t % tps) * 1000 / tps);
}

static void
put32(unsigned char *p, UInt32 v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

unsigned long
pm_plat_entropy(unsigned char *buf, unsigned long len)
{
	UInt32 v[POOL_LEN + 8];
	unsigned long i, n;
	Int16 x, y;
	Boolean down;
	UInt32 freeb, maxb;

	MemMove(v, pool, sizeof pool);
	v[POOL_LEN] = TimGetTicks();
	v[POOL_LEN + 1] = TimGetSeconds();
	v[POOL_LEN + 2] = pool_count;
	EvtGetPen(&x, &y, &down);
	v[POOL_LEN + 3] = ((UInt32)(UInt16)x << 16) | (UInt16)y;
	v[POOL_LEN + 4] = KeyCurrentState();
	MemHeapFreeBytes(0, &freeb, &maxb);
	v[POOL_LEN + 5] = freeb ^ (maxb << 7);
	v[POOL_LEN + 6] = (UInt32)&x;
	v[POOL_LEN + 7] = TimGetTicks();

	/* XOR every word into the first n bytes, so a buffer shorter than the
	 * pool still gets the fresh samples; pm_rand hashes whatever it gets. */
	n = len & ~3UL;
	if (n > sizeof v) {
		n = sizeof v;
	}
	if (n > 0) {
		unsigned char w[4];
		unsigned long j, k;

		MemSet(buf, n, 0);
		for (i = 0; i < POOL_LEN + 8; i ++) {
			put32(w, v[i]);
			j = (i * 4) % n;
			for (k = 0; k < 4; k ++) {
				buf[j + k] ^= w[k];
			}
		}
	}
	MemSet(v, sizeof v, 0);
	MemSet(pool, sizeof pool, 0);
	return n;
}

static DmOpenRef
seed_open(Boolean create)
{
	LocalID id;

	id = DmFindDatabase(0, SEED_DB_NAME);
	if (id == 0) {
		if (!create || DmCreateDatabase(0, SEED_DB_NAME, SEED_CREATOR,
			SEED_DB_TYPE, false) != errNone)
		{
			return NULL;
		}
		id = DmFindDatabase(0, SEED_DB_NAME);
		if (id == 0) {
			return NULL;
		}
	}
	return DmOpenDatabase(0, id, dmModeReadWrite);
}

unsigned long
pm_plat_seed_load(unsigned char *buf, unsigned long len)
{
	DmOpenRef db;
	MemHandle h;
	UInt32 size;

	db = seed_open(false);
	if (db == NULL) {
		return 0;
	}
	size = 0;
	if (DmNumRecords(db) > 0) {
		h = DmQueryRecord(db, 0);
		if (h != NULL) {
			size = MemHandleSize(h);
			if (size > len) {
				size = len;
			}
			MemMove(buf, MemHandleLock(h), (Int32)size);
			MemHandleUnlock(h);
		}
	}
	DmCloseDatabase(db);
	return size;
}

int
pm_plat_seed_save(const unsigned char *buf, unsigned long len)
{
	DmOpenRef db;
	MemHandle h;
	UInt16 at;
	Err err;

	db = seed_open(true);
	if (db == NULL) {
		return PM_ERR_RANDOM;
	}
	if (DmNumRecords(db) > 0) {
		h = DmGetRecord(db, 0);
		if (h != NULL && MemHandleSize(h) != len) {
			DmReleaseRecord(db, 0, false);
			h = DmResizeRecord(db, 0, len);
			if (h != NULL) {
				h = DmGetRecord(db, 0);
			}
		}
	} else {
		at = 0;
		h = DmNewRecord(db, &at, len);
	}
	if (h == NULL) {
		DmCloseDatabase(db);
		return PM_ERR_RANDOM;
	}
	err = DmWrite(MemHandleLock(h), 0, buf, len);
	MemHandleUnlock(h);
	DmReleaseRecord(db, 0, true);
	DmCloseDatabase(db);
	return err == errNone ? PM_OK : PM_ERR_RANDOM;
}

/*
 * Record stores for the cache: one Palm database per store (type 'cach').
 * Records are written with DmWrite, as the storage heap needs.
 */
#define STORE_DB_TYPE  'cach'
#define MAX_STORES     4   /* cache, queue, labels, tickets */

static DmOpenRef stores[MAX_STORES];

long
pm_plat_store_open(const char *name)
{
	LocalID id;
	long h;

	for (h = 0; h < MAX_STORES && stores[h] != NULL; h ++) {
	}
	if (h == MAX_STORES) {
		return PM_ERR_PARAM;
	}
	id = DmFindDatabase(0, name);
	if (id == 0) {
		if (DmCreateDatabase(0, name, SEED_CREATOR, STORE_DB_TYPE, false)
			!= errNone)
		{
			return PM_ERR_STORE;
		}
		id = DmFindDatabase(0, name);
		if (id == 0) {
			return PM_ERR_STORE;
		}
	}
	stores[h] = DmOpenDatabase(0, id, dmModeReadWrite);
	return stores[h] != NULL ? h : PM_ERR_STORE;
}

void
pm_plat_store_close(long h)
{
	if (h >= 0 && h < MAX_STORES && stores[h] != NULL) {
		DmCloseDatabase(stores[h]);
		stores[h] = NULL;
	}
}

long
pm_plat_store_count(long h)
{
	if (h < 0 || h >= MAX_STORES || stores[h] == NULL) {
		return PM_ERR_PARAM;
	}
	return (long)DmNumRecords(stores[h]);
}

int
pm_plat_store_get(long h, unsigned long idx, void *buf, unsigned long max,
	unsigned long *len)
{
	MemHandle mh;
	UInt32 size;

	if (h < 0 || h >= MAX_STORES || stores[h] == NULL) {
		return PM_ERR_PARAM;
	}
	if (idx >= DmNumRecords(stores[h])) {
		return PM_ERR_NOENT;
	}
	mh = DmQueryRecord(stores[h], (UInt16)idx);
	if (mh == NULL) {
		return PM_ERR_STORE;
	}
	size = MemHandleSize(mh);
	if (max > 0 && buf != NULL) {
		MemMove(buf, MemHandleLock(mh), (Int32)(size < max ? size : max));
		MemHandleUnlock(mh);
	}
	*len = size;
	return PM_OK;
}

#ifdef PM_CACHE_PART
int
pm_plat_store_read(long h, unsigned long idx, unsigned long off, void *buf,
	unsigned long n)
{
	MemHandle mh;

	if (h < 0 || h >= MAX_STORES || stores[h] == NULL) {
		return PM_ERR_PARAM;
	}
	if (idx >= DmNumRecords(stores[h])) {
		return PM_ERR_NOENT;
	}
	mh = DmQueryRecord(stores[h], (UInt16)idx);
	if (mh == NULL || off > MemHandleSize(mh) || n > MemHandleSize(mh) - off) {
		return PM_ERR_STORE;
	}
	MemMove(buf, (char *)MemHandleLock(mh) + off, (Int32)n);
	MemHandleUnlock(mh);
	return PM_OK;
}
#endif

int
pm_plat_store_put(long h, unsigned long idx, const void *a, unsigned long alen,
	const void *b, unsigned long blen)
{
	MemHandle mh;
	UInt16 at;
	UInt8 *p;
	Err err;
	UInt32 total;

	if (h < 0 || h >= MAX_STORES || stores[h] == NULL) {
		return PM_ERR_PARAM;
	}
	total = alen + blen;
	if (total > PM_STORE_REC_MAX || idx > DmNumRecords(stores[h])) {
		return PM_ERR_PARAM;
	}
	if (total == 0) {
		total = 1;   /* no empty records on Palm OS */
	}
	at = (UInt16)idx;
	if (idx == DmNumRecords(stores[h])) {
		if (pm_plat_alloc_fails()) {
			return PM_ERR_STORE;
		}
		mh = DmNewRecord(stores[h], &at, total);
		if (mh == NULL) {
			return PM_ERR_STORE;
		}
	} else {
		mh = DmQueryRecord(stores[h], at);
		if (mh == NULL) {
			return PM_ERR_STORE;
		}
		if (MemHandleSize(mh) != total) {
			if (total > MemHandleSize(mh) && pm_plat_alloc_fails()) {
				return PM_ERR_STORE;
			}
			mh = DmResizeRecord(stores[h], at, total);
			if (mh == NULL) {
				return PM_ERR_STORE;
			}
		}
		mh = DmGetRecord(stores[h], at);
		if (mh == NULL) {
			return PM_ERR_STORE;
		}
	}
	p = (UInt8 *)MemHandleLock(mh);
	err = errNone;
	if (alen > 0) {
		err = DmWrite(p, 0, a, alen);
	}
	if (err == errNone && blen > 0) {
		err = b != NULL ? DmWrite(p, alen, b, blen) : DmSet(p, alen, blen, 0);
	}
	MemHandleUnlock(mh);
	DmReleaseRecord(stores[h], at, true);
	return err == errNone ? PM_OK : PM_ERR_STORE;
}

int
pm_plat_store_write(long h, unsigned long idx, unsigned long off,
	const void *data, unsigned long len)
{
	MemHandle mh;
	Err err;

	if (h < 0 || h >= MAX_STORES || stores[h] == NULL || idx >= DmNumRecords(stores[h])) {
		return PM_ERR_PARAM;
	}
	mh = DmGetRecord(stores[h], (UInt16)idx);
	if (mh == NULL) {
		return PM_ERR_STORE;
	}
	if (off + len > MemHandleSize(mh)) {
		DmReleaseRecord(stores[h], (UInt16)idx, false);
		return PM_ERR_PARAM;
	}
	err = DmWrite(MemHandleLock(mh), off, data, len);
	MemHandleUnlock(mh);
	DmReleaseRecord(stores[h], (UInt16)idx, true);
	return err == errNone ? PM_OK : PM_ERR_STORE;
}

int
pm_plat_store_cut(long h, unsigned long n)
{
	UInt16 count;

	if (h < 0 || h >= MAX_STORES || stores[h] == NULL) {
		return PM_ERR_PARAM;
	}
	count = DmNumRecords(stores[h]);
	while (count > n) {
		count --;
		if (DmRemoveRecord(stores[h], count) != errNone) {
			return PM_ERR_STORE;
		}
	}
	return PM_OK;
}

/* Low memory test switch and the debug settings */

long pm_plat_fail_after = -1;
UInt32 pm_palm_idle_ms;
UInt8 pm_palm_debug_flags;
UInt8 pm_palm_debug_lock_secs;
UInt8 pm_palm_debug_check_secs;

int
pm_plat_alloc_fails(void)
{
	if (pm_plat_fail_after < 0) {
		return 0;
	}
	if (pm_plat_fail_after == 0) {
		return 1;
	}
	pm_plat_fail_after --;
	return 0;
}

MemPtr
pm_palm_new(UInt32 size)
{
	return pm_plat_alloc_fails() ? NULL : MemPtrNew(size);
}

MemHandle
pm_palm_hnew(UInt32 size)
{
	return pm_plat_alloc_fails() ? NULL : MemHandleNew(size);
}

Err
pm_palm_hresize(MemHandle h, UInt32 size)
{
	if (size > MemHandleSize(h) && pm_plat_alloc_fails()) {
		return memErrNotEnoughSpace;
	}
	return MemHandleResize(h, size);
}

MemHandle
pm_palm_newrec(DmOpenRef db, UInt16 *at, UInt32 size)
{
	return pm_plat_alloc_fails() ? NULL : DmNewRecord(db, at, size);
}

Boolean
pm_palm_debug_load(void)
{
	DmOpenRef db;
	LocalID id;
	MemHandle h;
	const UInt8 *p;
	Boolean got;

	got = false;
	id = DmFindDatabase(0, PM_PALM_DEBUG_DB);
	if (id == 0) {
		return false;
	}
	db = DmOpenDatabase(0, id, dmModeReadOnly);
	if (db == NULL) {
		return false;
	}
	if (DmNumRecords(db) > 0) {
		h = DmQueryRecord(db, 0);
		if (h != NULL && MemHandleSize(h) >= 12) {
			p = (const UInt8 *)MemHandleLock(h);
			if (p[0] == 'p' && p[1] == 'M' && p[2] == 'D' && p[3] == '1') {
				pm_palm_idle_ms = (((UInt32)p[4] << 24) | ((UInt32)p[5] << 16)
					| ((UInt32)p[6] << 8) | p[7]) * 1000UL;
				pm_plat_fail_after = (long)(((UInt32)p[8] << 24) | ((UInt32)p[9] << 16)
					| ((UInt32)p[10] << 8) | p[11]);
				pm_palm_debug_flags = MemHandleSize(h) >= 13 ? p[12] : 0;
				pm_palm_debug_lock_secs = MemHandleSize(h) >= 14 ? p[13] : 0;
				pm_palm_debug_check_secs = MemHandleSize(h) >= 15 ? p[14] : 0;
				got = true;
			}
			MemHandleUnlock(h);
		}
	}
	DmCloseDatabase(db);
	return got;
}
