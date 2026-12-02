/*
 * xfs_seek.c - regression test for issue #589
 *
 * Fseek() returned EIHNDL for every file on a pluggable file system
 * drive (the virtio-9p host directory, Q: on the virt boards):
 * xlseek() only looked for a FAT open file.  Fdatime() had the same
 * gap.
 *
 * This suite writes a file on Q:, then drives Fseek() through all
 * three seek modes and out of range, checking the bytes read at each
 * position, reads the file's date and time, and redirects standard
 * input to it with Fforce().  It is skipped where there is no Q: drive.
 *
 * Copyright (C) 2026 The pTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "test.h"
#include "gemdos_search.h"
#include <mint/mintbind.h>
#include <string.h>
#include <stdio.h>

#define FIXTURE     "Q:\\XFSSEEK.BIN"
#define FIXTURE_N   512                 /* total fixture size in bytes */
#define DRIVE_Q     16

#define GEMDOS_ERANGE (-64L)      /* gemerror.h ERANGE */

void test_xfs_seek(void);

static void test_directory_cache(const char *directory)
{
    static const char absolute[] = "Q:\\XFS9P\\CACHE.TXT";
    static const char relative[] = "Q:CACHE.TXT";
    char saved[128] = "Q:\\";
    long fd, rc;

    if (Dgetpath(saved + 2, DRIVE_Q + 1) != 0 || Dsetpath(directory) != 0) {
        ptest_fail("set the host current directory for the cache test");
        return;
    }
    if (!saved[2])
        saved[2] = '\\';
    fd = Fcreate(absolute, 0);
    ptest_assert_msg(fd >= 0, "create the host cache fixture");
    if (fd >= 0) {
        ptest_assert_msg(Fclose((short)fd) == 0, "close the host cache fixture");
        fd = Fopen(relative, 0);
        ptest_assert_msg(fd >= 0, "populate the current-directory listing cache");
        if (fd >= 0)
            ptest_assert_msg(Fclose((short)fd) == 0, "close the relative cache fixture");
        ptest_assert_msg(Fdelete(absolute) == 0, "delete the cached file through an absolute path");
        rc = Dcreate(relative);
        ptest_assert_msg(rc == 0, "a relative mkdir sees the absolute deletion");
        if (rc == 0)
            ptest_assert_msg(Ddelete(absolute) == 0, "remove the replacement directory");
    }
    ptest_assert_msg(Dsetpath(saved) == 0, "restore the host current directory");
}

static void test_directory(void)
{
    static const char dir[] = "Q:\\XFS9P";
    static const char first[] = "Q:\\XFS9P\\ALPHA.TXT";
    static const char second[] = "Q:\\XFS9P\\BETA.TXT";
    static const char pattern[] = "Q:\\XFS9P\\*.TXT";
    _DTA a, b, *saved = (_DTA *)Fgetdta();
    long fd;

    if (Dcreate(dir) != 0) {
        ptest_fail("create a directory on the host drive");
        return;
    }
    fd = Fcreate(first, 0);
    if (fd >= 0) {
        ptest_assert_msg(Fwrite((short)fd, 1, "x") == 1, "write the first host file");
        ptest_assert_msg(Fclose((short)fd) == 0, "close the first host file");
    } else {
        ptest_fail("create the first host file");
    }

    /* Fcreate targets the existing host spelling and truncates that file. */
    fd = Fcreate("Q:\\xfs9p\\alpha.txt", 0);
    ptest_assert_msg(fd >= 0, "recreate through a case-insensitive spelling");
    if (fd >= 0)
        ptest_assert_msg(Fseek(0, (short)fd, 2) == 0 && Fclose((short)fd) == 0,
                         "recreate truncates the original file");
    ptest_assert_msg(Frename(0, first, second) == 0, "rename the existing host file");
    fd = Fcreate(first, 0);
    ptest_assert_msg(fd >= 0 && Fclose((short)fd) == 0, "create the second directory entry");

    (void)Fsetdta(&a);
    if (gemdos_fsfirst(pattern, 0) == 0) {
        char first_name[14];

        strcpy(first_name, a.dta_name);
        (void)Fsetdta(&b);
        ptest_assert_msg(gemdos_fsfirst(pattern, 0) == 0 && !strcmp(first_name, b.dta_name),
                         "a separate search starts at the same entry");
        (void)Fsetdta(&a);
        if (gemdos_fsnext() == 0) {
            ptest_assert_msg(strcmp(first_name, a.dta_name) && gemdos_fsnext() == -49L,
                             "the first search reaches EOF");
            (void)Fsetdta(&b);
            ptest_assert_msg(gemdos_fsnext() == 0 && !strcmp(a.dta_name, b.dta_name) && gemdos_fsnext() == -49L,
                             "the other search still owns its cursor");
        } else {
            ptest_fail("the first search continues independently");
        }
    } else {
        ptest_fail("start a host-directory search");
    }
    (void)Fsetdta(saved);
    test_directory_cache(dir);
    ptest_assert_msg(Fdelete(first) == 0 && Fdelete(second) == 0 && Ddelete(dir) == 0,
                     "release the host directory and its files");
}

static void test_host_metadata(void)
{
    const char *path = "Q:/VFSROOT/INNER";
    char record[64], label[12] = "untouched";
    struct xattr attr, saved;
    long h, rc, status;
    int seen = 0;

    ptest_assert_msg(Dpathconf("Q:/VFSROOT/DIRLINK/MARKER", -1) == 9 &&
                     Dpathconf(path, 9) == 0 && Dpathconf(path, 99) == -32,
                     "pathconf resolves the final volume and rejects unknown selectors");
    ptest_assert_msg(Dreadlabel(path, label, 12) == -33 && !strcmp(label, "untouched") &&
                     Dwritelabel(path, "LABEL") == -36, "9p default label results");
    h = Dopendir(path, 0);
    if (h <= 0) {
        ptest_fail("open the native 9p metadata fixture");
        return;
    }
    while ((rc = Dxreaddir(sizeof(record), h, record, &attr, &status)) == 0) {
        if (!strcmp(record+4, "RELFILE")) {
            ptest_assert_msg(!status && (attr.st_mode & 0170000) == 0120000,
                             "Dxreaddir reports the symlink's own mode");
            seen |= 1;
        } else if (!strcmp(record+4, "STAMPS")) {
            ptest_assert_msg(!status && (attr.st_mode & 0170000) == 0100000 &&
                             attr.st_mtim.u.d.date == 0x2861 &&
                             attr.st_mtim.u.d.time == 1 &&
                             attr.st_atim.u.d.date == 0x285d &&
                             attr.st_atim.u.d.time == 0xbf7d && attr.st_ctime != 0,
                             "9p delivers independent access, modification and change timestamps");
            seen |= 2;
        }
    }
    if (rc != -49 || seen != 3)
        printf("9p Dxreaddir returned %ld, saw RELFILE=%d STAMPS=%d\n", rc, seen & 1, !!(seen & 2));
    ptest_assert_msg(rc == -49 && seen == 3, "find the symlink and all three timestamps");
    memset(&attr, 0x5a, sizeof(attr));
    memcpy(&saved, &attr, sizeof(attr));
    status = 987;
    ptest_assert_msg(Dxreaddir(sizeof(record), h, record, &attr, &status) == -49 &&
                     status == 987 && !memcmp(&saved, &attr, sizeof(attr)), "EOF preserves both outputs");
    Dclosedir(h);
    h = Dopendir("Q:/VFSROOT/COLLIDE", 1);
    ptest_assert_msg(h > 0 && Dreaddir(sizeof(record), h, record) == -36 &&
                     Fopen("Q:/VFSROOT/COLLIDE/LONG~ICF.TXT", 0) == -36,
                     "colliding aliases are refused during enumeration and lookup");
    if (h > 0) Dclosedir(h);
}

static void test_symlinks(void)
{
    char path[128], saved[130] = "Q:\\";
    char data;
    short drive = Dgetdrv();
    long fd;

    /* The QEMU runner supplies the host links since the guest has no
     * symlink creation syscall. Other configurations can use their own Q:. */
    fd = Fopen("Q:/VFSROOT\\INNER/MARKER", 0);
    if (fd < 0)
        return;
    Fclose((short)fd);
    test_host_metadata();
    if (Dgetpath(saved + 2, DRIVE_Q + 1) != 0) {
        ptest_fail("read the host alias CWD");
        return;
    }
    if (!saved[2])
        saved[2] = '\\';
    fd = Fopen("Q:/VFSROOT\\INNER/RELFILE", 0);
    ptest_assert_msg(fd >= 0 && Fread((short)fd, 1, &data) == 1 && data == 'x',
                     "relative symlink opens its target");
    if (fd >= 0)
        Fclose((short)fd);
    ptest_assert_msg(Dsetpath("Q:/VFSROOT\\DIRLINK/./..") == 0 &&
                     Dgetpath(path, DRIVE_Q + 1) == 0 && !strcmp(path, "\\VFSROOT") &&
                     Dgetdrv() == drive, "dot-dot follows the symlink target's parent");
    ptest_assert_msg(Dsetpath("Q:INNER/ABSLINK") == 0 &&
                     Dgetpath(path, DRIVE_Q + 1) == 0 && !strcmp(path, "\\VFSROOT\\INNER"),
                     "absolute links stay inside the alias root");
    ptest_assert_msg(Fopen("Q:LOOP", 0) == -80L, "link traversal has a cycle bound");
    ptest_assert_msg(Dsetpath(saved) == 0, "restore the host alias CWD");
    conws("native virtio-9p symlink traversal exercised\r\n");
}

/* A native trap round trip on the actual 9p transport. Both enumerations
 * own their cursor and the undersized read must leave the entry pending. */
static void test_directory_handles(void)
{
    static const char directory[] = "Q:\\API198";
    static const char path[] = "Q:\\API198\\Caf\303\251 long.txt";
    char record[64]={0}, alias[14]={0}, reopened[64];
    long normal, shortnames, number, status=17, fd;
    struct xattr attr;

    ptest_assert_msg(Dcreate(directory)==0, "create a private directory for enumeration");
    fd=Fcreate(path,0);
    ptest_assert_msg(fd>=0, "create a UTF-8 test file");
    if (fd>=0) Fclose((short)fd);
    normal=Dopendir(directory,0);
    shortnames=Dopendir(directory,1);
    ptest_assert_msg(normal>0 && shortnames>0 && normal!=shortnames, "independent open modes");
    ptest_assert_msg(Dopendir(directory,2)==-64 && Dpathconf(path,6)==0, "mode and case contract");
    if (normal>0) {
        ptest_assert_msg(Dreaddir(4,normal,record)==-64, "retain a name after ERANGE");
        ptest_assert_msg(Dxreaddir(sizeof(record)-1,normal,record+1,&attr,&status)==0 &&
                         status==0, "read the pending record and its attributes");
        memcpy(&number,record+1,4);
        ptest_assert_msg(number==attr.st_ino && !strcmp(record+5,"Caf\303\251 long.txt"),
                         "unaligned index and UTF-8 spelling");
        status=37;
        ptest_assert_msg(Dxreaddir(sizeof(record),normal,record,&attr,&status)==-49 &&
                         status==37, "EOF preserves the attribute status");
        ptest_assert_msg(Drewinddir(normal)==0 && Dreaddir(sizeof(record),normal,record)==0,
                         "rewind after EOF");
        ptest_assert_msg(Dclosedir(normal)==0 && Dclosedir(normal)==-37, "consume the handle once");
    }
    if (shortnames>0) {
        ptest_assert_msg(Dreaddir(sizeof(alias),shortnames,alias)==0, "read the presentation alias");
        strcpy(reopened,directory);
        strcat(reopened,"\\");
        strcat(reopened,alias);
        fd=Fopen(reopened,0);
        ptest_assert_msg(fd>=0, "reopen by enumerated alias");
        if (fd>=0) Fclose((short)fd);
        Dclosedir(shortnames);
    }
    /* The held entry may disappear on a mutable export. A replacement
     * at the original spelling must never supply its attributes. */
    normal = Dopendir(directory, 0);
    if (normal > 0) {
        const char moved[] = "Q:/API198/MOVED.TXT";
        ptest_assert_msg(Dreaddir(5, normal, record) == -64, "hold one entry across a rename");
        ptest_assert_msg(!Frename(0, path, moved), "move the pending host file");
        fd = Fcreate(path, 0);
        ptest_assert_msg(fd >= 0 && Fwrite((short)fd, 3, "new") == 3, "publish replacement bytes");
        if (fd >= 0) Fclose((short)fd);
        status = 37;
        ptest_assert_msg(!Dxreaddir(sizeof(record), normal, record, &attr, &status) &&
                         !strcmp(record+4, "Café long.txt") &&
                         (status < 0 || (!status && attr.st_size == 0)),
                         "deliver the original name and original metadata or its lookup error");
        Dclosedir(normal);
        ptest_assert_msg(!Fdelete(moved), "remove the moved entry");
    } else ptest_fail("open the cursor for the rename test");
    ptest_assert_msg(Fdelete(path)==0 && Ddelete(directory)==0, "remove the UTF-8 fixture");
}

void test_xfs_seek(void)
{
    char data[FIXTURE_N];
    char buf[FIXTURE_N];
    _DOSTIME dt;
    _DISKINFO disk;
    long rc;
    short fd, saved;
    int i, failures = ptest_failures();

    ptest_begin("xfs_seek (#589)");

    if (!(Drvmap() & (1L << DRIVE_Q)))
    {
        conws("SKIP (no Q: drive)\r\n");
        return;
    }

    test_directory_handles();
    ptest_assert_msg(Dfree(&disk, DRIVE_Q + 1) == 0 && disk.b_clsiz == 1 && disk.b_secsiz > 0,
                     "host Dfree reports its block geometry");

    for (i = 0; i < FIXTURE_N; i++)
        data[i] = (char)(i * 13 + 5);

    fd = (short)Fcreate(FIXTURE, 0);
    if (fd < 0)
    {
        ptest_fail("cannot create the file on Q: (is it writable?)");
        return;
    }

    rc = Fwrite(fd, FIXTURE_N, data);
    ptest_assert_msg(rc == FIXTURE_N, "Fwrite short");

    /* the position after writing, and the size, on the same handle */
    rc = Fseek(0L, fd, 1);              /* SEEK_CUR */
    ptest_assert_msg(rc == FIXTURE_N, "Fseek(0,SEEK_CUR) after Fwrite");
    rc = Fseek(0L, fd, 2);              /* SEEK_END */
    ptest_assert_msg(rc == FIXTURE_N, "Fseek(0,SEEK_END) after Fwrite");
    Fclose(fd);

    fd = (short)Fopen(FIXTURE, 0);
    if (fd < 0)
    {
        Fdelete(FIXTURE);
        ptest_fail("cannot reopen the file on Q:");
        return;
    }

    /* the size, then back to the start */
    rc = Fseek(0L, fd, 2);
    ptest_assert_msg(rc == FIXTURE_N, "Fseek(0,SEEK_END) is not the size");
    rc = Fseek(0L, fd, 0);              /* SEEK_SET */
    ptest_assert_msg(rc == 0, "Fseek(0,SEEK_SET) failed");
    rc = Fread(fd, FIXTURE_N, buf);
    ptest_assert_msg(rc == FIXTURE_N, "rewound read short");
    ptest_assert_msg(memcmp(buf, data, FIXTURE_N) == 0,
                     "rewound read returned wrong bytes");

    /* absolute, relative and from the end */
    rc = Fseek(17L, fd, 0);
    ptest_assert_msg(rc == 17, "Fseek(17,SEEK_SET) failed");
    rc = Fread(fd, 10, buf);
    ptest_assert_msg(rc == 10 && memcmp(buf, data + 17, 10) == 0,
                     "read after Fseek(17,SEEK_SET)");

    rc = Fseek(5L, fd, 1);
    ptest_assert_msg(rc == 32, "Fseek(5,SEEK_CUR) failed");
    rc = Fread(fd, 8, buf);
    ptest_assert_msg(rc == 8 && memcmp(buf, data + 32, 8) == 0,
                     "read after Fseek(5,SEEK_CUR)");

    rc = Fseek(-9L, fd, 2);
    ptest_assert_msg(rc == FIXTURE_N - 9, "Fseek(-9,SEEK_END) failed");
    rc = Fread(fd, 9, buf);
    ptest_assert_msg(rc == 9 && memcmp(buf, data + FIXTURE_N - 9, 9) == 0,
                     "read after Fseek(-9,SEEK_END)");

    /* out of range, as on a FAT drive; the position stays */
    rc = Fseek(1L, fd, 2);
    ptest_assert_msg(rc == GEMDOS_ERANGE, "Fseek past the end is not ERANGE");
    rc = Fseek(-1L, fd, 0);
    ptest_assert_msg(rc == GEMDOS_ERANGE, "Fseek before the start is not ERANGE");
    rc = Fseek(0L, fd, 1);
    ptest_assert_msg(rc == FIXTURE_N, "position moved by a failed Fseek");

    /* the date and time of an open file */
    dt.date = 0;
    rc = Fdatime(&dt, fd, 0);
    ptest_assert_msg(rc == 0, "Fdatime(get) failed");
    ptest_assert_msg(dt.date != 0, "Fdatime(get) gave no date");

    /* standard input redirected to it, and back to the console */
    saved = (short)Fdup(0);
    ptest_assert_msg(saved >= 0, "Fdup(0) failed");
    if (saved >= 0)
    {
        rc = Fforce(0, fd);
        ptest_assert_msg(rc == 0, "Fforce(0) to the file failed");
        if (rc == 0)
        {
            rc = Fseek(100L, 0, 0);
            ptest_assert_msg(rc == 100, "Fseek on the redirected handle");
            rc = Fread(0, 4, buf);
            ptest_assert_msg(rc == 4 && memcmp(buf, data + 100, 4) == 0,
                             "read from the redirected handle");
            Fclose(0);  /* gives back the reference Fforce() took */
        }
        Fforce(0, saved);
        Fclose(saved);
    }

    Fclose(fd);
    for (i = 0; i < 128; i++) {
        /* The old provider ignored high Fopen bits. Every iteration must
         * return its fid before the next open can acquire the slot. */
        rc = Fopen(FIXTURE, 0x100);
        if (rc < 0 || Fclose((short)rc)) {
            ptest_fail("host opens retain legacy mode masking and release each fid");
            break;
        }
    }
    Fdelete(FIXTURE);
    test_directory();
    test_symlinks();

    ptest_pass();
    if (ptest_failures() == failures)
        conws("native virtio-9p through XFS: PASS\r\n");
}
