/* A retained FAT file and a directory cursor belong to the old medium.
 * Replace the physical image while both are open, then reuse the drive. */
#include "emutos.h"
#include "ptos_xfs_bio.h"
#include "xfs_bio_disk.h"
#include "xfs_namespace.h"
#include "fs.h"
#include "mint_fat.h"
#include "gemerror.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <sys/wait.h>
#include "xfs/bio_host.h"

UWORD current_time, current_date;
static unsigned media_retirements;

void xfs_invalidate_fat_drive(WORD drive)
{
    CHECK(drive == 3);
    media_retirements++;
}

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
        CHECK(fat->rmdir(root, "RENAME~1.TXT") == EPTHNF);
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

static void check_mkdir_rollback(fcookie *root)
{
    FILESYS *fat = root->fs;
    fcookie dir;
    long before[4], after[4], rc;
    int nth;

    CHECK(!fat->dfree(root, before));
    for (nth = 1; nth <= 200; nth++) {
        fail_nth_alloc = nth;
        rc = fat->mkdir(root, "Directory rollback", 0777);
        fail_nth_alloc = 0;
        if (!rc)
            break;
        CHECK(fat->lookup(root, "Directory rollback", &dir) == EFILNF);
        CHECK(!fat->dfree(root, after) && before[0] == after[0]);
    }
    CHECK(nth <= 200 && !fat->rmdir(root, "Directory rollback"));
    CHECK(!fat->dfree(root, after) && before[0] == after[0]);
}

/* A fixed root cannot extend. A FAT32 root must grow and leave the
 * last entry reachable on disk. Keep a nonempty directory in the source
 * while testing the move, including the on-disk parent link. */
static void check_root_capacity(fcookie *root, int bits)
{
    FILESYS *fat = root->fs;
    fcookie src, dir, file;
    int i, filled, limit;
    char name[16];
    long rc, before[4], after[4];
    char moved[] = "Moved directory with children";

    CHECK(!fat->mkdir(root, "SRC", 0777) && !fat->lookup(root, "SRC", &src));
    CHECK(!fat->mkdir(&src, "CHILD", 0777) && !fat->lookup(&src, "CHILD", &dir));
    CHECK(!fat->creat(&dir, "KEEP.TXT", 0666, 0, &file));
    CHECK(!fat->release(&file) && !fat->release(&dir));
    CHECK(!fat->dfree(root, before));
    /* Fixed test volumes have 64 root slots. On FAT32 cross two clusters. */
    limit = bits == 32 ? 2 * before[2] * before[3] / 32 : 64;
    for (filled = 0; filled < limit; filled++) {
        sprintf(name, "F%05d", filled);
        rc = fat->creat(root, name, 0666, 0, &file);
        if (rc) {
            CHECK(bits != 32 && rc == ENMFIL);
            break;
        }
        CHECK(!fat->release(&file));
    }
    CHECK(!fat->dfree(root, after));
    if (bits == 32) {
        CHECK(filled == limit && after[0] <= before[0] - 2);
    } else {
        CHECK(filled > 0 && filled < limit && before[0] == after[0]);
        CHECK(fat->rename(&src, "CHILD", root, moved) == ENMFIL);
        CHECK(fat->lookup(root, moved, &file) == EFILNF);
        CHECK(!fat->lookup(&src, "CHILD", &dir));
        CHECK(!fat->lookup(&dir, "KEEP.TXT", &file));
        CHECK(!fat->release(&file) && !fat->release(&dir));
        CHECK(!fat->dfree(root, after) && before[0] == after[0]);
    }
    if (bits == 32) {
        /* Leave a named witness beyond the original root cluster for mtools. */
        CHECK(!fat->creat(root, "ENDROOT.TXT", 0666, 0, &file));
        CHECK(!fat->release(&file));
    }
    for (i = 0; i < filled; i++) {
        sprintf(name, "F%05d", i);
        CHECK(!fat->remove(root, name));
    }
    CHECK(!fat->rename(&src, "CHILD", root, moved));
    CHECK(fat->lookup(&src, "CHILD", &dir) == EFILNF);
    CHECK(!fat->lookup(root, moved, &dir));
    CHECK(!fat->lookup(&dir, "KEEP.TXT", &file) && !fat->release(&file));
    CHECK(!fat->release(&dir));
    CHECK(!fat->rename(root, moved, &src, "CHILD"));
    CHECK(!fat->lookup(&src, "CHILD", &dir));
    CHECK(!fat->remove(&dir, "KEEP.TXT") && !fat->release(&dir));
    CHECK(!fat->rmdir(&src, "CHILD") && !fat->release(&src));
    CHECK(!fat->rmdir(root, "SRC"));
}

/* mtools supplied the SFNs and the good names. The image builder
 * damaged a different field in each preceding LFN chain. */
static void check_slot_recovery(fcookie *root)
{
    static const char *const names[] = {
        "ORDINA~1.TXT", "CHECKS~1.TXT", "PADDIN~1.TXT", "SURROG~1.TXT",
        "123456789.txt", "Following good name.txt"
    };
    FILESYS *fat = root->fs;
    DIR cursor = {0};
    fcookie file, lookup;
    char record[80];
    unsigned i;

    cursor.fc = *root;
    CHECK(!fat->opendir(&cursor, 0));
    for (i = 0; i < sizeof(names)/sizeof(names[0]); i++) {
        CHECK(!fat->readdir(&cursor, record, sizeof(record), &file));
        CHECK(!strcmp(record + 4, names[i]));
        CHECK(!fat->lookup(root, names[i], &lookup));
        CHECK(file_index(&file) == file_index(&lookup));
        CHECK(!fat->release(&file) && !fat->release(&lookup));
    }
    CHECK(fat->readdir(&cursor, record, sizeof(record), &file) == ENMFIL);
    CHECK(!fat->closedir(&cursor));
}

static unsigned fat_start, clean_byte, clean_mask;

static int reject_clean_bit(ULONG block, const unsigned char *data)
{
    return block == fat_start && (data[clean_byte] & clean_mask);
}

/* An independent FAT reader sees the flushed directory entry and bytes
 * before the writer closes its handle. */
static void check_sync(fcookie *root, const char *disk, const char *copy, int bits)
{
    FILESYS *fat = root->fs;
    FILEPTR fp = {0};
    static const char payload[] = "sync while open";
    long detail;
    pid_t reader;
    int status;

    CHECK(ptos_bio.config(root->dev, BIO_WB, 1) == E_OK);
    CHECK(!fat->creat(root, "OPEN.TXT", 0666, 0, &fp.fc));
    fp.flags = 2;
    fp.dev = fat->getdev(&fp.fc, &detail);
    CHECK(fp.dev && !fp.dev->open(&fp));
    CHECK(fp.dev->write(&fp, payload, sizeof(payload)-1) == sizeof(payload)-1);
    fail_write = 1;
    CHECK(fat->sync() == EWRITF);
    fail_write = 0;
    CHECK(fat->sync() == E_OK && fp.pos == sizeof(payload)-1);
    if (bits != 12) {
        unsigned char boot[512];
        CHECK(!fseek(images[1], 0, SEEK_SET) && fread(boot, 1, sizeof(boot), images[1]) == sizeof(boot));
        fat_start = boot[14] | ((unsigned)boot[15] << 8);
        if (bits == 32 && (boot[40] & 0x80)) {
            ULONG table_size = boot[36] | ((ULONG)boot[37] << 8) |
                               ((ULONG)boot[38] << 16) | ((ULONG)boot[39] << 24);
            fat_start += (boot[40] & 15) * table_size;
        }
        clean_byte = bits == 32 ? 7 : 3;
        clean_mask = bits == 32 ? 0x08 : 0x80;
        CHECK(fp.dev->write(&fp, "!", 1) == 1);
        reject_write = reject_clean_bit;
        CHECK(fat->sync() == EWRITF);
        reject_write = NULL;
        /* A pending clean bit must be cleared on disk before more data
         * can be admitted, even if the caller did not retry the sync. */
        fail_write = 1;
        CHECK(fp.dev->write(&fp, "?", 1) == EWRITF && fp.pos == sizeof(payload));
        fail_write = 0;
        CHECK(fat->sync() == E_OK);
    }
    CHECK(!fflush(images[1]));
    reader = fork();
    CHECK(reader >= 0);
    if (!reader) {
        execlp("mcopy", "mcopy", "-o", "-i", disk, "::OPEN.TXT", copy, (char *)NULL);
        _exit(127);
    }
    CHECK(waitpid(reader, &status, 0) == reader && WIFEXITED(status) && !WEXITSTATUS(status));
    CHECK(!fp.dev->close(&fp, 0) && !fat->release(&fp.fc));
    CHECK(!fat->remove(root, "OPEN.TXT"));
    CHECK(!ptos_bio.config(root->dev, BIO_WB, 0));
}

int main(int argc, char **argv)
{
    FILESYS *fat = &fatfs_filesys;
    fcookie old, fresh, child;
    DIR cursor = {0};
    FILEPTR fp = {0};
    FILE *old_disk;
    XATTR attributes;
    char record[64], bytes[4], label[12];
    long detail;

    CHECK(argc == 2 || argc == 5);
    old_disk = images[1] = fopen(argv[1], "r+b");
    CHECK(old_disk && !fseek(old_disk, 0, SEEK_END));
    sectors = ftell(old_disk) / 512;
    fatfs_init();
    CHECK(fat->root(3, &old) == E_OK);
    if (argc == 2) {
        check_slot_recovery(&old);
        CHECK(!fat->release(&old) && !fat->unmount(3) && !allocations);
        fclose(old_disk);
        puts("Malformed VFAT chains fall back to their own short entries: PASS");
        return 0;
    }
    CHECK(fat->lookup(&old, "Old file.txt", &fp.fc) == E_OK);
    {
        long counts[4] = {0};
        fail_read = 1;
        CHECK(fat->dfree(&old, counts) == EREADF && !counts[0]);
        fail_read = 0;
        CHECK(fat->dfree(&old, counts) == E_OK && counts[0] == counts[1] - (atoi(argv[4]) == 32 ? 2 : 1));
    }
    check_sync(&old, argv[1], argv[3], atoi(argv[4]));
    check_indices(&old);
    check_directory_growth(&old);
    check_mkdir_rollback(&old);
    check_root_capacity(&old, atoi(argv[4]));
    CHECK(!fat->sync());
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
    CHECK(media_retirements == 1);
    CHECK(fat->getxattr(&fp.fc, &attributes) == E_CHNG);
    CHECK(fat->rewinddir(&cursor) == E_CHNG);
    CHECK(fat->readdir(&cursor, record, sizeof(record), &child) == E_CHNG);
    CHECK(fat->remove(&old, "New file.txt") == E_CHNG);
    CHECK(!fat->lookup(&fresh, "New file.txt", &child));
    memset(label, '!', sizeof(label));
    CHECK(fat->readlabel(&child, label, 0) == ERANGE && label[0] == '!');
    CHECK(fat->readlabel(&child, label, sizeof(label)) == EFILNF && !label[0]);
    CHECK(!fat->writelabel(&child, "first label"));
    CHECK(!fat->readlabel(&fresh, label, sizeof(label)) && !strcmp(label, "FIRST LABEL"));
    CHECK(!ptos_bio.config(3, BIO_WP, 1));
    CHECK(fat->writelabel(&child, "denied") == EWRPRO);
    CHECK(!ptos_bio.config(3, BIO_WP, 0));
    CHECK(!fat->writelabel(&child, "disk name12") && !fat->sync());
    fat->release(&child);
    CHECK(fat->lookup(&fresh, "Old file.txt", &child) == EFILNF);
    CHECK(!fat->closedir(&cursor));
    CHECK(!fat->release(&old));
    CHECK(!fp.dev->close(&fp, 0));
    CHECK(!fat->release(&fp.fc));
    CHECK(!fat->release(&fresh));
    CHECK(!fat->unmount(3));
    CHECK(!allocations);
    CHECK(!fat->root(3, &fresh) && !fat->lookup(&fresh, "New file.txt", &child));
    memset(label, '!', sizeof(label));
    CHECK(fat->readlabel(&child, label, 11) == ERANGE && label[11] == '!');
    CHECK(!memcmp(label, "DISK NAME12", 11));
    CHECK(!fat->readlabel(&child, label, 12) && !strcmp(label, "DISK NAME12"));
    CHECK(!fat->release(&child) && !fat->release(&fresh) && !fat->unmount(3));
    CHECK(!allocations);
    fclose(old_disk);
    fclose(images[1]);
    puts("Retained FAT file, root and cursor reject replacement media until released: PASS");
    return 0;
}
