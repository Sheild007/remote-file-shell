#include "auth.h"
#include "common.h"
#include "server.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PATHBUF 512

static int reply_fmt(struct conn *c, int type, const char *fmt, va_list ap)
{
	char msg[512];
	int n = vsnprintf(msg, sizeof(msg), fmt, ap);

	if (n >= (int)sizeof(msg))
		n = sizeof(msg) - 1;
	return send_frame(c->fd, type, msg, n);
}

int reply_ok(struct conn *c, const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = reply_fmt(c, OK, fmt, ap);
	va_end(ap);
	return r;
}

int reply_err(struct conn *c, const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = reply_fmt(c, ERR, fmt, ap);
	va_end(ap);
	return r;
}

int reply_data(struct conn *c, const void *buf, uint32_t len)
{
	return send_frame(c->fd, DATA, buf, len);
}

static int do_login(struct conn *c, char *args)
{
	char *pass = strchr(args, ' ');

	if (c->logged_in)
		return reply_err(c, "already logged in");
	if (!pass)
		return reply_err(c, "usage: login <username>");
	*pass++ = '\0';

	if (!auth_valid_name(args) || !auth_check(args, pass)) {
		server_log("login failed for '%s'", args);
		return reply_err(c, "invalid username or password");
	}
	c->logged_in = 1;
	snprintf(c->user, sizeof(c->user), "%s", args);
	strcpy(c->cwd, "/");
	server_log("%s logged in", c->user);
	return reply_ok(c, "welcome %s", c->user);
}

/*
 * Turns a user-supplied path into a "logical" path (what the user sees,
 * rooted at their home) and the real path on disk. Normalising lexically
 * instead of calling realpath() is deliberate: realpath fails for files that
 * do not exist yet (touch, mkdir, put). It is safe because users can never
 * create symlinks, so a ".."-free logical path cannot leave their directory.
 */
static int resolve(struct conn *c, const char *arg, char *logical, char *real)
{
	char tmp[2 * PATHBUF + 2], *save, *tok;

	if (arg[0] == '/')
		snprintf(tmp, sizeof(tmp), "%s", arg);
	else
		snprintf(tmp, sizeof(tmp), "%s/%s", c->cwd, arg);

	logical[0] = '\0';
	for (tok = strtok_r(tmp, "/", &save); tok; tok = strtok_r(NULL, "/", &save)) {
		if (strcmp(tok, ".") == 0)
			continue;
		if (strcmp(tok, "..") == 0) {
			char *slash = strrchr(logical, '/');
			if (!slash)
				return -1;
			*slash = '\0';
			continue;
		}
		if (strlen(logical) + strlen(tok) + 2 > PATHBUF)
			return -1;
		strcat(logical, "/");
		strcat(logical, tok);
	}
	snprintf(real, PATHBUF, "%s/%s%s", DATA_DIR, c->user, logical);
	if (!logical[0])
		strcpy(logical, "/");
	return 0;
}

/* Resolves a mandatory path argument; on failure the error is already sent. */
static int need_path(struct conn *c, const char *arg, char *logical, char *real)
{
	if (!arg[0]) {
		reply_err(c, "missing path");
		return -1;
	}
	if (resolve(c, arg, logical, real) < 0) {
		reply_err(c, "path outside your home");
		return -1;
	}
	return 0;
}

static int finish(struct conn *c, int rc, const char *arg)
{
	if (rc < 0)
		return reply_err(c, "%s: %s", arg, strerror(errno));
	return reply_ok(c, "");
}

static int do_pwd(struct conn *c, char *args)
{
	(void)args;
	return reply_ok(c, "%s", c->cwd);
}

static int do_cd(struct conn *c, char *args)
{
	char logical[PATHBUF], real[PATHBUF];
	struct stat st;

	if (resolve(c, args[0] ? args : "/", logical, real) < 0)
		return reply_err(c, "path outside your home");
	if (stat(real, &st) < 0)
		return reply_err(c, "%s: %s", args, strerror(errno));
	if (!S_ISDIR(st.st_mode))
		return reply_err(c, "%s: not a directory", args);
	if (strlen(logical) >= sizeof(c->cwd))
		return reply_err(c, "path too long");
	strcpy(c->cwd, logical);
	return reply_ok(c, "");
}

static int ls_line(struct conn *c, const char *path, const char *name)
{
	char when[32], line[512];
	struct stat st;
	struct tm tm;

	if (stat(path, &st) < 0)
		return 0;
	localtime_r(&st.st_mtime, &tm);
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &tm);
	snprintf(line, sizeof(line), "%c %10lld %s %s\n",
		 S_ISDIR(st.st_mode) ? 'd' : '-', (long long)st.st_size, when, name);
	return reply_data(c, line, strlen(line));
}

static int do_ls(struct conn *c, char *args)
{
	char logical[PATHBUF], real[PATHBUF];
	struct dirent **list;
	struct stat st;
	int n;

	if (resolve(c, args[0] ? args : ".", logical, real) < 0)
		return reply_err(c, "path outside your home");
	if (stat(real, &st) < 0)
		return reply_err(c, "%s: %s", args, strerror(errno));
	if (!S_ISDIR(st.st_mode)) {
		ls_line(c, real, args);
		return reply_ok(c, "");
	}

	n = scandir(real, &list, NULL, alphasort);
	if (n < 0)
		return reply_err(c, "%s: %s", args, strerror(errno));
	for (int i = 0; i < n; i++) {
		if (strcmp(list[i]->d_name, ".") && strcmp(list[i]->d_name, "..")) {
			char path[2 * PATHBUF];
			snprintf(path, sizeof(path), "%s/%s", real, list[i]->d_name);
			ls_line(c, path, list[i]->d_name);
		}
		free(list[i]);
	}
	free(list);
	return reply_ok(c, "");
}

static int do_mkdir(struct conn *c, char *args)
{
	char logical[PATHBUF], real[PATHBUF];

	if (need_path(c, args, logical, real) < 0)
		return 0;
	return finish(c, mkdir(real, 0755), args);
}

static int do_rmdir(struct conn *c, char *args)
{
	char logical[PATHBUF], real[PATHBUF];

	if (need_path(c, args, logical, real) < 0)
		return 0;
	if (strcmp(logical, "/") == 0)
		return reply_err(c, "cannot remove your home directory");
	return finish(c, rmdir(real), args);
}

static int do_touch(struct conn *c, char *args)
{
	char logical[PATHBUF], real[PATHBUF];
	int fd, rc;

	if (need_path(c, args, logical, real) < 0)
		return 0;
	fd = open(real, O_WRONLY | O_CREAT, 0644);
	if (fd < 0)
		return finish(c, -1, args);
	rc = futimens(fd, NULL);
	close(fd);
	return finish(c, rc, args);
}

static int do_rm(struct conn *c, char *args)
{
	char logical[PATHBUF], real[PATHBUF];

	if (need_path(c, args, logical, real) < 0)
		return 0;
	return finish(c, unlink(real), args);
}

static int do_mv(struct conn *c, char *args)
{
	char l1[PATHBUF], r1[PATHBUF], l2[PATHBUF], r2[PATHBUF], moved[2 * PATHBUF];
	char *dst = strchr(args, ' ');
	struct stat st;
	int exists;

	if (!dst)
		return reply_err(c, "usage: mv <source> <destination>");
	*dst++ = '\0';
	if (need_path(c, args, l1, r1) < 0 || need_path(c, dst, l2, r2) < 0)
		return 0;
	if (strcmp(l1, "/") == 0)
		return reply_err(c, "cannot move your home directory");

	/* Like mv(1): moving onto a directory puts the source inside it. */
	exists = stat(r2, &st) == 0;
	if (exists && S_ISDIR(st.st_mode)) {
		const char *base = strrchr(r1, '/') + 1;
		snprintf(moved, sizeof(moved), "%s/%s", r2, base);
		return finish(c, rename(r1, moved), args);
	}
	if (exists)
		return reply_err(c, "%s: already exists", dst);
	return finish(c, rename(r1, r2), args);
}

/* True if the client sent CANCEL (or hung up) while we were streaming. */
static int cancel_requested(int fd)
{
	unsigned char hdr[5];
	ssize_t r = recv(fd, hdr, sizeof(hdr), MSG_DONTWAIT);

	return r == 0 || (r > 0 && hdr[0] == CANCEL);
}

/* Streams a file as DATA frames, then sends the closing OK. */
static int stream_file(struct conn *c, const char *real, const char *arg)
{
	char buf[16384];
	struct stat st;
	ssize_t n;
	int fd = open(real, O_RDONLY);

	if (fd < 0)
		return reply_err(c, "%s: %s", arg, strerror(errno));
	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return reply_err(c, "%s: not a regular file", arg);
	}
	while ((n = read(fd, buf, sizeof(buf))) > 0) {
		if (reply_data(c, buf, n) < 0) {
			close(fd);
			return -1;
		}
		if (cancel_requested(c->fd)) {
			close(fd);
			return reply_err(c, "cancelled");
		}
	}
	close(fd);
	if (n < 0)
		return reply_err(c, "%s: %s", arg, strerror(errno));
	return reply_ok(c, "");
}

static int do_cat(struct conn *c, char *args)
{
	char logical[PATHBUF], real[PATHBUF];

	if (need_path(c, args, logical, real) < 0)
		return 0;
	return stream_file(c, real, args);
}

static int do_write(struct conn *c, char *args)
{
	char logical[PATHBUF], real[PATHBUF];
	char *text = strchr(args, ' ');
	FILE *f;
	int rc;

	if (!text)
		return reply_err(c, "usage: write <file> <text>");
	*text++ = '\0';
	if (need_path(c, args, logical, real) < 0)
		return 0;
	f = fopen(real, "w");
	if (!f)
		return finish(c, -1, args);
	fprintf(f, "%s\n", text);
	rc = fclose(f);
	return finish(c, rc == 0 ? 0 : -1, args);
}

static int write_all(int fd, const char *p, size_t n)
{
	while (n > 0) {
		ssize_t w = write(fd, p, n);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return -1;
		p += w;
		n -= w;
	}
	return 0;
}

/*
 * Upload: reply OK (ready), then take DATA frames until END. The data goes to
 * "<name>.part<fd>" and is renamed on success, so readers never see a half-written
 * file and a cancelled or dropped upload leaves the old file untouched.
 * On a disk error we keep reading until END so the stream stays in sync.
 */
static int do_put(struct conn *c, char *args)
{
	char logical[PATHBUF], real[PATHBUF], part[PATHBUF + 16];
	char buf[MAX_PAYLOAD];
	uint32_t len;
	int type, fd, failed = 0;

	if (need_path(c, args, logical, real) < 0)
		return 0;
	/* The fd makes the name unique, so two uploads of one file cannot clash. */
	snprintf(part, sizeof(part), "%s.part%d", real, c->fd);
	fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return finish(c, -1, args);
	if (reply_ok(c, "") < 0)
		goto drop;

	for (;;) {
		if (recv_frame(c->fd, &type, buf, &len) < 0)
			goto drop;
		if (type == DATA) {
			if (!failed && write_all(fd, buf, len) < 0)
				failed = 1;
		} else if (type == END) {
			break;
		} else {
			close(fd);
			unlink(part);
			return type == CANCEL ? reply_err(c, "upload cancelled") : -1;
		}
	}
	if (close(fd) < 0)
		failed = 1;
	if (failed || rename(part, real) < 0) {
		int saved = failed ? EIO : errno;
		unlink(part);
		errno = saved;
		return finish(c, -1, args);
	}
	server_log("%s uploaded %s", c->user, logical);
	return reply_ok(c, "uploaded %s", logical);

drop:
	close(fd);
	unlink(part);
	return -1;
}

static const struct {
	const char *name;
	int (*fn)(struct conn *, char *);
} commands[] = {
	{ "pwd", do_pwd },
	{ "cd", do_cd },
	{ "ls", do_ls },
	{ "mkdir", do_mkdir },
	{ "rmdir", do_rmdir },
	{ "touch", do_touch },
	{ "rm", do_rm },
	{ "mv", do_mv },
	{ "cat", do_cat },
	{ "get", do_cat },
	{ "put", do_put },
	{ "write", do_write },
};

/* Returns -1 only when the connection is unusable and should be closed. */
int ops_handle(struct conn *c, char *line)
{
	char *args = strchr(line, ' ');

	if (args)
		*args++ = '\0';
	else
		args = line + strlen(line);

	if (strcmp(line, "login") == 0)
		return do_login(c, args);
	if (!c->logged_in)
		return reply_err(c, "please login first");
	for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
		if (strcmp(line, commands[i].name) == 0)
			return commands[i].fn(c, args);
	return reply_err(c, "unknown command: %s", line);
}
