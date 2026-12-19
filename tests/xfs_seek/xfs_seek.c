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
#if defined(TEST_WITH_VOLUMEFS)
#include "../../include/volumefs.h"
#endif
#if defined(TEST_WITH_RAMFS)
#include <sys/stat.h>
#include "../launch.h"
#include "../../include/directory.h"
#include "../../include/ram_xfs.h"
#include "ram_pages.h"
#endif

#define FIXTURE     "Q:\\XFSSEEK.BIN"
#define FIXTURE_N   512                 /* total fixture size in bytes */
#define DRIVE_Q     16

#define GEMDOS_ERANGE (-64L)      /* gemerror.h ERANGE */

void test_xfs_seek(void);

#if defined(TEST_WITH_RAMFS)
static void test_ram_permissions(void)
{
    static const char directory[] = "V:/ram/PERM";
    static const char path[] = "V:/ram/PERM/OWNER";
    static const char renamed[] = "V:/ram/PERM/RENAMED";
    static const char write_denied[] = "V:/ram/PERM/OTHER";
    static const char destination[] = "V:/ram/PDEST";
    struct stat attr;
    unsigned short shared_group = 1202;
    long fd, opened, oldmask;
    char byte;

    oldmask = Pumask(0);
    ptest_assert_msg(Dcreate(directory) == 0 && Fchown(directory, 0, shared_group) == 0 &&
                     Fchmod(directory, 02777) == 0, "create a shared setgid directory");
    ptest_assert_msg(Psetegid(1203) == 1203 && Pseteuid(1200) == 1200 && Pumask(027) == 0,
                     "select the creator and its creation mask");
    fd = Fcreate(path, 0);
    ptest_assert_msg(fd >= 0 && Fwrite(fd, 1, "A") == 1 && stat(path, &attr) == 0 &&
                     attr.st_uid == 1200 && attr.st_gid == shared_group && (attr.st_mode & 0777) == 0640,
                     "new file takes the effective owner, directory group and masked mode");
    ptest_assert_msg(Fchmod(path, 0640) == 0 && Fchown(path, 1201, -1) == -36L,
                     "owner may change mode and cannot transfer ownership");
    ptest_assert_msg(Pseteuid(0) == 0 && Psetgroups(1, &shared_group) == 1 &&
                     Psetegid(1204) == 1204 && Pseteuid(1201) == 1201,
                     "use a different owner with the matching supplementary group");
    opened = Fopen(path, 0);
    ptest_assert_msg(opened >= 0 && Fread(opened, 1, &byte) == 1 && byte == 'A',
                     "the supplementary group grants read access");
    if (opened >= 0) (void)Fclose(opened);
    ptest_assert_msg(Fopen(path, 1) == -36L && Fcreate(path, 0) == -36L &&
                     Fchmod(path, 0777) == -36L && Fchown(path, -1, 1204) == -36L,
                     "nonowner cannot write, truncate, chmod or chown through the read grant");
    ptest_assert_msg(test_launch(0, path, "") == -36L,
                     "read access alone does not grant executable access");
    if (fd >= 0) {
        ptest_assert_msg(Fwrite(fd, 1, "B") == 1, "an open description retains its access after an ID change");
        (void)Fclose(fd);
    }

    ptest_assert_msg(Pseteuid(0) == 0 && Fchmod(directory, 0700) == 0 &&
                     Dsetpath(directory) == 0 && Pseteuid(1201) == 1201,
                     "keep a CWD across an effective identity change");
    opened = Dopendir(directory, 0);
    ptest_assert_msg(Fopen(path, 0) == -36L && Fopen("V:OWNER", 0) == -36L &&
                     stat(path, &attr) < 0 && Fcreate(write_denied, 0) == -36L && opened == -36L,
                     "private directory denies absolute and cached-CWD paths, creation and enumeration");
    if (opened >= 0) (void)Dclosedir(opened);
    ptest_assert_msg(Pseteuid(0) == 0 && Dsetpath("V:/") == 0 && Fchmod(directory, 01777) == 0 &&
                     Fchmod(path, 0666) == 0 &&
                     Dcreate(destination) == 0 && Pseteuid(1201) == 1201,
                     "enable sticky directory protection and create a private destination");
    ptest_assert_msg(Fdelete(path) == -36L && Frename(0, path, renamed) == -36L,
                     "sticky directory protects another user's entry even when the file is writable");
    ptest_assert_msg(Pseteuid(0) == 0 && Fchmod(path, 0100) == 0 && Pseteuid(1200) == 1200 &&
                     Fopen(path, 0) == -36L && test_launch(0, path, "") == -66L,
                     "execute-only file reaches the loader without granting ordinary reads");
    ptest_assert_msg(Frename(0, path, "V:/ram/PDEST/OWNER") == -36L,
                     "an authorized source rename still requires access to the destination parent");
    ptest_assert_msg(Pseteuid(0) == 0 && Fchmod(directory, 01555) == 0 && Pseteuid(1200) == 1200 &&
                     Fdelete(path) == -36L, "the file owner still needs write access to the sticky parent");
    ptest_assert_msg(Pseteuid(0) == 0 && Fchmod(directory, 01777) == 0 && Pseteuid(1200) == 1200 &&
                     Fdelete(path) == 0, "the file owner can unlink an unwritable file in a writable sticky parent");
    ptest_assert_msg(Pseteuid(0) == 0 && Psetegid(0) == 0 && Psetgroups(0, 0) == 0 &&
                     Pumask(oldmask) == 027 && Ddelete(directory) == 0 &&
                     Ddelete(destination) == 0,
                     "restore credentials and remove the permission fixtures");
}
#endif

#if defined(TEST_WITH_VOLUMEFS)
static void test_volumefs(void)
{
    char label[32], record[80], path[80] = "V:\\", data;
    long fd, dir;
    BOOL found = FALSE;

    ptest_assert_msg(Drvmap() & (1L << VOLUMEFS_DRIVE),"V: is an ordinary GEMDOS drive");
    ptest_assert_msg(Dreadlabel("V:\\",label,sizeof(label)) == 0 && !strcmp(label,"Volumes") &&
                     Dwritelabel("V:\\","Other") == -36,"V: has a fixed Volumes label");
    ptest_assert_msg(Dcreate("V:\\ROOTFILE") == -36,"the V: directory only contains mounts");
    if (Dreadlabel("C:\\",label,sizeof(label)) != 0 || strcmp(label,"PTOS")) return;
    ptest_assert_msg(Dreadlabel("V:\\C",record,sizeof(record)) == 0 && !strcmp(record,label),
                     "a mounted volume on V: keeps its own label");
    strcat(path,label);
    strcat(path,"\\VOLTEST.DAT");
    fd = Fcreate(path,0);
    ptest_assert_msg(fd >= 0,"open the FAT drive by its volume name on V:");
    if (fd >= 0) {
        ptest_assert_msg(Fwrite((short)fd,1,"V") == 1 && Fclose((short)fd) == 0,
                         "the mounted volume accepts ordinary file writes");
        fd = Fopen("C:\\VOLTEST.DAT",0);
        ptest_assert_msg(fd >= 0 && Fread((short)fd,1,&data) == 1 && data == 'V',
                         "the mount and drive letter share the same file");
        if (fd >= 0) (void)Fclose((short)fd);
        ptest_assert_msg(Fdelete("V:\\C\\VOLTEST.DAT") == 0,"the fixed short name reaches the same volume");
    }
    dir = Dopendir("V:\\",0);
    ptest_assert_msg(dir >= 0,"enumerate V: through a directory handle");
    if (dir >= 0) {
        while (Dreaddir(sizeof(record),dir,record) == 0)
            if (!strcmp(record + 4,label)) found = TRUE;
        ptest_assert_msg(Dclosedir(dir) == 0 && found,"V: lists the actual volume label");
    }
    found = FALSE;
    dir = Dopendir("V:\\",1);
    ptest_assert_msg(dir >= 0,"open V: with GEMDOS short names");
    if (dir >= 0) {
        while (Dreaddir(sizeof(record),dir,record) == 0)
            if (!strcmp(record,label)) found = TRUE;
        ptest_assert_msg(Dclosedir(dir) == 0 && found,"short-name enumeration preserves the GEMDOS label");
    }
    ptest_assert_msg(Dsetpath("V:\\PTOS") == 0 &&
                     Dgetpath(record,VOLUMEFS_DRIVE + 1) == 0 && !strcmp(record,"\\PTOS") &&
                     Dsetpath("V:..") == 0 && Dgetpath(record,VOLUMEFS_DRIVE + 1) == 0 && !record[0],
                     "the parent of a mount is V: and short reads keep a compatible label");
#if defined(TEST_WITH_RAMFS)
    if (Dwritelabel("C:","RAM") == 0) {
        ptest_assert_msg(Dsetpath("V:\\RAM~C") == 0 &&
                         Dgetcwd(record,VOLUMEFS_DRIVE + 1,sizeof(record)) == 0 &&
                         !strcmp(record,"\\RAM~C"),"a disk label cannot shadow V:\\ram");
        ptest_assert_msg(Dwritelabel("C:",label) == 0 && Dsetpath("V:\\PTOS\\..") == 0,
                         "renaming a volume refreshes the volume directory");
    } else ptest_fail("set a test label that collides with ram");
#endif
}
#endif

#if defined(TEST_WITH_RAMFS)
static void test_ram_files(void)
{
    const char *dir = "V:\\ram\\RAMTEST";
    const char *file = "V:\\ram\\RAMTEST\\File with spaces.txt";
    const char *alias = "V:\\RAM\\ramtest\\file WITH spaces.TXT";
    const char *moved = "V:\\ram\\RAMTEST\\MOVED.DAT";
    long fd, peer, replacement;
    long length = 2;
    char data[8];
    GEMDOS_FS_INFORMATION info;
    _DISKINFO disk;

    ptest_assert_msg(Dcntl(GEMDOS_FS_INFO,"V:\\ram",&info) == 0 &&
                     info.type == GEMDOS_FS_RAMFS && !strcmp(info.type_name,"ramdisk"),
                     "Dcntl FS_INFO identifies the FreeMiNT RAM filesystem type");
    ptest_assert_msg(Dcntl(GEMDOS_FS_INFO,"V:\\ram",0) == -40,
                     "Dcntl validates the caller output before calling the provider");
    ptest_assert_msg(Dsetpath("V:\\ram") == 0 && Dfree(&disk,VOLUMEFS_DRIVE + 1) == 0 &&
                     disk.b_total > 0 && Dsetpath("V:\\") == 0,
                     "Dfree on V: follows the current mounted volume");
    ptest_assert_msg(Dcreate(dir) == 0,"create a directory on V:\\ram");
    fd = Fopen(file,0x0212);
    if (fd < 0) {
        ptest_fail("open a named RAM file using MiNT O_CREAT and deny-all");
        (void)Ddelete(dir);
        return;
    }
    ptest_assert_msg(Fopen(alias,0) == -36,"share modes are enforced across case-insensitive opens");
    ptest_assert_msg(Fopen(alias,0x0a02) == -85,"O_CREAT | O_EXCL rejects an existing name");
    ptest_assert_msg(Fwrite((short)fd,3,"ram") == 3 && Fseek(5,(short)fd,0) == 5 &&
                     Fwrite((short)fd,1,"!") == 1 && Fseek(0,(short)fd,0) == 0 &&
                     Fread((short)fd,6,data) == 6 && !memcmp(data,"ram\0\0!",6),
                     "seek and write past EOF zero-fills the gap");
    ptest_assert_msg(Fcntl((short)fd,(long)&length,GEMDOS_FTRUNCATE) == 0 &&
                     Fseek(0,(short)fd,1) == 6 && Fseek(0,(short)fd,2) == 2,
                     "FTRUNCATE changes length without moving the open cursor");
    ptest_assert_msg(Frename(0,file,moved) == 0 && Fopen(alias,0) == -33,
                     "rename keeps the open file and retires its old name");
    ptest_assert_msg(Fclose((short)fd) == 0,"close the exclusive open");
    fd = Fopen(moved,0x0009);
    replacement = Fopen(moved,0x0009);
    ptest_assert_msg(fd >= 0 && replacement >= 0,"open two independent append descriptions");
    if (fd >= 0 && replacement >= 0)
        ptest_assert_msg(Fwrite((short)fd,1,"m") == 1 && Fwrite((short)replacement,1,"!") == 1 &&
                         Fseek(0,(short)fd,1) == 3 && Fseek(0,(short)replacement,1) == 4,
                         "separate O_APPEND writes sample the current EOF");
    if (fd >= 0) (void)Fclose((short)fd);
    if (replacement >= 0) (void)Fclose((short)replacement);
    peer = Fopen(moved,0);
    ptest_assert_msg(peer >= 0,"open the renamed volatile file");
    if (peer >= 0) {
        ptest_assert_msg(Fdelete(moved) == 0 && Fopen(moved,0) == -33,
                         "unlink removes the name while the old handle remains open");
        replacement = Fcreate(moved,0);
        if (replacement >= 0) {
            ptest_assert_msg(Fwrite((short)replacement,1,"n") == 1 && Fclose((short)replacement) == 0,
                             "the same name can be created as a new RAM file");
        } else ptest_fail("recreate an unlinked RAM file");
        ptest_assert_msg(Fread((short)peer,sizeof(data),data) == 4 && !memcmp(data,"ram!",4) &&
                         Fclose((short)peer) == 0,"the old handle reads the old bytes after unlink and recreation");
    }
    ptest_assert_msg(Fdelete(moved) == 0 && Ddelete(dir) == 0,"release the RAM filesystem fixtures");
}
#endif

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

#if defined(TEST_WITH_VOLUMEFS)
    test_volumefs();
#endif
#if defined(TEST_WITH_RAMFS)
    test_ram_files();
    test_ram_permissions();
    test_ram_sparse();
#if defined(TEST_WITH_MMAP)
    test_ram_maps();
#endif
    test_ram_pressure();
#endif
    if (!(Drvmap() & (1L << DRIVE_Q)))
    {
#if defined(TEST_WITH_VOLUMEFS)
        ptest_pass();
#else
        conws("SKIP (no Q: drive)\r\n");
#endif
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
