#include "auth.h"

#include "sha256.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define SALT_BYTES 16

/* Names become directory names, so only allow characters that cannot escape. */
int auth_valid_name(const char *name)
{
	size_t n = strlen(name);

	if (n == 0 || n > 32)
		return 0;
	for (; *name; name++)
		if (!isalnum((unsigned char)*name) && *name != '_' && *name != '-')
			return 0;
	return 1;
}

static void hash_hex(const char *salt, const char *pass, char out[65])
{
	unsigned char d[32];
	char buf[256];
	int i;

	snprintf(buf, sizeof(buf), "%s%s", salt, pass);
	sha256(buf, strlen(buf), d);
	for (i = 0; i < 32; i++)
		sprintf(out + 2 * i, "%02x", d[i]);
}

int auth_check(const char *user, const char *pass)
{
	char line[256], name[64], salt[64], hash[65], want[65];
	FILE *f = fopen(USERS_FILE, "r");
	int ok = 0;

	if (!f)
		return 0;
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "%63[^:]:%63[^:]:%64s", name, salt, hash) != 3)
			continue;
		if (strcmp(name, user) == 0) {
			hash_hex(salt, pass, want);
			ok = strcmp(want, hash) == 0;
			break;
		}
	}
	fclose(f);
	return ok;
}

static int user_exists(const char *user)
{
	char line[256], name[64];
	FILE *f = fopen(USERS_FILE, "r");
	int found = 0;

	if (!f)
		return 0;
	while (fgets(line, sizeof(line), f))
		if (sscanf(line, "%63[^:]", name) == 1 && strcmp(name, user) == 0)
			found = 1;
	fclose(f);
	return found;
}

int auth_add(const char *user, const char *pass)
{
	unsigned char raw[SALT_BYTES];
	char salt[2 * SALT_BYTES + 1], hash[65], dir[128];
	FILE *rnd, *f;
	int i;

	if (!auth_valid_name(user) || user_exists(user))
		return -1;

	/* A per-user random salt stops identical passwords sharing a hash. */
	rnd = fopen("/dev/urandom", "rb");
	if (!rnd || fread(raw, 1, sizeof(raw), rnd) != sizeof(raw)) {
		if (rnd)
			fclose(rnd);
		return -1;
	}
	fclose(rnd);
	for (i = 0; i < SALT_BYTES; i++)
		sprintf(salt + 2 * i, "%02x", raw[i]);
	hash_hex(salt, pass, hash);

	f = fopen(USERS_FILE, "a");
	if (!f)
		return -1;
	fprintf(f, "%s:%s:%s\n", user, salt, hash);
	fclose(f);

	mkdir(DATA_DIR, 0755);
	snprintf(dir, sizeof(dir), "%s/%s", DATA_DIR, user);
	return mkdir(dir, 0755);
}
