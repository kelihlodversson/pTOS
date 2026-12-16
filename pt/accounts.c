/*
 * Local account files and password changes for pt/login.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later.
 */
#include "accounts.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <mint/mintbind.h>

#define LINE_SIZE 1024
#define DATABASE_SIZE 65536
#define HASH_SIZE 128

struct shadow_entry {
    char hash[HASH_SIZE];
    long last_change, maximum, inactive, expires;
};

struct account_reader {
    FILE *file;
    size_t next, available;
    unsigned char bytes[4096];
};

void login_clear(void *data, size_t size)
{
    volatile unsigned char *p = data;
    while (size--)
        *p++ = 0;
}

void login_paths_init(struct login_paths *paths, char drive)
{
    snprintf(paths->key, sizeof paths->key, "%c:\\etc\\login.key", drive);
    snprintf(paths->passwd, sizeof paths->passwd, "%c:\\etc\\passwd", drive);
    snprintf(paths->shadow, sizeof paths->shadow, "%c:\\etc\\shadow", drive);
    snprintf(paths->pending, sizeof paths->pending, "%c:\\etc\\shadow.new", drive);
    snprintf(paths->transaction, sizeof paths->transaction, "%c:\\etc\\shadow.txn", drive);
    snprintf(paths->backup, sizeof paths->backup, "%c:\\etc\\shadow.old", drive);
}

/* Check names without following links. The kernel protects the whole directory,
 * including temporary copies of shadow on filesystems with fixed file modes. */
static int account_file(const char *path, long maximum)
{
    struct stat64 info;

    if (lstat64(path, &info) < 0)
        return errno == ENOENT ? 0 : -1;
    return S_ISREG(info.st_mode) && info.st_uid == 0 &&
           !(info.st_mode & 0022) && info.st_size <= maximum ? 1 : -1;
}

/* Keep the synced staged file intact until the replacement and removal of
 * the transaction marker are durable. A retry can rewrite a partial shadow. */
static int install_shadow(const struct login_paths *paths)
{
    unsigned char bytes[4096];
    FILE *input = fopen(paths->pending, "rb");
    FILE *output = NULL;
    size_t count;
    int ok = 0;

    if (!input)
        return 0;
    count = fread(bytes, 1, sizeof bytes, input);
    if (count && !ferror(input))
        output = fopen(paths->shadow, "wb");
    if (output) {
        while (count && fwrite(bytes, 1, count, output) == count)
            count = fread(bytes, 1, sizeof bytes, input);
        ok = !count && !ferror(input) && fflush(output) == 0 && Fsync(fileno(output)) >= 0;
        if (fclose(output) != 0)
            ok = 0;
    }
    if (fclose(input) != 0)
        ok = 0;
    if (!ok || Sync() < 0 || unlink(paths->transaction) < 0 || Sync() < 0)
        return 0;

    if (unlink(paths->pending) == 0)
        Sync();
    return 1;
}

static int recover_shadow(const struct login_paths *paths)
{
    int current = account_file(paths->shadow, DATABASE_SIZE);
    int pending = account_file(paths->pending, DATABASE_SIZE);
    int transaction = account_file(paths->transaction, 0);

    /* A backup from an older greeter may share FAT clusters with shadow.
     * Leave the volume intact for offline recovery of such an update. */
    if (current < 0 || pending < 0 || transaction < 0 || account_file(paths->backup, DATABASE_SIZE) != 0)
        return 0;
    if (transaction)
        return pending && Sync() >= 0 && install_shadow(paths);
    return current && (!pending || (unlink(paths->pending) == 0 && Sync() >= 0));
}

static int read_line(struct account_reader *reader, char line[LINE_SIZE])
{
    size_t used = 0;

    for (;;) {
        unsigned char c;

        if (reader->next == reader->available) {
            reader->next = 0;
            reader->available = fread(reader->bytes, 1, sizeof reader->bytes, reader->file);
            if (!reader->available)
                break;
        }
        c = reader->bytes[reader->next++];
        if (!c || used == LINE_SIZE - 1)
            return -1;
        line[used++] = (char)c;
        if (c == '\n')
            break;
    }
    line[used] = 0;
    return ferror(reader->file) ? -1 : used != 0;
}

static int for_user(const char *line, const char *name)
{
    size_t length = strlen(name);
    return !strncmp(line, name, length) && line[length] == ':';
}

static int fields_of(char *line, char **fields, size_t count)
{
    line[strcspn(line, "\r\n")] = 0;
    while (count--) {
        char *end = strchr(line, ':');
        *fields++ = line;
        if (!count)
            return 1;
        if (!end)
            return 0;
        *end = 0;
        line = end + 1;
    }
    return 0;
}

static int find_record(const char *path, const char *name, char record[LINE_SIZE])
{
    char line[LINE_SIZE];
    int result = 0, rc;
    FILE *file = fopen(path, "rb");
    struct account_reader reader = { file, 0, 0, { 0 } };

    if (!file)
        return -1;
    while ((rc = read_line(&reader, line)) > 0) {
        if (for_user(line, name)) {
            if (result) {
                rc = -1;
                break;
            }
            strcpy(record, line);
            result = 1;
        }
    }
    if (fclose(file) != 0 || rc < 0)
        return -1;
    return result;
}

static int number(const char *text, long maximum, long *value)
{
    long result = 0;

    if (!*text)
        return 0;
    while (*text) {
        int digit = *text++ - '0';
        if (digit < 0 || digit > 9 || result > (maximum - digit) / 10)
            return 0;
        result = result * 10 + digit;
    }
    *value = result;
    return 1;
}

static int day_field(const char *text, long *day)
{
    if (!*text || !strcmp(text, "-1")) {
        *day = -1;
        return 1;
    }
    return number(text, LONG_MAX, day);
}

static int lookup_passwd(const struct login_paths *paths, const char *name, struct login_account *account)
{
    char line[LINE_SIZE], *fields[6], *shell, *home;
    long uid, gid;
    int result = find_record(paths->passwd, name, line);

    if (result != 1)
        return result;
    /* Split off the shell first so the home field can hold a GEMDOS
     * drive prefix, as well as a Unix-style path rooted on the boot drive. */
    shell = strrchr(line, ':');
    if (!shell)
        return 0;
    *shell = 0;
    if (!fields_of(line, fields, 6) || strcmp(fields[1], "x") ||
        !number(fields[2], 65534, &uid) || !uid || !number(fields[3], 65534, &gid))
        return 0;
    home = fields[5];
    if ((*home == '/' || *home == '\\') && !strchr(home, ':') &&
        strlen(home) < sizeof account->home - 2) {
        snprintf(account->home, sizeof account->home, "%c:%s", paths->passwd[0], home);
    } else if (strlen(home) >= 3 && strlen(home) < sizeof account->home &&
               home[0] >= 'A' && home[0] <= 'Z' && home[1] == ':' &&
               (home[2] == '/' || home[2] == '\\') && !strchr(home + 2, ':')) {
        strcpy(account->home, home);
    } else {
        return 0;
    }
    account->uid = uid;
    account->gid = gid;
    return 1;
}

static int lookup_shadow(const struct login_paths *paths, const char *name, struct shadow_entry *entry)
{
    char line[LINE_SIZE], *fields[9];
    int result = find_record(paths->shadow, name, line);

    if (result != 1)
        return result;
    if (!fields_of(line, fields, 9) || strchr(fields[8], ':') ||
        strlen(fields[1]) >= sizeof entry->hash ||
        !day_field(fields[2], &entry->last_change) ||
        !day_field(fields[4], &entry->maximum) ||
        !day_field(fields[6], &entry->inactive) ||
        !day_field(fields[7], &entry->expires))
        return 0;
    strcpy(entry->hash, fields[1]);
    return 1;
}

static int password_matches(const struct shadow_entry *entry, const char *password)
{
    char digest[HASH_SIZE] = {0};
    unsigned difference = 0;
    size_t i, length = strlen(entry->hash);

    if (!length)
        return entry->last_change == 0 && !*password;
    if (strncmp(entry->hash, "$6$", 3))
        return 0;
    difference = login_sha512_crypt(password, entry->hash, digest) != digest;
    for (i = 0; i <= length; ++i)
        difference |= (unsigned char)digest[i] ^ (unsigned char)entry->hash[i];
    login_clear(digest, sizeof digest);
    return difference == 0;
}

enum login_result login_authenticate(const struct login_paths *paths, const char *name,
                                     const char *password, long today, struct login_account *account)
{
    struct stat64 directory;
    char etc[] = "A:\\etc";
    struct shadow_entry entry;
    long age;
    int user, shadow;

    etc[0] = paths->passwd[0];
    if (today <= 0 || lstat64(etc, &directory) < 0 || !S_ISDIR(directory.st_mode) ||
        directory.st_uid != 0 || (directory.st_mode & 0077) ||
        account_file(paths->passwd, DATABASE_SIZE) != 1 || !recover_shadow(paths))
        return LOGIN_DATABASE_ERROR;
    if (!*name || strpbrk(name, ":\r\n"))
        return LOGIN_DENIED;
    user = lookup_passwd(paths, name, account);
    shadow = lookup_shadow(paths, name, &entry);
    if (user < 0 || shadow < 0)
        return LOGIN_DATABASE_ERROR;
    if (!user || !shadow || (entry.expires > 0 && today >= entry.expires) ||
        !password_matches(&entry, password))
        return LOGIN_DENIED;

    if (entry.last_change > today)
        return LOGIN_DATABASE_ERROR;
    age = today - entry.last_change;
    account->change_required = entry.last_change == 0 ||
        (entry.last_change > 0 && entry.maximum >= 0 && age >= entry.maximum);
    if (entry.last_change > 0 && account->change_required && entry.inactive >= 0 &&
        age - entry.maximum >= entry.inactive)
        return LOGIN_DENIED;
    return LOGIN_OK;
}

static int new_hash(const struct login_paths *paths, const char *name, const char *password,
                    char hash[HASH_SIZE])
{
    unsigned char key[LOGIN_SALT_KEY_SIZE];
    const char prefix[] = "$6$rounds=100000$";
    char setting[] = "$6$rounds=100000$................$";
    struct shadow_entry entry;
    FILE *file;
    int valid;

    if (lookup_shadow(paths, name, &entry) != 1 || account_file(paths->key, LOGIN_SALT_KEY_SIZE) != 1)
        return 0;
    file = fopen(paths->key, "rb");
    if (!file)
        return 0;
    valid = fread(key, 1, sizeof key, file) == sizeof key && fgetc(file) == EOF && !ferror(file);
    if (fclose(file) != 0)
        valid = 0;
    if (valid)
        login_salt(key, name, entry.hash, setting + sizeof prefix - 1);
    login_clear(key, sizeof key);
    return valid && login_sha512_crypt(password, setting, hash) == hash;
}

static int stage_shadow(const struct login_paths *paths, const char *name, const char *hash, long today)
{
    char line[LINE_SIZE];
    char replacement[LINE_SIZE];
    size_t written = 0;
    int matches = 0, rc, ok = 0;
    FILE *input = fopen(paths->shadow, "rb");
    struct account_reader reader = { input, 0, 0, { 0 } };
    FILE *output;

    if (!input)
        return 0;
    output = fopen(paths->pending, "wb");
    if (!output) {
        fclose(input);
        return 0;
    }
    while ((rc = read_line(&reader, line)) > 0) {
        const char *record = line;
        size_t length = strlen(line);

        if (for_user(line, name)) {
            char *old_hash = strchr(line, ':') + 1;
            char *old_date = strchr(old_hash, ':');
            char *rest = old_date ? strchr(old_date + 1, ':') : NULL;
            int result;

            if (++matches != 1 || !rest)
                break;
            result = snprintf(replacement, sizeof replacement, "%s:%s:%ld%s", name, hash, today, rest);
            if (result < 0 || (size_t)result >= sizeof replacement)
                break;
            record = replacement;
            length = result;
        }
        if (length > DATABASE_SIZE - written || fwrite(record, 1, length, output) != length)
            break;
        written += length;
    }
    if (rc == 0 && matches == 1 && fflush(output) == 0 && Fsync(fileno(output)) >= 0)
        ok = 1;
    if (fclose(output) != 0)
        ok = 0;
    if (fclose(input) != 0)
        ok = 0;
    if (!ok && unlink(paths->pending) == 0) {
        /* Discard the partial replacement before returning to the form. */
        Sync();
    }
    return ok;
}

int login_change_password(const struct login_paths *paths, const char *name,
                          const char *old_password, const char *password, long today)
{
    char hash[HASH_SIZE];
    struct login_account account;
    FILE *transaction;
    int staged;

    if (strlen(password) < 15 || !strcmp(password, old_password) ||
        login_authenticate(paths, name, old_password, today, &account) != LOGIN_OK ||
        !account.change_required || !new_hash(paths, name, password, hash))
        return 0;
    staged = stage_shadow(paths, name, hash, today);
    login_clear(hash, sizeof hash);
    if (!staged || Sync() < 0)
        return 0;
    transaction = fopen(paths->transaction, "wb");
    if (!transaction || fclose(transaction) != 0 || Sync() < 0)
        return 0;
    return install_shadow(paths);
}
