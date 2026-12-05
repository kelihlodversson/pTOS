/*
 * fseek_rewind.c - regression test for issue #321
 *
 * On ARM, Fseek() was mis-dispatched by bdos/osif(): the function
 * table entry carries stdio_typ 0x81, which the redirection code
 * interprets as "the handle is pw[3]" -- correct for the m68k WORD
 * parameter layout, but on ARM's LONG-based pw[] the handle is
 * pw[2].  The lookup consequently read the seek mode (0) as the
 * handle, resolved it to the console, and swallowed the SEEK_SET
 * call with a 0 return, leaving the file position untouched.
 *
 * The failure surfaced when the GEM resource loader read a 36-byte
 * RSC header, then Fseek(0, fd, SEEK_SET) to rewind, then tried to
 * read the whole file: the payload landed 36 bytes short.
 *
 * This suite recreates that sequence and drives Fseek() through all
 * three seek modes, verifying the resulting reads return the exact
 * bytes for that position.  It must pass on both m68k and ARM.
 *
 * Copyright (C) 2026 The pTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "test.h"
#include "gemdos_search.h"
#include <mint/mintbind.h>
#include <stdio.h>
#include <string.h>

#define FIXTURE     "C:\\fseek_probe.bin"
#define FIXTURE_N   512                 /* total fixture size in bytes */
#define HEADER_N    36                  /* header read before rewinding */

void test_fseek_rewind(void);

#if defined(TEST_WITH_FAT_XFS) && defined(TEST_WITH_MULTITHREADING)
static void test_fat_share_modes(void)
{
    static const char path[] = "C:\\FSHARE.TMP";
    short mode = S_READWRITE | S_DENYREADWRITE | O_CREAT | FO_NOINHERIT | FO_CLOFORK;
    long exclusive, reader, second;
    char value = 'S';

    (void)Fdelete(path);
    exclusive = Fopen(path, mode);
    ptest_assert_msg(exclusive >= 0, "MiNT Fopen creates a file while taking an exclusive share");
    if (exclusive < 0) return;
    ptest_assert_msg(Fcntl((short)exclusive, 0, F_GETFD) == (FD_CLOEXEC | FD_CLOFORK),
                     "private sharing handle has both inheritance flags at open");
    reader = Fopen(path, S_READ);
    ptest_assert_msg(reader == -36L, "exclusive FAT share denies an independent reader");
    if (reader >= 0) Fclose((short)reader);
    ptest_assert_msg(Fwrite((short)exclusive, 1, &value) == 1 && Fclose((short)exclusive) == 0,
                     "exclusive share can write and close normally");
    reader = Fopen(path, S_READ | S_DENYWRITE);
    second = Fopen(path, S_READ | S_DENYWRITE);
    ptest_assert_msg(reader >= 0 && second >= 0, "MiNT deny-write accepts overlapping readers");
    exclusive = Fopen(path, mode);
    ptest_assert_msg(exclusive == -36L, "MiNT deny-write excludes a concurrent writer");
    if (exclusive >= 0) Fclose((short)exclusive);
    if (reader >= 0) Fclose((short)reader);
    if (second >= 0) Fclose((short)second);
    exclusive = Fopen(path, mode);
    value = 0;
    ptest_assert_msg(exclusive >= 0 && Fread((short)exclusive, 1, &value) == 1 && value == 'S',
                     "O_CREAT opens an existing file without truncation after sharing ends");
    if (exclusive >= 0) Fclose((short)exclusive);
    ptest_assert_msg(Fdelete(path) == 0, "remove FAT share-mode fixture");
}
#endif

static long save_fat_cwd(char *path)
{
    long rc;

    strcpy(path, "C:\\");
    rc = Dgetpath(path + 3, 3);
    if (!rc && path[3] == '\\')
        memmove(path + 2, path + 3, strlen(path + 3) + 1);
    return rc;
}

static void test_fat_directory_handle(const char *path)
{
    short mode;
    ptest_assert_msg(Dopendir(path, 2) == -64 && Dopendir(path, 3) == -64 &&
                     Dopendir(path, 0x4000) == -64, "reject unsupported directory modes");
    for (mode = 0; mode <= 1; mode++) {
        char record[48], *name = record + 1 + (mode ? 0 : 4);
        long handle = Dopendir(path, mode);
        struct xattr info;
        long rc, status = 17, index;
        int found = 0;

        ptest_assert_msg(handle > 0, "open a FAT directory");
        if (handle <= 0)
            continue;
        ptest_assert_msg(Dreaddir(1, handle, record) == -64, "retain a short FAT read");
        while ((rc = Dxreaddir(sizeof(record)-1, handle, record+1, &info, &status)) == 0) {
            if (strcmp(name, "DATA.TXT"))
                continue;
            memcpy(&index, record+1, sizeof(index));
            ptest_assert_msg(!status && info.st_size == 2 && (mode || index == info.st_ino),
                             "FAT directory identity and file size");
            found++;
        }
        ptest_assert_msg(found == 1 && rc == -49, "deliver one FAT file then EOF");
        ptest_assert_msg(Drewinddir(handle) == 0 && Dreaddir(sizeof(record), handle, record) == 0,
                         "rewind an exhausted FAT directory");
        ptest_assert_msg(Dclosedir(handle) == 0 && Dclosedir(handle) == -37,
                         "consume the FAT handle once");
    }
}

/* All names live inside the suite's Fseek directory on drive C. */
#ifdef TEST_WITH_FAT_XFS
static void test_longest_fat_name(void)
{
    static char path[2 + 3*256 + 1], record[4 + 3*255 + 1];
    unsigned i;
    long h, fd, rc;
    int seen = 0;

    strcpy(path, "C:");
    for (i = 0; i < 255; i++)
        memcpy(path + 2 + i*3, "猫", 3);
    path[2+3*255] = 0;
    ptest_assert_msg(Dpathconf("C:", 3) == 765, "VFAT reports its UTF-8 byte limit");
    fd = Fcreate(path, 0);
    ptest_assert_msg(fd >= 0, "create a 255-code-unit, 765-byte FAT component");
    if (fd < 0) return;
    Fclose((short)fd);
    h = Dopendir("C:", 0);
    ptest_assert_msg(h > 0, "enumerate the longest FAT spelling");
    if (h > 0) {
        while (!(rc = Dreaddir(sizeof(record), h, record)))
            if (!strcmp(record+4, path+2)) seen++;
        ptest_assert_msg(rc == -49 && seen == 1, "read the complete maximum-length record once");
        Dclosedir(h);
    }
    strcpy(path + 2 + 3*255, "猫");
    fd = Fcreate(path, 0);
    ptest_assert_msg(fd == -64, "reject a component over the limit");
    if (fd >= 0) Fclose((short)fd);
    path[2+3*255] = 0;
    ptest_assert_msg(!Fdelete(path), "remove the maximum-length spelling");
}

static void test_fat_name_bytes(void)
{
    static const char *const names[] = {"Café.txt", "猫.txt", "Orbit 🪐.txt", "PLAIN.TXT"};
    char buf[64], path[68];
    unsigned i, mask;
    int mode;
    long h[2], rc, fd, status, index;
    struct xattr xa;

    for (i = 0; i < 4; i++) {
        strcpy(path, "C:");
        strcat(path, names[i]);
        fd = Fcreate(path, 0);
        ptest_assert_msg(fd >= 0 && Fwrite((short)fd, 1, &"0123"[i]) == 1,
                         "create individually identifiable FAT entries");
        if (fd >= 0) Fclose((short)fd);
    }
    h[0] = Dopendir("C:", 0);
    h[1] = Dopendir("C:", 1);
    ptest_assert_msg(h[0] > 0 && h[1] > 0 && h[0] != h[1], "open both name modes");
    for (mode = 0; mode <= 1; mode++) {
        char *name = buf + 1 + (mode ? 0 : 4);
        int pass;
        if (h[mode] <= 0) continue;
        for (pass = 0; pass <= 1; pass++) {
            mask = 0;
            while ((rc = pass ? Dxreaddir(sizeof(buf)-1, h[mode], buf+1, &xa, &status)
                              : Dreaddir(sizeof(buf)-1, h[mode], buf+1)) == 0) {
                char byte;
                if (name[0] == '.' || !strcmp(name, "DATA.TXT")) continue;
                strcpy(path, "C:");
                strcat(path, name);
                fd = Fopen(path, 0);
                if (fd < 0 || Fread((short)fd, 1, &byte) != 1 || byte < '0' || byte > '3') {
                    ptest_fail("reopen the exact returned directory spelling");
                } else {
                    i = byte - '0';
                    ptest_assert_msg(!(mask & (1U << i)) &&
                                     (mode ? strlen(name) <= 12 : !strcmp(name, names[i])),
                                     "raw record spelling and independent cursor");
                    mask |= 1U << i;
                    if (pass) {
                        memcpy(&index, buf+1, sizeof(index));
                        ptest_assert_msg(!status && xa.st_size == 1 && (mode || index == xa.st_ino),
                                         "extended attributes identify this same entry");
                    }
                }
                if (fd >= 0) Fclose((short)fd);
            }
            ptest_assert_msg(rc == -49 && mask == 15 && !Drewinddir(h[mode]),
                             "enumerate all four files and rewind at EOF");
        }
        Dclosedir(h[mode]);
    }
    ptest_assert_msg(!Frename(0, "C:Caf\202.txt", "C:Renamed 猫") &&
                     !Fdelete("C:Renamed 猫"), "decode each rename argument separately");
    for (i = 1; i < 4; i++) {
        strcpy(path, "C:");
        strcat(path, names[i]);
        ptest_assert_msg(!Fdelete(path), "delete by the valid UTF-8 argument");
    }

    /* c3 82 means Â in UTF-8, and bet followed by é in Atari ST. */
    ptest_assert_msg(!Dcreate("C:בé"), "create the Atari interpretation of the ambiguous parent");
    fd = Fcreate("C:בé/FILE.TXT", 0);
    ptest_assert_msg(fd >= 0, "populate only the alternate spelling");
    if (fd >= 0) Fclose((short)fd);
    fd = Fopen("C:Â/FILE.TXT", 0);
    ptest_assert_msg(fd < 0, "valid UTF-8 never retries lookup using the Atari interpretation");
    if (fd >= 0) Fclose((short)fd);
    ptest_assert_msg(!Dcreate("C:Â") && !Ddelete("C:Â") && !Fdelete("C:בé/FILE.TXT"),
                     "create and remove the UTF-8 parent independently");
    fd = Fcreate("C:Â/Caf\202", 0);
    ptest_assert_msg(fd >= 0, "one invalid leaf byte selects Atari for the whole path");
    if (fd >= 0) Fclose((short)fd);
    ptest_assert_msg(!Fdelete("C:בé/Café") && !Ddelete("C:בé"), "reopen the decoded components");
}
#endif

static void test_fat_volume_label(void)
{
    char saved[12], label[12];
    long rc = Dreadlabel("C:DATA.TXT", saved, sizeof(saved));

    if (rc == -33) {
        ptest_assert_msg(!saved[0], "absent FAT label returns an empty result");
        return;
    }
    ptest_assert_msg(!rc, "read the root volume label through a regular file");
    if (rc || strcmp(saved, "PTOS")) return;
    ptest_assert_msg(!Dwritelabel("C:DATA.TXT", "disk name12"), "replace the test disk label");
    memset(label, '!', sizeof(label));
    ptest_assert_msg(Dreadlabel("C:", label, 0) == -64 && label[0] == '!' &&
                     Dreadlabel("C:", label, 11) == -64 && label[11] == '!' &&
                     !memcmp(label, "DISK NAME12", 11), "volume label byte capacities");
    ptest_assert_msg(!Dreadlabel("C:DATA.TXT", label, 12) && !strcmp(label, "DISK NAME12"),
                     "read the complete updated volume label through a file");
    ptest_assert_msg(!Dwritelabel("C:", saved), "restore the original test disk label");
}

/* The disk builder creates a real VFAT chain for the fixture. Enumerate
 * its on-disk SFN rather than assuming a particular host alias algorithm. */
static void test_fat_short_mutations(void)
{
    static const char directory[] = "C:\\TESTS\\VFAT\\";
    char alias[sizeof(directory) + 13], byte;
    char record[13];
    long handle, fd, rc;

    rc = Dpathconf(directory, 5); /* DP_TRUNC */
    ptest_assert_msg(rc >= 0 && rc <= 2, "query the FAT naming profile");
    if (rc != 2) /* DP_DOSTRUNC */
        return;
    handle = Dopendir(directory, 1);
    ptest_assert_msg(handle > 0, "open the VFAT fixture by its short path");
    if (handle <= 0)
        return;
    do {
        rc = Dreaddir(sizeof(record), handle, record);
    } while (rc == 0 && record[0] == '.');
    Dclosedir(handle);
    ptest_assert_msg(rc == 0, "enumerate the fixture's short alias");
    if (rc < 0)
        return;
    strcpy(alias, directory);
    strcat(alias, record);
    ptest_assert_msg(Frename(0, alias, "C:\\TESTS\\VFAT\\NEW.TXT") == -36,
                     "refuse to detach an SFN from its VFAT name during rename");
    fd = Fcreate(alias, 0);
    if (fd >= 0)
        Fclose((short)fd);
    ptest_assert_msg(fd == -36 && Fdelete(alias) == -36,
                     "preserve a VFAT chain during short-name replace and delete");
    fd = Fopen(alias, 0);
    ptest_assert_msg(fd >= 0 && Fread((short)fd, 1, &byte) == 1 && byte == 'o',
                     "the original file still opens through its on-disk alias");
    if (fd >= 0)
        Fclose((short)fd);
}

static void test_fat_directory_and_ofd(void)
{
    static const char directory[] = "C:\\FATXFS";
    static const char file[] = "C:DATA.TXT";
    char saved[3 + 128];
    char byte;
    _DISKINFO disk;
    _DOSTIME stamp, readback;
    _DTA entry, *original = (_DTA *)Fgetdta();
    long fd, alias, standard, bound;

    if (save_fat_cwd(saved) || Dcreate(directory)) {
        ptest_fail("prepare the FAT directory and record its parent CWD");
        return;
    }
    if (Dsetpath(directory)) {
        ptest_fail("enter the newly created FAT directory");
        Ddelete(directory);
        return;
    }

    ptest_assert_msg(Dfree(&disk, 3) == 0 && disk.b_secsiz && disk.b_clsiz,
                     "FAT reports its native geometry");
    fd = Fcreate(file, 0x20); /* FA_ARCHIVE */
    ptest_assert_msg(fd >= 0, "create through the held FAT current directory");
    if (fd >= 0) {
        stamp.date = 0x5821;
        stamp.time = 0x2100;
        ptest_assert_msg(Fwrite((short)fd, 2, "ab") == 2 && Fseek(0, (short)fd, 0) == 0 &&
                         Fdatime(&stamp, (short)fd, 1) == 0,
                         "write and set the native FAT OFD timestamp");
#ifdef TEST_WITH_GEMDOS_SYNC
        ptest_assert_msg(Fsync((short)fd) == 0 && Sync() == 0 && Fsync(-1) == 0 &&
                         Fseek(0, (short)fd, 1) == 0,
                         "global Sync and Fsync preserve the open file and offset");
#endif
        standard = Fdup(0);
        bound = standard >= 0 ? Fforce(0, (short)fd) : -1;
        ptest_assert_msg(bound == 0, "bind the native FAT handle as standard input");
        alias = bound == 0 ? Fdup(0) : -1;
        ptest_assert_msg(alias >= 0, "duplicate the native FAT standard handle");
        if (alias >= 0)
            ptest_assert_msg(Fread((short)fd, 1, &byte) == 1 && byte == 'a',
                             "read the first byte through the original FAT handle");
        ptest_assert_msg(Fclose((short)fd) == 0, "release the original FAT handle");
        if (alias >= 0) {
            ptest_assert_msg(Fread((short)alias, 1, &byte) == 1 && byte == 'b' &&
                             Fdatime(&readback, (short)alias, 0) == 0 &&
                             readback.date == stamp.date && readback.time == stamp.time,
                             "the alias survives close with the same cursor and timestamp");
            ptest_assert_msg(Fclose((short)alias) == 0, "release the final FAT handle");
        }
        if (bound == 0) {
            Fclose(0);
            Fforce(0, (short)standard);
        }
        if (standard >= 0)
            Fclose((short)standard);

        (void)Fsetdta(&entry);
        ptest_assert_msg(Fattrib(file, 0, 0) == 0x20 && gemdos_fsfirst("C:*.TXT", 0) == 0 &&
                         entry.dta_size == 2 && !strcmp(entry.dta_name, "DATA.TXT") &&
                         gemdos_fsnext() == -49L, "FAT attributes and directory entries stay visible");
        test_fat_directory_handle(directory);
        test_fat_volume_label();
#ifdef TEST_WITH_FAT_XFS
        test_fat_name_bytes();
        test_longest_fat_name();
#endif
        (void)Fsetdta(original);
        ptest_assert_msg(Fdelete(file) == 0, "remove the FAT directory fixture");
    }
    ptest_assert_msg(Dsetpath(saved) == 0 && Ddelete(directory) == 0,
                     "release the FAT CWD hold and remove its directory");
}

static void test_fat_from_nonroot_cwd(void)
{
    static const char parent[] = "C:\\FATPAR";
    char original[3 + 128], current[3 + 128];

    if (save_fat_cwd(original) || Dcreate(parent)) {
        ptest_fail("prepare a non-root FAT CWD");
        return;
    }
    if (Dsetpath(parent)) {
        ptest_fail("enter the non-root FAT CWD");
    } else {
        test_fat_directory_and_ofd();
        ptest_assert_msg(save_fat_cwd(current) == 0 && !strcmp(current, parent),
                         "restore the non-root FAT CWD");
    }
    ptest_assert_msg(Dsetpath(original) == 0 && Ddelete(parent) == 0,
                     "restore the caller's CWD and remove the parent fixture");
}

void test_fseek_rewind(void)
{
    char data[FIXTURE_N];
    char buf[FIXTURE_N];
    long rc;
    short fd;
    int i;
#ifdef TEST_WITH_FAT_XFS
    int failures = ptest_failures();
#endif

    ptest_begin("fseek_rewind (#321)");

    /* deterministic content so bytes can be checked at each position */
    for (i = 0; i < FIXTURE_N; i++)
        data[i] = (char)(i * 7 + 3);

    fd = (short)Fcreate(FIXTURE, 0);    /* mode 0: read/write */
    ptest_assert_msg(fd >= 0, "Fcreate failed (is C: writable?)");
    if (fd < 0)
    {
        ptest_fail("cannot create fixture file");
        return;
    }

    rc = Fwrite(fd, FIXTURE_N, data);
    ptest_assert_msg(rc == FIXTURE_N, "Fwrite short");
    Fclose(fd);

    fd = (short)Fopen(FIXTURE, 0);      /* mode 0: read only */
    ptest_assert_msg(fd >= 0, "Fopen failed");
    if (fd < 0)
    {
        Fdelete(FIXTURE);
        ptest_fail("cannot reopen fixture file");
        return;
    }

    /* 1. header read, then SEEK_SET rewind -- the RSC loading sequence */
    rc = Fread(fd, HEADER_N, buf);
    ptest_assert_msg(rc == HEADER_N, "header read short");

    rc = Fseek(0L, fd, 0);              /* SEEK_SET */
    ptest_assert_msg(rc == 0, "Fseek(0,SEEK_SET) failed");

    rc = Fread(fd, FIXTURE_N, buf);
    ptest_assert_msg(rc == FIXTURE_N, "rewound read short");
    ptest_assert_msg(memcmp(buf, data, FIXTURE_N) == 0,
                     "rewound read returned wrong bytes");

    /* 2. absolute seek into the middle */
    rc = Fseek(17L, fd, 0);             /* SEEK_SET */
    ptest_assert_msg(rc == 17, "Fseek(17,SEEK_SET) failed");
    rc = Fread(fd, 10, buf);
    ptest_assert_msg(rc == 10, "mid read short");
    ptest_assert_msg(memcmp(buf, data + 17, 10) == 0, "mid read mismatch");

    /* 3. relative seek from the current position (now 27) */
    rc = Fseek(5L, fd, 1);              /* SEEK_CUR */
    ptest_assert_msg(rc == 32, "Fseek(5,SEEK_CUR) failed");
    rc = Fread(fd, 8, buf);
    ptest_assert_msg(rc == 8, "relative read short");
    ptest_assert_msg(memcmp(buf, data + 32, 8) == 0,
                     "relative read mismatch");

    /* 4. seek relative to end of file */
    rc = Fseek(-9L, fd, 2);             /* SEEK_END */
    ptest_assert_msg(rc == FIXTURE_N - 9, "Fseek(-9,SEEK_END) failed");
    rc = Fread(fd, 9, buf);
    ptest_assert_msg(rc == 9, "end read short");
    ptest_assert_msg(memcmp(buf, data + FIXTURE_N - 9, 9) == 0,
                     "end read mismatch");

    Fclose(fd);
    Fdelete(FIXTURE);

    test_fat_from_nonroot_cwd();
    test_fat_short_mutations();
#if defined(TEST_WITH_FAT_XFS) && defined(TEST_WITH_MULTITHREADING)
    test_fat_share_modes();
#endif
    ptest_pass();
#ifdef TEST_WITH_FAT_XFS
    if (ptest_failures() == failures)
        conws("native FAT through XFS directory and OFD: PASS\r\n");
#endif
}
