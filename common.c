#include "common.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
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

/*
 * Echoes '*' per character, which needs non-canonical mode: in canonical mode
 * the terminal only hands us the line after Enter. Not a tty (scripts, tests):
 * fall back to a plain line read.
 */
int read_password(const char *prompt, char *buf, size_t size)
{
	struct termios old, raw;
	size_t n = 0;
	char c;

	fputs(prompt, stdout);
	fflush(stdout);

	if (!isatty(STDIN_FILENO)) {
		if (!fgets(buf, size, stdin))
			return -1;
		buf[strcspn(buf, "\n")] = '\0';
		return 0;
	}

	if (tcgetattr(STDIN_FILENO, &old) < 0)
		return -1;
	raw = old;
	raw.c_lflag &= ~(ECHO | ICANON);
	tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);

	while (read(STDIN_FILENO, &c, 1) == 1 && c != '\n') {
		if ((c == 127 || c == '\b') && n > 0) {
			n--;
			fputs("\b \b", stdout);
		} else if (c != 127 && c != '\b' && n < size - 1) {
			buf[n++] = c;
			fputc('*', stdout);
		}
		fflush(stdout);
	}
	buf[n] = '\0';

	tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);
	fputc('\n', stdout);
	return c == '\n' ? 0 : -1;
}
