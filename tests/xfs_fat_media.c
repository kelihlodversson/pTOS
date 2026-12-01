/* A retained FAT file and a directory cursor belong to the old medium.
 * Replace the physical image while both are open, then reuse the drive. */
#include "emutos.h"
#include "ptos_xfs_bio.h"
#include "xfs_bio_disk.h"
#include "fs.h"
#include "mint_fat.h"
#include "gemerror.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "xfs/bio_host.h"

UWORD current_time, current_date;

int kprintf(const char *fmt, ...)
{
    int n;
    va_list ap;
    va_start(ap, fmt);
    n = vfprintf(stderr, fmt, ap);
    va_end(ap);
    return n;
}

static long file_index(fcookie *file)
{
    XATTR attr;
    CHECK(file->fs->getxattr(file, &attr) == E_OK);
    return attr.index;
}

static void check_indices(fcookie *root)
{
    FILESYS *fat = root->fs;
    fcookie tmp, replacing;
    long id, detail;
    FILEPTR fp = {0};

    CHECK(!fat->creat(root, "Été Σ 𐐀.txt", 0666, 0, &tmp));
    id = file_index(&tmp);
    CHECK(!fat->release(&tmp));
    CHECK(!fat->lookup(root, "été ς 𐐨.TXT", &tmp) && file_index(&tmp) == id);
    CHECK(!fat->release(&tmp));
    CHECK(!fat->remove(root, "ÉTÉ σ 𐐨.txt"));
    CHECK(!fat->creat(root, "Other prefix long.txt", 0666, 0, &tmp));
    id = file_index(&tmp);
    CHECK(!fat->release(&tmp));
    CHECK(!fat->rename(root, "OTHERP~1.TXT", root, "OTHER PREFIX LONG.TXT"));
    CHECK(!fat->rename(root, "other prefix long.txt", root, "OTHERP~1.TXT"));
    mint_fat_reclaim();
    CHECK(fat->lookup(root, "Other prefix long.txt", &tmp) == EFILNF);
    CHECK(!fat->lookup(root, "OTHERP~1.TXT", &tmp) && file_index(&tmp) == id);
    CHECK(!fat->release(&tmp));
    CHECK(!fat->remove(root, "OTHERP~1.TXT"));
    CHECK(!fat->creat(root, "CHILD.TXT", 0666, 0, &tmp));
    id = file_index(&tmp);
    fp.fc = tmp;
    fp.flags = 2;
    fp.dev = fat->getdev(&tmp, &detail);
    CHECK(fp.dev && !fp.dev->open(&fp) && fp.dev->write(&fp, "a", 1) == 1);
    CHECK(file_index(&tmp) == id && !fp.dev->close(&fp, 0));
    CHECK(!fat->rename(root, "CHILD.TXT", root, "Renamed child.txt"));
    CHECK(!fat->release(&tmp));
    mint_fat_reclaim();
    CHECK(!fat->lookup(root, "RENAME~1.TXT", &tmp) && file_index(&tmp) == id);
    {
        fcookie dir, alias;
        CHECK(!fat->mkdir(root, "DEST", 0777));
        CHECK(!fat->lookup(root, "DEST", &dir));
        CHECK(!fat->rename(root, "Renamed child.txt", &dir, "Different basename.txt"));
        CHECK(!fat->lookup(&dir, "RENAME~1.TXT", &alias) && file_index(&alias) == id);
        CHECK(!fat->release(&alias));
        CHECK(!fat->creat(root, "RENAME~1.TXT", 0666, 0, &alias));
        CHECK(!fat->release(&alias));
        CHECK(!fat->rename(&dir, "Different basename.txt", root, "Renamed child.txt"));
        CHECK(!fat->lookup(root, "RENAME~2.TXT", &alias) && file_index(&alias) == id);
        CHECK(!fat->release(&alias));
        CHECK(!fat->remove(root, "RENAME~1.TXT"));
        CHECK(!fat->release(&dir));
        CHECK(!fat->rmdir(root, "DEST"));
    }
    CHECK(!fat->remove(root, "Renamed child.txt"));
    CHECK(!fat->creat(root, "Renamed child.txt", 0666, 0, &replacing));
    CHECK(file_index(&tmp) == id && file_index(&replacing) != id);
    CHECK(!fat->release(&tmp) && !fat->release(&replacing));
    CHECK(!fat->remove(root, "Renamed child.txt"));
}

/* Fill the initial cluster, then fail allocations during an insertion that
 * crosses the chain end. A failed insertion must leave both the old entries
 * and the free-space count intact. */
static void check_directory_growth(fcookie *root)
{
    FILESYS *fat = root->fs;
    fcookie dir, file;
    int i, entries, nth;
    long before[4], after[4], rc;
    char name[16];
    const char *child = "New entry at cluster boundary.txt";

    CHECK(!fat->mkdir(root, "GROW", 0777));
    CHECK(!fat->lookup(root, "GROW", &dir));
    CHECK(!fat->dfree(&dir, before));
    entries = before[2] * before[3] / 32 - 2;
    for (i = 0; i < entries; i++) {
        sprintf(name, "E%05d", i);
        CHECK(!fat->creat(&dir, name, 0666, 0, &file));
        CHECK(!fat->release(&file));
    }
    CHECK(!fat->dfree(&dir, before));
    for (nth = 1; nth <= 200; nth++) {
        fail_nth_alloc = nth;
        rc = fat->creat(&dir, child, 0666, 0, &file);
        fail_nth_alloc = 0;
        if (!rc)
            break;
        CHECK(fat->lookup(&dir, child, &file) == EFILNF);
        CHECK(!fat->dfree(&dir, after) && before[0] == after[0]);
    }
    CHECK(nth <= 200 && !fat->release(&file));
    CHECK(!fat->dfree(&dir, after) && after[0] == before[0] - 1);
    CHECK(!fat->remove(&dir, child));
    for (i = 0; i < entries; i++) {
        sprintf(name, "E%05d", i);
        CHECK(!fat->remove(&dir, name));
    }
    CHECK(!fat->release(&dir));
    CHECK(!fat->rmdir(root, "GROW"));
}

int main(int argc, char **argv)
{
    FILESYS *fat = &fatfs_filesys;
    fcookie old, fresh, child;
    DIR cursor = {0};
    FILEPTR fp = {0};
    FILE *old_disk;
    XATTR attributes;
    char record[64], bytes[4];
    long detail;

    CHECK(argc == 3);
    old_disk = images[1] = fopen(argv[1], "r+b");
    CHECK(old_disk && !fseek(old_disk, 0, SEEK_END));
    sectors = ftell(old_disk) / 512;
    fatfs_init();
    CHECK(fat->root(3, &old) == E_OK);
    CHECK(fat->lookup(&old, "Old file.txt", &fp.fc) == E_OK);
    check_indices(&old);
    check_directory_growth(&old);
    fp.dev = fat->getdev(&fp.fc, &detail);
    fp.flags = 2;
    CHECK(fp.dev && !fp.dev->open(&fp));
    CHECK(fp.dev->read(&fp, bytes, 3) == 3 && !memcmp(bytes, "old", 3));
    cursor.fc = old;
    CHECK(!fat->opendir(&cursor, 0));
    CHECK(fat->readdir(&cursor, record, 5, &child) == ERANGE);
    CHECK(!fat->readdir(&cursor, record, sizeof(record), &child));
    CHECK(!strcmp(record + 4, "Old file.txt"));
    fat->release(&child);

    images[1] = fopen(argv[2], "r+b");
    CHECK(images[1] && !fseek(images[1], 0, SEEK_END));
    CHECK(sectors == (ULONG)ftell(images[1]) / 512);
    changed = 1;
    CHECK(fp.dev->write(&fp, "bad", 3) == E_CHNG);
    CHECK(!fat->root(3, &fresh));
    CHECK(fat->getxattr(&fp.fc, &attributes) == E_CHNG);
    CHECK(fat->rewinddir(&cursor) == E_CHNG);
    CHECK(fat->readdir(&cursor, record, sizeof(record), &child) == E_CHNG);
    CHECK(fat->remove(&old, "New file.txt") == E_CHNG);
    CHECK(!fat->lookup(&fresh, "New file.txt", &child));
    fat->release(&child);
    CHECK(fat->lookup(&fresh, "Old file.txt", &child) == EFILNF);
    CHECK(!fat->closedir(&cursor));
    CHECK(!fat->release(&old));
    CHECK(!fp.dev->close(&fp, 0));
    CHECK(!fat->release(&fp.fc));
    CHECK(!fat->release(&fresh));
    CHECK(!fat->unmount(3));
    CHECK(!allocations);
    fclose(old_disk);
    fclose(images[1]);
    puts("Retained FAT file, root and cursor reject replacement media until released: PASS");
    return 0;
}
