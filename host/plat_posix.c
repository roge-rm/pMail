/* pm_plat on Linux: POSIX sockets, the system clock and getrandom. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "pm_plat.h"

/* Seed file; PM_SEED_FILE overrides it. */
#define DEFAULT_SEED_FILE "build/host/seed.bin"

/* Fake clock for tests, 0 for the real one. */
unsigned long pm_host_fake_time;

/* Set by tests to make pm_plat_link_up say the link has gone. */
int pm_host_link_down;

static int
wait_fd(int fd, short events, unsigned long timeout_ms)
{
	struct pollfd p;
	int r;

	p.fd = fd;
	p.events = events;
	p.revents = 0;
	do {
		r = poll(&p, 1, (int)timeout_ms);
	} while (r < 0 && errno == EINTR);
	if (r == 0) {
		return PM_ERR_TIMEOUT;
	}
	if (r < 0) {
		return PM_ERR_LOST;
	}
	return PM_OK;
}

long
pm_plat_connect(const char *host, unsigned short port, unsigned long timeout_ms)
{
	struct addrinfo hints, *res, *ai;
	char portstr[8];
	int fd, err, so_err, flags;
	socklen_t sl;

	memset(&hints, 0, sizeof hints);
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	snprintf(portstr, sizeof portstr, "%u", (unsigned)port);
	if (getaddrinfo(host, portstr, &hints, &res) != 0) {
		return PM_ERR_DNS;
	}
	err = PM_ERR_CONNECT;
	fd = -1;
	for (ai = res; ai != NULL; ai = ai->ai_next) {
		fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (fd < 0) {
			continue;
		}
		flags = fcntl(fd, F_GETFL);
		fcntl(fd, F_SETFL, flags | O_NONBLOCK);
		if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
			err = PM_OK;
		} else if (errno == EINPROGRESS) {
			err = wait_fd(fd, POLLOUT, timeout_ms);
			if (err == PM_OK) {
				so_err = 0;
				sl = sizeof so_err;
				getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &sl);
				if (so_err != 0) {
					err = PM_ERR_CONNECT;
				}
			}
		} else {
			err = PM_ERR_CONNECT;
		}
		if (err == PM_OK) {
			break;
		}
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	if (fd < 0) {
		return err;
	}
	return fd;
}

long
pm_plat_send(long sock, const void *buf, unsigned long len,
	unsigned long timeout_ms)
{
	ssize_t n;
	int err;

	for (;;) {
		n = send((int)sock, buf, len, MSG_NOSIGNAL);
		if (n > 0) {
			return (long)n;
		}
		if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
			err = wait_fd((int)sock, POLLOUT, timeout_ms);
			if (err != PM_OK) {
				return err;
			}
			continue;
		}
		if (n < 0 && (errno == ECONNRESET || errno == EPIPE)) {
			return PM_ERR_RESET;
		}
		return PM_ERR_LOST;
	}
}

long
pm_plat_recv(long sock, void *buf, unsigned long len,
	unsigned long timeout_ms)
{
	ssize_t n;
	int err;

	for (;;) {
		err = wait_fd((int)sock, POLLIN, timeout_ms);
		if (err != PM_OK) {
			return err;
		}
		n = recv((int)sock, buf, len, 0);
		if (n > 0) {
			return (long)n;
		}
		if (n == 0) {
			return PM_ERR_CLOSED;
		}
		if (errno == ECONNRESET) {
			return PM_ERR_RESET;
		}
		if (errno != EAGAIN && errno != EINTR) {
			return PM_ERR_LOST;
		}
	}
}

void
pm_plat_close(long sock)
{
	if (sock >= 0) {
		close((int)sock);
	}
}

unsigned long
pm_plat_time(void)
{
	if (pm_host_fake_time != 0) {
		return pm_host_fake_time;
	}
	return (unsigned long)time(NULL);
}

int
pm_plat_link_up(void)
{
	return !pm_host_link_down;
}

unsigned long
pm_plat_msec(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (unsigned long)ts.tv_sec * 1000UL
		+ (unsigned long)(ts.tv_nsec / 1000000L);
}

unsigned long
pm_plat_entropy(unsigned char *buf, unsigned long len)
{
	struct timespec ts;
	unsigned long n;
	ssize_t r;

	n = 0;
	r = getrandom(buf, len > sizeof ts ? len - sizeof ts : len, 0);
	if (r > 0) {
		n = (unsigned long)r;
	}
	clock_gettime(CLOCK_MONOTONIC, &ts);
	if (n + sizeof ts <= len) {
		memcpy(buf + n, &ts, sizeof ts);
		n += sizeof ts;
	}
	return n;
}

static const char *
seed_path(void)
{
	const char *p;

	p = getenv("PM_SEED_FILE");
	return p != NULL ? p : DEFAULT_SEED_FILE;
}

unsigned long
pm_plat_seed_load(unsigned char *buf, unsigned long len)
{
	FILE *f;
	size_t n;

	f = fopen(seed_path(), "rb");
	if (f == NULL) {
		return 0;
	}
	n = fread(buf, 1, len, f);
	fclose(f);
	return (unsigned long)n;
}

int
pm_plat_seed_save(const unsigned char *buf, unsigned long len)
{
	FILE *f;
	size_t n;

	f = fopen(seed_path(), "wb");
	if (f == NULL) {
		return PM_ERR_PARAM;
	}
	n = fwrite(buf, 1, len, f);
	if (fclose(f) != 0 || n != len) {
		return PM_ERR_PARAM;
	}
	return PM_OK;
}

/*
 * Record stores: a directory per store under PM_STORE_DIR (default
 * build/host/store), one file per record named by its index.
 */
#include <sys/stat.h>

#define MAX_STORES 4
#define STORE_PATH 300

static struct {
	int used;
	char dir[STORE_PATH];
	long count;
} stores[MAX_STORES];

static void
rec_path(long h, unsigned long idx, char *out)
{
	sprintf(out, "%s/r%lu", stores[h].dir, idx);
}

long
pm_plat_store_open(const char *name)
{
	const char *base;
	char path[STORE_PATH];
	struct stat st;
	long h;

	for (h = 0; h < MAX_STORES && stores[h].used; h ++) {
	}
	if (h == MAX_STORES || strchr(name, '/') != NULL) {
		return PM_ERR_PARAM;
	}
	base = getenv("PM_STORE_DIR");
	if (base == NULL) {
		base = "build/host/store";
	}
	if (strlen(base) + strlen(name) + 16 > STORE_PATH) {
		return PM_ERR_PARAM;
	}
	if (mkdir(base, 0777) != 0 && errno != EEXIST) {
		return PM_ERR_STORE;
	}
	sprintf(stores[h].dir, "%s/%s", base, name);
	if (mkdir(stores[h].dir, 0777) != 0 && errno != EEXIST) {
		return PM_ERR_STORE;
	}
	stores[h].count = 0;
	for (;;) {
		rec_path(h, (unsigned long)stores[h].count, path);
		if (stat(path, &st) != 0) {
			break;
		}
		stores[h].count ++;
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
	if (h < 0 || h >= MAX_STORES || !stores[h].used) {
		return PM_ERR_PARAM;
	}
	return stores[h].count;
}

/* Records read, for the tests. */
unsigned long pm_posix_store_gets;

int
pm_plat_store_get(long h, unsigned long idx, void *buf, unsigned long max,
	unsigned long *len)
{
	char path[STORE_PATH];
	FILE *f;
	size_t n;
	long size;

	if (h < 0 || h >= MAX_STORES || !stores[h].used) {
		return PM_ERR_PARAM;
	}
	if ((long)idx >= stores[h].count) {
		return PM_ERR_NOENT;
	}
	pm_posix_store_gets ++;
	rec_path(h, idx, path);
	f = fopen(path, "rb");
	if (f == NULL) {
		return PM_ERR_STORE;
	}
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	n = 0;
	if (max > 0 && buf != NULL) {
		n = fread(buf, 1, max, f);
	}
	(void)n;
	fclose(f);
	*len = (unsigned long)size;
	return PM_OK;
}

int
pm_plat_store_read(long h, unsigned long idx, unsigned long off, void *buf,
	unsigned long n)
{
	char path[STORE_PATH];
	FILE *f;
	int ok;

	if (h < 0 || h >= MAX_STORES || !stores[h].used) {
		return PM_ERR_PARAM;
	}
	if ((long)idx >= stores[h].count) {
		return PM_ERR_NOENT;
	}
	rec_path(h, idx, path);
	f = fopen(path, "rb");
	if (f == NULL) {
		return PM_ERR_STORE;
	}
	ok = fseek(f, (long)off, SEEK_SET) == 0 && fread(buf, 1, n, f) == n;
	fclose(f);
	return ok ? PM_OK : PM_ERR_STORE;
}

long pm_plat_fail_after = -1;
unsigned long pm_posix_store_cap;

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

/* Bytes in the records of the open stores, for pm_posix_store_cap. */
static unsigned long
store_bytes(void)
{
	char path[STORE_PATH];
	struct stat st;
	unsigned long total;
	long h, i;

	total = 0;
	for (h = 0; h < MAX_STORES; h ++) {
		for (i = 0; stores[h].used && i < stores[h].count; i ++) {
			rec_path(h, (unsigned long)i, path);
			if (stat(path, &st) == 0) {
				total += (unsigned long)st.st_size;
			}
		}
	}
	return total;
}

int
pm_plat_store_put(long h, unsigned long idx, const void *a, unsigned long alen,
	const void *b, unsigned long blen)
{
	char path[STORE_PATH];
	struct stat st;
	unsigned long old;
	FILE *f;
	int ok;

	if (h < 0 || h >= MAX_STORES || !stores[h].used
		|| alen + blen > PM_STORE_REC_MAX) {
		return PM_ERR_PARAM;
	}
	if ((long)idx > stores[h].count) {
		return PM_ERR_PARAM;
	}
	rec_path(h, idx, path);
	old = 0;
	if (stat(path, &st) == 0) {
		old = (unsigned long)st.st_size;
	}
	/* A write that needs more room can fail, as on a full Palm. */
	if (alen + blen > old && (pm_plat_alloc_fails()
		|| (pm_posix_store_cap > 0
			&& store_bytes() - old + alen + blen > pm_posix_store_cap)))
	{
		return PM_ERR_STORE;
	}
	f = fopen(path, "wb");
	if (f == NULL) {
		return PM_ERR_STORE;
	}
	ok = alen == 0 || fwrite(a, 1, alen, f) == alen;
	if (b != NULL) {
		ok = ok && (blen == 0 || fwrite(b, 1, blen, f) == blen);
	} else {
		unsigned long i;

		for (i = 0; ok && i < blen; i ++) {
			ok = fputc(0, f) != EOF;
		}
	}
	if (fclose(f) != 0 || !ok) {
		return PM_ERR_STORE;
	}
	if ((long)idx == stores[h].count) {
		stores[h].count ++;
	}
	return PM_OK;
}

int
pm_plat_store_write(long h, unsigned long idx, unsigned long off,
	const void *data, unsigned long len)
{
	char path[STORE_PATH];
	struct stat st;
	FILE *f;
	int ok;

	if (h < 0 || h >= MAX_STORES || !stores[h].used || (long)idx >= stores[h].count) {
		return PM_ERR_PARAM;
	}
	rec_path(h, idx, path);
	if (stat(path, &st) != 0 || off + len > (unsigned long)st.st_size) {
		return PM_ERR_PARAM;
	}
	f = fopen(path, "r+b");
	if (f == NULL) {
		return PM_ERR_STORE;
	}
	ok = fseek(f, (long)off, SEEK_SET) == 0 && (len == 0 || fwrite(data, 1, len, f) == len);
	if (fclose(f) != 0 || !ok) {
		return PM_ERR_STORE;
	}
	return PM_OK;
}

int
pm_plat_store_cut(long h, unsigned long n)
{
	char path[STORE_PATH];

	if (h < 0 || h >= MAX_STORES || !stores[h].used) {
		return PM_ERR_PARAM;
	}
	while (stores[h].count > (long)n) {
		stores[h].count --;
		rec_path(h, (unsigned long)stores[h].count, path);
		unlink(path);
	}
	return PM_OK;
}
