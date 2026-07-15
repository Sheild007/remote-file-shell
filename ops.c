#include "auth.h"
#include "common.h"
#include "server.h"

#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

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

static const struct {
	const char *name;
	int (*fn)(struct conn *, char *);
} commands[] = {
	{ "pwd", do_pwd },
	{ "cd", do_cd },
	{ "ls", do_ls },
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
