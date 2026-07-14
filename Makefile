CC = gcc
CFLAGS = -Wall -Wextra -std=c11 -D_GNU_SOURCE -g
LDFLAGS = -pthread

all: server client

client: client.o common.o
	$(CC) $(LDFLAGS) $^ -o $@

server: server.o common.o auth.o sha256.o pool.o ops.o
	$(CC) $(LDFLAGS) $^ -o $@

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f *.o client server

.PHONY: all clean
