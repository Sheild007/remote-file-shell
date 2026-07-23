#include "auth.h"
#include "common.h"
#include "pool.h"
#include "server.h"

#include <arpa/inet.h>
#include <stdarg.h>
#include <time.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define MAX_EVENTS 64
#define IO_TIMEOUT_SEC 30
#define WORKERS 4

void server_log(const char *fmt, ...)
{
	char stamp[32];
	struct tm tm;
	time_t now = time(NULL);
	char msg[256];
	va_list ap;

	localtime_r(&now, &tm);
	strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm);
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	/* One printf call so lines from different workers do not interleave. */
	printf("[%s] %s\n", stamp, msg);
	fflush(stdout);
}

static int adduser(const char *name)
{
	char pass[64];

	if (read_password("Password: ", pass, sizeof(pass)) < 0)
		return 1;
	if (auth_add(name, pass) < 0) {
		fprintf(stderr, "cannot add user '%s' (invalid or already exists)\n", name);
		return 1;
	}
	printf("user '%s' added\n", name);
	return 0;
}

static int listen_on(int port)
{
	struct sockaddr_in addr = { .sin_family = AF_INET,
				    .sin_port = htons(port),
				    .sin_addr.s_addr = htonl(INADDR_ANY) };
	int one = 1;
	int fd = socket(AF_INET, SOCK_STREAM, 0);

	if (fd < 0)
		return -1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
	    listen(fd, 128) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static void add_client(int ep, int lfd)
{
	struct epoll_event ev = { .events = EPOLLIN | EPOLLONESHOT };
	struct timeval tv = { .tv_sec = IO_TIMEOUT_SEC };
	struct conn *c;
	int fd = accept(lfd, NULL, NULL);

	if (fd < 0)
		return;
	c = calloc(1, sizeof(*c));
	c->fd = fd;
	c->ep = ep;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	ev.data.ptr = c;
	epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ev);
}

/*
 * Runs on a worker. EPOLLONESHOT keeps the fd out of epoll while we own it,
 * so a connection is never in two workers at once and needs no lock; we hand
 * it back by re-arming at the end.
 */
static void handle_conn(void *arg)
{
	struct epoll_event ev = { .events = EPOLLIN | EPOLLONESHOT };
	struct conn *c = arg;
	char buf[MAX_PAYLOAD + 1];
	uint32_t len;
	int type;

	/*
	 * A CANCEL arriving here is late: the transfer it targeted had already
	 * finished. Ignore it rather than treating it as a protocol error.
	 */
	if (recv_frame(c->fd, &type, buf, &len) < 0 ||
	    (type != REQ && type != CANCEL) ||
	    (type == REQ && (buf[len] = '\0', ops_handle(c, buf)) < 0)) {
		epoll_ctl(c->ep, EPOLL_CTL_DEL, c->fd, NULL);
		close(c->fd);
		free(c);
		return;
	}
	ev.data.ptr = c;
	epoll_ctl(c->ep, EPOLL_CTL_MOD, c->fd, &ev);
}

static int serve(void)
{
	struct epoll_event ev = { .events = EPOLLIN }, events[MAX_EVENTS];
	int lfd = listen_on(PORT);
	int ep = epoll_create1(0);

	if (lfd < 0 || ep < 0) {
		perror("server");
		return 1;
	}
	ev.data.ptr = NULL;
	epoll_ctl(ep, EPOLL_CTL_ADD, lfd, &ev);
	pool_start(WORKERS, handle_conn);
	printf("listening on port %d\n", PORT);
	fflush(stdout);

	for (;;) {
		int n = epoll_wait(ep, events, MAX_EVENTS, -1);
		for (int i = 0; i < n; i++) {
			if (events[i].data.ptr == NULL)
				add_client(ep, lfd);
			else
				pool_submit(events[i].data.ptr);
		}
	}
}

int main(int argc, char **argv)
{
	if (argc == 1)
		return serve();
	if (argc == 3 && strcmp(argv[1], "adduser") == 0)
		return adduser(argv[2]);
	fprintf(stderr, "usage: %s [adduser <name>]\n", argv[0]);
	return 1;
}
