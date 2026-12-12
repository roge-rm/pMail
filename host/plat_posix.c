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
