#ifndef AUTH_H
#define AUTH_H

#define USERS_FILE "users.txt"
#define DATA_DIR "data"

int auth_valid_name(const char *name);
int auth_check(const char *user, const char *pass);
int auth_add(const char *user, const char *pass);

#endif
