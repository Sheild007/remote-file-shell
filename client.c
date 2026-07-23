#include "common.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define LOGIN_TRIES 3
#define LOST (-1)

static volatile sig_atomic_t interrupted;
static char user[64];

static void on_sigint(int sig)
{
	(void)sig;
	interrupted = 1;
}

static int connect_server(void)
{
	struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(PORT) };
	int fd = socket(AF_INET, SOCK_STREAM, 0);

	inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
	if (fd < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		perror("connect");
		return -1;
	}
	return fd;
}

/*
 * Reads frames until the server's final OK/ERR. DATA goes to stdout, or to
 * the file save_as when downloading. A partial download is deleted.
 * Returns 0 on OK, 1 on ERR, LOST if the connection died.
 */
static int read_reply(int fd, const char *save_as)
{
	char buf[MAX_PAYLOAD + 1];
	FILE *out = NULL;
	int failed = 0;
	int cancel_sent = 0;
	uint32_t len;
	int type;

	for (;;) {
		/* Checked between frames: the server stops streaming on CANCEL. */
		if (interrupted && !cancel_sent) {
			send_frame(fd, CANCEL, NULL, 0);
			cancel_sent = 1;
		}
		if (recv_frame(fd, &type, buf, &len) < 0) {
			fprintf(stderr, "connection lost\n");
			if (out) {
				fclose(out);
				remove(save_as);
			}
			return LOST;
		}
		buf[len] = '\0';
		if (type == DATA && !save_as) {
			fwrite(buf, 1, len, stdout);
		} else if (type == DATA && !failed) {
			if (!out)
				out = fopen(save_as, "wb");
			if (!out || fwrite(buf, 1, len, out) != len) {
				perror(save_as);
				failed = 1;
			}
		} else if (type == OK || type == ERR) {
			/* An empty remote file sends no DATA, so create it here. */
			if (save_as && type == OK && !failed && !out)
				out = fopen(save_as, "wb");
			if (save_as && type == OK && !failed && !out) {
				perror(save_as);
				failed = 1;
			}
			if (out) {
				if (fclose(out) != 0)
					failed = 1;
				if (type == ERR || failed)
					remove(save_as);
			}
			if (len)
				fprintf(type == OK ? stdout : stderr, "%s%s\n",
					type == ERR ? "error: " : "", buf);
			return type == OK && !failed ? 0 : 1;
		}
	}
}

static int request(int fd, const char *line, const char *save_as)
{
	interrupted = 0;
	if (send_frame(fd, REQ, line, strlen(line)) < 0) {
		fprintf(stderr, "connection lost\n");
		return LOST;
	}
	return read_reply(fd, save_as);
}

/* Uploads a local file into the server-side working directory. */
static int upload(int fd, const char *line)
{
	const char *local = line + 4;
	const char *name = strrchr(local, '/');
	char req[1100], buf[16384];
	size_t n;
	FILE *f;
	int r;

	name = name ? name + 1 : local;
	if (!*name) {
		fprintf(stderr, "usage: put <file>\n");
		return 1;
	}
	f = fopen(local, "rb");
	if (!f) {
		perror(local);
		return 1;
	}

	snprintf(req, sizeof(req), "put %s", name);
	r = request(fd, req, NULL);
	if (r != 0) {
		fclose(f);
		return r;
	}
	while (!interrupted && (n = fread(buf, 1, sizeof(buf), f)) > 0) {
		if (send_frame(fd, DATA, buf, n) < 0) {
			fclose(f);
			fprintf(stderr, "connection lost\n");
			return LOST;
		}
	}
	if (ferror(f))
		perror(local);
	r = send_frame(fd, ferror(f) || interrupted ? CANCEL : END, NULL, 0);
	interrupted = 0;
	fclose(f);
	if (r < 0) {
		fprintf(stderr, "connection lost\n");
		return LOST;
	}
	return read_reply(fd, NULL);
}

/* Downloads into the current local directory under the remote file's name. */
static int download(int fd, const char *line)
{
	const char *path = line + 4;
	const char *name = strrchr(path, '/');

	name = name ? name + 1 : path;
	if (!*name) {
		fprintf(stderr, "usage: get <file>\n");
		return 1;
	}
	return request(fd, line, name);
}

static int login(int fd, const char *name)
{
	char pass[64], line[128];
	int r = 1;

	for (int i = 0; i < LOGIN_TRIES && r == 1; i++) {
		if (read_password("Password: ", pass, sizeof(pass)) < 0)
			return 1;
		snprintf(line, sizeof(line), "login %s %s", name, pass);
		r = request(fd, line, NULL);
	}
	memset(pass, 0, sizeof(pass));
	memset(line, 0, sizeof(line));
	if (r == 0)
		snprintf(user, sizeof(user), "%s", name);
	return r;
}

static void trim(char *s)
{
	size_t n = strlen(s);

	while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == ' '))
		s[--n] = '\0';
}

static int shell(int fd)
{
	char line[1024];

	for (;;) {
		printf("%s> ", user[0] ? user : "");
		fflush(stdout);

		if (!fgets(line, sizeof(line), stdin)) {
			/* Ctrl+C interrupts fgets without SA_RESTART; Ctrl+D is real EOF. */
			if (interrupted) {
				interrupted = 0;
				clearerr(stdin);
				putchar('\n');
				continue;
			}
			return 0;
		}
		trim(line);

		if (strcmp(line, "exit") == 0)
			return 0;
		if (strncmp(line, "login ", 6) == 0) {
			if (user[0])
				fprintf(stderr, "already logged in as %s\n", user);
			else if (login(fd, line + 6) == LOST)
				return 1;
		} else if (strncmp(line, "get ", 4) == 0) {
			if (download(fd, line) == LOST)
				return 1;
		} else if (strncmp(line, "put ", 4) == 0) {
			if (upload(fd, line) == LOST)
				return 1;
		} else if (line[0] && request(fd, line, NULL) == LOST) {
			return 1;
		}
		interrupted = 0;
	}
}

int main(int argc, char **argv)
{
	struct sigaction sa = { .sa_handler = on_sigint };
	int fd, rc;

	if (argc != 1 && !(argc == 3 && strcmp(argv[1], "login") == 0)) {
		fprintf(stderr, "usage: %s [login <username>]\n", argv[0]);
		return 1;
	}

	/* No SA_RESTART: Ctrl+C must interrupt blocking reads, not resume them. */
	sigaction(SIGINT, &sa, NULL);

	fd = connect_server();
	if (fd < 0)
		return 1;

	if (argc == 3) {
		rc = login(fd, argv[2]);
		if (rc != 0) {
			close(fd);
			return 1;
		}
	}
	rc = shell(fd);
	close(fd);
	return rc;
}
