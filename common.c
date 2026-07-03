#include "common.h"

#include <arpa/inet.h>
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>

int send_all(int fd, const void *buf, size_t n)
{
	const char *p = buf;

	while (n > 0) {
		ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return -1;
		p += w;
		n -= w;
	}
	return 0;
}

/* Retries on EINTR so a signal never leaves a frame half-read. */
int recv_all(int fd, void *buf, size_t n)
{
	char *p = buf;

	while (n > 0) {
		ssize_t r = recv(fd, p, n, 0);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return -1;
		p += r;
		n -= r;
	}
	return 0;
}

int send_frame(int fd, int type, const void *payload, uint32_t len)
{
	unsigned char hdr[5];
	uint32_t be = htonl(len);

	hdr[0] = type;
	memcpy(hdr + 1, &be, 4);
	if (send_all(fd, hdr, 5) < 0)
		return -1;
	return len ? send_all(fd, payload, len) : 0;
}

int recv_frame(int fd, int *type, void *payload, uint32_t *len)
{
	unsigned char hdr[5];
	uint32_t be;

	if (recv_all(fd, hdr, 5) < 0)
		return -1;
	memcpy(&be, hdr + 1, 4);
	*len = ntohl(be);
	if (*len > MAX_PAYLOAD)
		return -1;
	*type = hdr[0];
	return *len ? recv_all(fd, payload, *len) : 0;
}
