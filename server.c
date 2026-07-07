#include "auth.h"
#include "common.h"

#include <stdio.h>
#include <string.h>

static int adduser(const char *name)
{
	char pass[64];

	if (read_password("Password: ", pass, sizeof(pass)) < 0)
		return 1;
	if (auth_add(name, pass) < 0) {
		fprintf(stderr, "cannot add user '%s' (invalid or already exists)\n", name);
		return 1;
	}
	printf("user '%s' added\n", name);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 3 && strcmp(argv[1], "adduser") == 0)
		return adduser(argv[2]);
	fprintf(stderr, "usage: %s adduser <name>\n", argv[0]);
	return 1;
}
