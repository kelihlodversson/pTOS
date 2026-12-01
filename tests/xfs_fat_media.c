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
    CHECK(!fat->remove(root, "Renamed child.txt"));
    CHECK(!fat->creat(root, "Renamed child.txt", 0666, 0, &replacing));
    CHECK(file_index(&tmp) == id && file_index(&replacing) != id);
    CHECK(!fat->release(&tmp) && !fat->release(&replacing));
    CHECK(!fat->remove(root, "Renamed child.txt"));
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
    fp.dev = fat->getdev(&fp.fc, &detail);
    fp.flags = 2;
    CHECK(fp.dev && !fp.dev->open(&fp));
    CHECK(fp.dev->read(&fp, bytes, 3) == 3 && !memcmp(bytes, "old", 3));
    cursor.fc = old;
    CHECK(!fat->opendir(&cursor, 0));
    CHECK(!fat->readdir(&cursor, record, sizeof(record), &child));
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
