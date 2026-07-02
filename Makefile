CC = gcc
CFLAGS = -Wall -Wextra -std=c11 -D_GNU_SOURCE -g
LDFLAGS = -pthread

all:

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f *.o client server

.PHONY: all clean
