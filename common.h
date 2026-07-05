#ifndef COMMON_H
#define COMMON_H

#include <stddef.h>
#include <stdint.h>

#define PORT 5050
#define MAX_PAYLOAD 65536

enum { REQ = 1, OK, ERR, DATA, END, CANCEL };

int send_all(int fd, const void *buf, size_t n);
int recv_all(int fd, void *buf, size_t n);
int send_frame(int fd, int type, const void *payload, uint32_t len);
int recv_frame(int fd, int *type, void *payload, uint32_t *len);
int read_password(const char *prompt, char *buf, size_t size);

#endif
