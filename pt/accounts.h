/*
 * Local account records for pt/login.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later.
 */
#ifndef PT_LOGIN_ACCOUNTS_H
#define PT_LOGIN_ACCOUNTS_H

#include <stddef.h>

#define LOGIN_NAME_SIZE 33
#define LOGIN_PASSWORD_SIZE 129
#define LOGIN_HOME_SIZE 260
#define LOGIN_SALT_KEY_SIZE 32
#define LOGIN_SALT_SIZE 16

struct login_paths {
    char key[17];
    char passwd[16];
    char shadow[16];
    char pending[18];
    char transaction[18];
    char backup[18];
};

struct login_account {
    unsigned short uid, gid;
    char home[LOGIN_HOME_SIZE];
    int change_required;
};

enum login_result {
    LOGIN_OK, LOGIN_DENIED, LOGIN_DATABASE_ERROR
};

void login_paths_init(struct login_paths *paths, char drive);
enum login_result login_authenticate(const struct login_paths *paths, const char *name,
                                     const char *password, long today, struct login_account *account);
int login_change_password(const struct login_paths *paths, const char *name,
                          const char *old_password, const char *password, long today);
void login_clear(void *data, size_t size);
void login_salt(const unsigned char key[LOGIN_SALT_KEY_SIZE], const char *name,
                const char *previous, char salt[LOGIN_SALT_SIZE]);
char *login_sha512_crypt(const char *key, const char *setting, char *output);

#endif
