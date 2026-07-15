#ifndef SERVER_H
#define SERVER_H

#include <stdint.h>

struct conn {
	int fd;
	int ep;
	int logged_in;
	char user[33];
	char cwd[512];
};

void server_log(const char *fmt, ...);
int reply_ok(struct conn *c, const char *fmt, ...);
int reply_err(struct conn *c, const char *fmt, ...);
int reply_data(struct conn *c, const void *buf, uint32_t len);

int ops_handle(struct conn *c, char *line);

#endif
