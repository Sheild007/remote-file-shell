#include "auth.h"
#include "common.h"
#include "server.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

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
	return reply_err(c, "unknown command: %s", line);
}
