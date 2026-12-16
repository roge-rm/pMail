/*
 * The "net" group of pmtests.exe: the network on the device, through the
 * engine and pm_conn as the app will use them, with no UI. Run on its own
 * ("pmtests net") by tools/frond-run.py --ce --net, which puts net.txt
 * and testca.der next to the exe and starts the servers on the host:
 *
 *   time T          the host's clock, UTC seconds
 *   entry NAME      the Remote Networking entry to make and dial
 *   device NAME     its modem ("Hayes Compatible on COM1")
 *   front_imap P    TLS in front of imap-fake.py (testca.der's server cert, 10.0.2.2)
 *   front_smtp P    TLS in front of smtp-fake.py
 *   helper P        tls-helper.py, the Pollen stand-in (TLS1 to real Gmail)
 *   fake_helper P   imap-fake.py speaking TLS1 itself (behind pskserver on 4444)
 *   pair ID KEY     pskserver's identity and pairing key
 *   silent P        a server that takes the connection and says nothing
 *   only NAME ...   just these steps ("ir" and "irdirect" run only when named)
 *
 * Each step prints "net NAME: passed" or "net NAME: FAILED ...", with the
 * engine's and the platform's log lines before it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pm_eng.h"
#include "pm_crypto.h"
#include "pm_prog.h"
#include "pm_plat.h"
#include "trust_anchors.h"
#include "plat_ce.h"
#include "testce.h"

#define FAKE_USER  "test.user@example.com"
#define FAKE_PASS  "fake-app-password"
#define HOST       "10.0.2.2"

static struct {
	unsigned long time;
	char entry[24], device[40], pair_id[20], pair_key[40], only[200];
	unsigned long front_imap, front_smtp, helper, fake_helper, silent;
} cfg;

static char text[PM_ENG_TEXT_MAX];
static int failures;
static int saw_full, saw_ticket, dhe_calls, saw_resumed;

/* ---- the test CA, added to the built-in anchors ---- */

const pm_trust_anchor *pm_trust_anchors_builtin(unsigned long *num);

static unsigned char ca_der[2048];
static pm_trust_anchor all_tas[8];

const pm_trust_anchor *
pm_trust_anchors(unsigned long *num)
{
	const pm_trust_anchor *b;
	unsigned long n, i;

	b = pm_trust_anchors_builtin(&n);
	for (i = 0; i < n && i < 7; i++) {
		all_tas[i] = b[i];
	}
	if (all_tas[7].len != 0) {
		all_tas[i++] = all_tas[7];
	}
	*num = i;
	return all_tas;
}

static void
load_ca(void)
{
	FILE *f;
	size_t n;

	f = fopen("testca.der", "rb");
	if (f == NULL) {
		printf("no testca.der\n");
		return;
	}
	n = fread(ca_der, 1, sizeof ca_der, f);
	fclose(f);
	all_tas[7].der = ca_der;
	all_tas[7].len = (unsigned long)n;
	all_tas[7].name = "pMail test CA";
}

/* ---- the engine's hooks ---- */

void
pm_eng_log(int show, const char *s)
{
	(void)show;
	printf("  log: %s\n", s);
	if (strstr(s, "(TLS resumed)") != NULL) {
		saw_resumed++;
	}
	if (strstr(s, "Secure link: full handshake") != NULL) {
		saw_full++;
	}
	if (strstr(s, "Secure link: ticket") != NULL && strstr(s, "refused") == NULL) {
		saw_ticket++;
	}
}

void
pm_eng_stage(const char *s)
{
	printf("  stage: %s\n", s);
}

int
pm_eng_alive(int sending, unsigned long bytes)
{
	(void)sending;
	(void)bytes;
	return pm_prog(PM_PROG_ALIVE, 0, 0) != 0;   /* nonzero stops */
}

unsigned long
pm_eng_net_open(void)
{
	return pm_ce_net_open(cfg.entry, 120000UL) == PM_OK ? 0 : 1;
}

void
pm_eng_dhe(unsigned long t)
{
	(void)t;
	dhe_calls++;
}

void *
pm_eng_mem(unsigned long n)
{
	return malloc(n);
}

void
pm_eng_mem_free(void *p)
{
	free(p);
}

static void
plat_log(const char *s)
{
	printf("  plat: %s\n", s);
}

/* ---- progress, with an Escape pressed at a stage ---- */

static int esc_stage = -1;       /* press Escape this long after this stage */
static unsigned long esc_after, esc_at, esc_pressed;
static int esc_done;

static int
prog(int what, unsigned long n, unsigned long total)
{
	unsigned long now;

	now = pm_plat_msec();
	if (what == esc_stage && esc_at == 0) {
		esc_at = now;
	}
	if (esc_at != 0 && !esc_done && now - esc_at >= esc_after) {
		/* A real key press, through the system's input queue. */
		pm_ce_press_escape();
		esc_done = 1;
		esc_pressed = now;
	}
	return pm_ce_prog(what, n, total);
}

static void
esc_arm(int stage, unsigned long after)
{
	esc_stage = stage;
	esc_after = after;
	esc_at = 0;
	esc_done = 0;
	esc_pressed = 0;
}

/* ---- steps ---- */

static int
want(const char *name)
{
	const char *p;
	size_t n;

	if (cfg.only[0] == 0) {
		return 1;
	}
	n = strlen(name);
	for (p = strstr(cfg.only, name); p != NULL; p = strstr(p + 1, name)) {
		if ((p == cfg.only || p[-1] == ' ') && (p[n] == 0 || p[n] == ' ')) {
			return 1;
		}
	}
	return 0;
}

static void
result(const char *name, int ok, const char *why)
{
	if (ok) {
		printf("net %s: passed\n", name);
	} else {
		printf("net %s: FAILED %s\n", name, why);
		failures++;
	}
}

static void
acct_base(pm_eng_acct *a, const char *tag)
{
	memset(a, 0, sizeof *a);
	strcpy(a->address, FAKE_USER);
	strcpy(a->password, FAKE_PASS);
	strcpy(a->imap_host, HOST);
	strcpy(a->smtp_host, HOST);
	sprintf(a->cache, "%s-cache", tag);
	sprintf(a->queue, "%s-queue", tag);
	sprintf(a->labels, "%s-labels", tag);
	sprintf(a->tickets, "%s-tickets", tag);
	a->via = PM_VIA_DIRECT;
	a->fs = PM_FS_WEEKLY;
	a->ready = 1;
	a->imap_port = 993;
	a->smtp_port = 465;
	a->body_cap = 8192;
	a->cache_budget = 200000;
}

/* Starts the engine on account a; PM_OK or the error. */
static int
eng_on(const pm_eng_acct *a)
{
	int err;

	err = pm_eng_start(text, 0);
	if (err == PM_OK) {
		err = pm_eng_account(a);
	}
	return err;
}

static void
step_dial(void)
{
	char list[200], why[80];
	unsigned long t;
	int n, err;

	n = pm_ce_ras_entries(list, sizeof list);
	printf("  Remote Networking entries (%d): %s\n", n, list);
	n = pm_ce_lines(list, sizeof list);
	printf("  TAPI lines (%d): %s\n", n, list);
	if (pm_ce_link_state() == PM_CE_LINK_UP) {
		printf("  already connected\n");
	} else if (cfg.entry[0] != 0 && strstr(list, cfg.entry) == NULL) {
		err = pm_ce_ras_make(cfg.entry, "modem", cfg.device, "5551234");
		printf("  made entry %s on %s: %d\n", cfg.entry, cfg.device, err);
	}
	t = pm_plat_msec();
	err = pm_ce_net_open(cfg.entry, 120000UL);
	printf("  dial: %d in %lu ms\n", err, pm_plat_msec() - t);
	if (err != PM_OK) {
		sprintf(why, "dial gave %d", err);
		result("dial", 0, why);
		return;
	}
	/* Again with the link up: nothing to do. */
	t = pm_plat_msec();
	err = pm_ce_net_open(cfg.entry, 120000UL);
	t = pm_plat_msec() - t;
	printf("  open again: %d in %lu ms\n", err, t);
	result("dial", err == PM_OK && t < 1000 && pm_ce_link_state() == PM_CE_LINK_UP,
		"second open didn't return at once");
}

/*
 * The IR route without Pollen's CLIENT answer: a unimodem modem on COM3:
 * (IrCOMM) in ExtModems, and a Remote Networking entry dialled through it
 * to Frond's IR phone. Leaves the link up for the steps after it.
 */
#define IR_MODEM "IR Modem on COM3:"
#define IR_ENTRY "pMail IR"

static void
step_ir(void)
{
	char list[300], why[80];
	unsigned long t;
	int n, err;

	pm_ce_reg_dump("ExtModems");
	pm_ce_reg_dump("Drivers\\Unimodem");
	n = pm_ce_lines(list, sizeof list);
	printf("  TAPI lines (%d): %s\n", n, list);
	if (strstr(list, IR_MODEM) == NULL) {
		printf("  ExtModems entry: %d\n", pm_ce_ext_modem("pMailIR", "COM3:", IR_MODEM));
		pm_ce_reg_dump("ExtModems\\pMailIR");
		n = pm_ce_lines(list, sizeof list);
		printf("  TAPI lines after (%d): %s\n", n, list);
	}
	if (strstr(list, IR_MODEM) == NULL) {
		result("ir", 0, "no TAPI line for the IR modem");
		return;
	}
	err = pm_ce_ras_make(IR_ENTRY, "modem", IR_MODEM, "5551234");
	printf("  made entry %s on %s: %d\n", IR_ENTRY, IR_MODEM, err);
	t = pm_plat_msec();
	err = pm_ce_net_open(IR_ENTRY, 90000UL);
	printf("  IR dial: %d in %lu ms\n", err, pm_plat_msec() - t);
	sprintf(why, "dial gave %d", err);
	result("ir", err == PM_OK, why);
}

static void step_direct(void);

/*
 * The IR route as the ROM has it: a Direct Connection entry on "Infrared Port",
 * dialled to Frond's IR phone (CLIENT, CLIENTSERVER, then PPP to slirp). Then
 * the direct step's sync and send over that link, and a hang-up.
 */
#define IRD_ENTRY "pMail IR direct"

static void
step_irdirect(void)
{
	char list[200], why[80];
	unsigned long t;
	int n, err;

	n = pm_ce_ras_entries(list, sizeof list);
	printf("  Remote Networking entries (%d): %s\n", n, list);
	err = pm_ce_ras_make(IRD_ENTRY, "direct", "Infrared Port", "");
	printf("  made entry %s on Infrared Port: %d\n", IRD_ENTRY, err);
	t = pm_plat_msec();
	err = pm_ce_net_open(IRD_ENTRY, 90000UL);
	printf("  IR direct dial: %d in %lu ms\n", err, pm_plat_msec() - t);
	sprintf(why, "dial gave %d", err);
	result("irdirect", err == PM_OK, why);
	if (err != PM_OK) {
		return;
	}
	step_direct();
	t = pm_plat_msec();
	pm_ce_net_close();
	printf("  IR hang up: link %s after %lu ms\n",
		pm_ce_link_state() == PM_CE_LINK_UP ? "still up" : "down", pm_plat_msec() - t);
	/* Dial again on the same IrCOMM connection. */
	t = pm_plat_msec();
	err = pm_ce_net_open(IRD_ENTRY, 90000UL);
	printf("  IR direct dial again: %d in %lu ms\n", err, pm_plat_msec() - t);
	sprintf(why, "second dial gave %d", err);
	result("irdirect-again", err == PM_OK, why);
	if (err == PM_OK) {
		step_direct();
		pm_ce_net_close();
	}
}

/* Direct TLS to the fake IMAP server: a sync, then a send through the fake SMTP. */
static void
step_direct(void)
{
	pm_eng_acct a;
	char why[120];
	int err;

	acct_base(&a, "direct");
	a.imap_port = cfg.front_imap;
	a.smtp_port = cfg.front_smtp;
	err = eng_on(&a);
	if (err == PM_OK) {
		err = pm_eng_sync();
	}
	printf("  sync: %d (%s), %d headers\n", err, pm_err_text(err), pm_eng_v.nhdr);
	if (err != PM_OK || pm_eng_v.nhdr == 0) {
		sprintf(why, "sync gave %d, %d headers", err, pm_eng_v.nhdr);
		result("direct-imap", 0, why);
	} else {
		result("direct-imap", 1, "");
	}
	/* A second sync after a close: the TLS session resumed. */
	pm_eng_close(1, 5000);
	saw_resumed = 0;
	err = pm_eng_sync();
	printf("  sync again: %d (%s)\n", err, pm_err_text(err));
	sprintf(why, "second sync gave %d, %d resumed", err, saw_resumed);
	result("direct-resume", err == PM_OK && saw_resumed == 1, why);

	err = pm_eng_send("someone@example.com", "", "From the 360LX", "Sent by pMail on Windows CE.\r\n",
		"", "", 0);
	printf("  send: %d (%s) %s\n", err, pm_err_text(err), pm_eng_v.s_text);
	sprintf(why, "send gave %d", err);
	result("direct-smtp", err == PM_OK, why);
	pm_eng_stop(1, 5000);
}

static unsigned char tls_buf[PM_TLS_BUFSIZE];
static pm_tls tls_t;
static pm_tls_session tls_sess;

/* One pm_tls handshake with imap.gmail.com:993, timed, the greeting read. */
static int
gmail_tls(pm_rand *r, const char *what)
{
	char line[120];
	long n;
	int err;

	pm_tls_init(&tls_t, tls_buf, sizeof tls_buf);
	err = pm_tls_open(&tls_t, r, "imap.gmail.com", 993, &tls_sess, 60000UL);
	printf("  gmail TLS %s: %d (%s), connect %lu ms, handshake %lu ms, %s %s %s, resumed %d,"
		" mbedTLS -0x%04lx, verify 0x%lx\n", what, err, pm_err_text(err), tls_t.connect_ms,
		tls_t.handshake_ms, err == PM_OK ? pm_tls_version(&tls_t) : "-",
		err == PM_OK ? pm_tls_suite_name(pm_tls_suite(&tls_t)) : "-",
		err == PM_OK ? pm_tls_curve_name(pm_tls_curve(&tls_t)) : "-", tls_t.resumed,
		(unsigned long)-tls_t.tls_err, tls_t.vflags);
	if (err == PM_OK) {
		n = pm_tls_read(&tls_t, line, sizeof line - 1);
		if (n > 0) {
			line[n] = 0;
			printf("  greeting: %s", line);
		} else {
			printf("  read: %ld\n", n);
		}
		printf("  offered %d, tickets %d, session %d, %lu bytes\n", tls_t.offered, tls_t.tickets,
			tls_sess.valid, tls_sess.len);
	}
	pm_tls_close(&tls_t);
	return err;
}

/* Real Gmail on the device with a fake password: passes when Gmail refuses the login. */
static void
step_gmail(void)
{
	pm_eng_acct a;
	pm_rand r;
	char why[160];
	int err, i;

	pm_rand_init(&r);
	memset(&tls_sess, 0, sizeof tls_sess);
	err = gmail_tls(&r, "full");
	if (err == PM_OK) {
		err = gmail_tls(&r, "again");
	}
	sprintf(why, "gave %d (%s)", err, pm_err_text(err));
	result("gmail-tls", err == PM_OK && tls_t.resumed, why);

	acct_base(&a, "gmail");
	strcpy(a.imap_host, "imap.gmail.com");
	err = eng_on(&a);
	for (i = 0; i < 2 && err != PM_ERR_PARAM; i++) {
		/* The second connect offers the first one's TLS session. */
		err = pm_eng_sync();
		printf("  gmail %s: %d (%s) %s\n", i == 0 ? "full" : "again", err, pm_err_text(err),
			pm_eng_v.text);
		pm_eng_close(0, 5000);
		if (err != PM_ERR_LOGIN) {
			break;
		}
	}
	sprintf(why, "gave %d (%s)", err, pm_err_text(err));
	result("gmail", err == PM_ERR_LOGIN, why);
	pm_eng_stop(0, 5000);
}

/* Through the Pollen stand-in: TLS1 to real Gmail, login refused. */
static void
step_helper(void)
{
	pm_eng_acct a;
	char why[160];
	int err;

	acct_base(&a, "helper");
	strcpy(a.imap_host, "imap.gmail.com");
	a.via = PM_VIA_HELPER;
	strcpy(a.helper_host, HOST);
	a.helper_port = cfg.helper;
	err = eng_on(&a);
	if (err == PM_OK) {
		err = pm_eng_sync();
	}
	printf("  helper: %d (%s) %s\n", err, pm_err_text(err), pm_eng_v.text);
	sprintf(why, "gave %d (%s)", err, pm_err_text(err));
	result("helper", err == PM_ERR_LOGIN, why);
	pm_eng_stop(0, 5000);
}

/* The PSK link to pskserver on 4444: the pairing key typed in, a full handshake, then a ticket. */
static void
step_psk(void)
{
	pm_eng_acct a;
	char why[120];
	int err, err2;

	acct_base(&a, "psk");
	a.via = PM_VIA_HELPER;
	strcpy(a.helper_host, HOST);
	strcpy(a.pair_id, cfg.pair_id);
	if (pm_b32_key(cfg.pair_key, strlen(cfg.pair_key), a.pair_key) != PM_OK) {
		result("psk", 0, "pairing key not read");
		return;
	}
	strcpy(a.imap_host, "imap.gmail.com");
	saw_full = saw_ticket = dhe_calls = 0;
	err = eng_on(&a);
	if (err == PM_OK) {
		err = pm_eng_sync();
	}
	printf("  paired sync: %d (%s), %d headers\n", err, pm_err_text(err), pm_eng_v.nhdr);
	pm_eng_close(1, 5000);
	err2 = pm_eng_sync();
	printf("  paired sync again: %d (%s)\n", err2, pm_err_text(err2));
	pm_eng_stop(1, 5000);
	sprintf(why, "syncs %d and %d, %d full, %d ticket", err, err2, saw_full, saw_ticket);
	result("psk", err == PM_OK && err2 == PM_OK && saw_full == 1 && saw_ticket == 1
		&& dhe_calls == 1, why);
}

/*
 * Escape pressed during a connect (to an address that never answers) and
 * during a handshake (a server that takes the connection and says nothing).
 */
static void
step_stops(void)
{
	static unsigned char buf[PM_TLS_BUFSIZE];
	static pm_tls t;
	pm_conn_cfg cc;
	pm_conn c;
	pm_rand r;
	char why[120];
	unsigned long late;
	int err;

	pm_rand_init(&r);
	pm_conn_cfg_default(&cc);
	cc.via = PM_VIA_DIRECT;

	esc_arm(PM_PROG_CONNECT, 1500);
	pm_tls_init(&t, buf, sizeof buf);
	pm_conn_init(&c, &cc, &t, &r);
	err = pm_conn_open(&c, "192.0.2.1", 993, 30000);
	late = esc_pressed != 0 ? pm_plat_msec() - esc_pressed : 0;
	pm_conn_close(&c);
	printf("  connect stopped: %d (%s), %lu ms after Escape\n", err, pm_err_text(err), late);
	sprintf(why, "gave %d, %lu ms after Escape", err, late);
	result("stop-connect", err == PM_ERR_CANCEL && esc_pressed != 0 && late < 1000, why);

	esc_arm(PM_PROG_SECURE, 1500);
	pm_tls_init(&t, buf, sizeof buf);
	pm_conn_init(&c, &cc, &t, &r);
	err = pm_conn_open(&c, HOST, (unsigned short)cfg.silent, 30000);
	late = esc_pressed != 0 ? pm_plat_msec() - esc_pressed : 0;
	pm_conn_close(&c);
	printf("  handshake stopped: %d (%s), %lu ms after Escape\n", err, pm_err_text(err), late);
	sprintf(why, "gave %d, %lu ms after Escape", err, late);
	result("stop-handshake", err == PM_ERR_CANCEL && esc_pressed != 0 && late < 1000, why);
	esc_arm(-1, 0);
}

/* The next word of *p into out (cut to max - 1); *p moves past it. */
static void
word(char **p, char *out, int max)
{
	int n;

	while (**p == ' ' || **p == '\t') {
		(*p)++;
	}
	for (n = 0; **p && **p != ' ' && **p != '\t' && **p != '\r' && **p != '\n'; (*p)++) {
		if (n + 1 < max) {
			out[n++] = **p;
		}
	}
	out[n] = 0;
}

/* The rest of the line from *p, without its end. */
static void
rest(char *p, char *out, int max)
{
	int n;

	while (*p == ' ' || *p == '\t') {
		p++;
	}
	for (n = 0; p[n] && p[n] != '\r' && p[n] != '\n' && n + 1 < max; n++) {
		out[n] = p[n];
	}
	out[n] = 0;
}

static void
read_cfg(void)
{
	FILE *f;
	char line[256], key[32], a[100], *p;

	memset(&cfg, 0, sizeof cfg);
	f = fopen("net.txt", "r");
	if (f == NULL) {
		printf("no net.txt\n");
		return;
	}
	while (fgets(line, sizeof line, f) != NULL) {
		p = line;
		word(&p, key, sizeof key);
		if (strcmp(key, "entry") == 0) {
			rest(p, cfg.entry, sizeof cfg.entry);
			continue;
		}
		if (strcmp(key, "device") == 0) {
			rest(p, cfg.device, sizeof cfg.device);
			continue;
		}
		if (strcmp(key, "only") == 0) {
			rest(p, cfg.only, sizeof cfg.only);
			continue;
		}
		word(&p, a, sizeof a);
		if (strcmp(key, "time") == 0) {
			cfg.time = strtoul(a, NULL, 10);
		} else if (strcmp(key, "front_imap") == 0) {
			cfg.front_imap = strtoul(a, NULL, 10);
		} else if (strcmp(key, "front_smtp") == 0) {
			cfg.front_smtp = strtoul(a, NULL, 10);
		} else if (strcmp(key, "helper") == 0) {
			cfg.helper = strtoul(a, NULL, 10);
		} else if (strcmp(key, "fake_helper") == 0) {
			cfg.fake_helper = strtoul(a, NULL, 10);
		} else if (strcmp(key, "silent") == 0) {
			cfg.silent = strtoul(a, NULL, 10);
		} else if (strcmp(key, "pair") == 0) {
			strncpy(cfg.pair_id, a, sizeof cfg.pair_id - 1);
			word(&p, cfg.pair_key, sizeof cfg.pair_key);
		}
	}
	fclose(f);
	printf("net.txt: entry \"%s\" on \"%s\", ports %lu %lu %lu %lu %lu, only \"%s\"\n",
		cfg.entry, cfg.device, cfg.front_imap, cfg.front_smtp, cfg.helper, cfg.fake_helper,
		cfg.silent, cfg.only);
}

int
main(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	read_cfg();
	load_ca();
	if (cfg.time != 0) {
		printf("clock set from the host: %d\n", pm_ce_set_clock(cfg.time));
	}
	pm_ce_log = plat_log;
	pm_prog_fn = prog;
	if (!pm_eng_rand()) {
		printf("no random generator\n");
		return 1;
	}
	/* Only when named: it needs Frond's --irda phone. */
	if (strstr(cfg.only, "ir") != NULL && want("ir")) {
		step_ir();
	}
	if (strstr(cfg.only, "irdirect") != NULL && want("irdirect")) {
		step_irdirect();
	}
	if (want("dial")) {
		step_dial();
	}
	if (want("direct")) {
		step_direct();
	}
	if (want("gmail")) {
		step_gmail();
	}
	if (want("helper")) {
		step_helper();
	}
	if (want("psk")) {
		step_psk();
	}
	if (want("stops")) {
		step_stops();
	}
	pm_eng_quit();
	pm_ce_net_close();
	pm_prog_fn = NULL;
	pm_ce_log = NULL;
	printf("net: %d failed\n", failures);
	return failures;
}
