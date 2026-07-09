#include "auth.h"
#include "common.h"

#include <arpa/inet.h>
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
	struct epoll_event ev = { .events = EPOLLIN };
	struct timeval tv = { .tv_sec = IO_TIMEOUT_SEC };
	int fd = accept(lfd, NULL, NULL);

	if (fd < 0)
		return;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	ev.data.fd = fd;
	epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ev);
}

static void echo_frame(int ep, int fd)
{
	static char buf[MAX_PAYLOAD];
	uint32_t len;
	int type;

	if (recv_frame(fd, &type, buf, &len) < 0 ||
	    send_frame(fd, type, buf, len) < 0) {
		epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL);
		close(fd);
	}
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
	ev.data.fd = lfd;
	epoll_ctl(ep, EPOLL_CTL_ADD, lfd, &ev);
	printf("listening on port %d\n", PORT);

	for (;;) {
		int n = epoll_wait(ep, events, MAX_EVENTS, -1);
		for (int i = 0; i < n; i++) {
			if (events[i].data.fd == lfd)
				add_client(ep, lfd);
			else
				echo_frame(ep, events[i].data.fd);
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
