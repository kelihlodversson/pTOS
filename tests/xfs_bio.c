/* Exercise the exported BIO table with a real, host-formatted ext2 volume. */
#include "emutos.h"
#include "ptos_xfs_bio.h"
#include "xfs_bio_disk.h"
#include "fs.h"
#include "gemerror.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "xfs/bio_ext2.h"

DMD *drvtbl[BLKDEVNUM];
static FILE *images[2];
static ULONG sectors;
static int reads, writes, fail_write, fail_read, fail_alloc, changed;
static ULONG write_sector[8];
static int allocations, replace_on_write;

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "BIO check failed at %d: %s\n", __LINE__, #test); exit(1); } } while (0)
void *kalloc(ULONG size)
{
    void *p = fail_alloc ? NULL : malloc(size);
    if (p) allocations++;
    return p;
}
void kfree(void *p)
{
    if (p) allocations--;
    free(p);
}
void panic(const char *text, ...)
{
    fprintf(stderr, "panic: %s\n", text);
    exit(1);
}
LONG xfs_bio_volume(WORD drive, XFS_BIO_VOLUME *v)
{
    if (drive < 2 || drive > 4)
        return EDRIVE;
    memset(v, 0, sizeof(*v));
    v->unit = drive == 4 ? 2 : drive;
    v->sector_size = 512;
    v->sectors = sectors;
    return E_OK;
}
void xfs_bio_accept_media(WORD drive)
{
    if (drive == 3)
        changed = 0;
}
LONG xfs_bio_media(WORD drive)
{
    return changed && drive == 3;
}
LONG xfs_bio_transfer(const XFS_BIO_VOLUME *v, BOOL write, ULONG block,
                      UWORD count, void *data)
{
    FILE *f = images[v->unit - 2];
    CHECK(block < v->sectors && count <= v->sectors - block);
    CHECK(!fseek(f, (long)block * 512, SEEK_SET));
    if (write) {
        if (replace_on_write) {
            xfs_bio_disk_lost(v->unit);
            return E_CHNG;
        }
        if (fail_write) return EWRITF;
        if (writes < 8) write_sector[writes] = block;
        writes++;
        return fwrite(data, 512, count, f) == count ? E_OK : EWRITF;
    }
    reads++;
    if (fail_read) return EREADF;
    return fread(data, 512, count, f) == count ? E_OK : EREADF;
}

static ULONG le32(const unsigned char *p)
{
    return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}

int main(int argc, char **argv)
{
    BIO *bio = &ptos_bio;
    DI *first, *second;
    UNIT *sb, *group, *u, *v;
    unsigned char buf[1024];
    int i, before;
    CHECK(argc == 3);
    images[0] = fopen(argv[1], "rb");
    images[1] = fopen(argv[2], "r+b");
    CHECK(images[0] && images[1]);
    CHECK(!fseek(images[0], 0L, SEEK_END));
    sectors = ftell(images[0]) / 512;
    CHECK(bio_ext2_probe(bio, 2) && !allocations && !writes);
    first = bio->get_di(2);
    second = bio->get_di(3);
    CHECK(first && second && !bio->get_di(4));
    CHECK(xfs_bio_owns_drive(2) && xfs_bio_owns_drive(4) && xfs_bio_owns_drive(3));
    bio->set_lshift(first, 1024);
    bio->set_lshift(second, 1024);
    CHECK(first->pshift == 9 && first->lshift == 1 && first->p_l_shift == 10);
    CHECK(bio->config(2, BIO_WP, 1) == E_OK && bio->config(2, BIO_WP, -1) == 1);
    sb = bio->get_resident(first, 1, 1024);
    CHECK(sb && !sb->cbl && sb->data[56] == 0x53 && sb->data[57] == 0xef);
    before = reads;
    CHECK(bio->read(first, 1, 1024) == sb && reads == before);
    group = bio->get_resident(first, 2, 1024);
    CHECK(group && le32(group->data + 8) > 2);
    u = bio->read(first, le32(group->data + 8), 1024);
    CHECK(u && (u->data[128 + 1] & 0xf0) == 0x40); /* root inode, 128-byte inodes */
    bio->lock(u);
    for (i = 16; i < 256; i++)
        CHECK(bio->read(first, i, 1024));
    CHECK(bio->lookup(first, 1, 1024) == sb && bio->lookup(first, 2, 1024) == group);
    CHECK(bio->lookup(first, u->sector, 1024) == u && !bio->lookup(first, 16, 1024));
    CHECK(!bio->read(first, sectors / 2, 1024));
    CHECK(bio->l_write(first, 1, 1, 1024, buf) == EWRPRO);
    bio->unlock(u);
    fail_alloc = 1;
    CHECK(!bio->read(first, 16, 1024) && sb->data[56] == 0x53);
    fail_alloc = 0;
    fail_read = 1;
    CHECK(!bio->read(first, 16, 1024) && !bio->lookup(first, 16, 1024));
    fail_read = 0;
    bio->rel_resident(sb);
    bio->rel_resident(group);
    bio->free_di(first);
    CHECK(!allocations && !writes);
    CHECK(!xfs_bio_owns_drive(2) && !xfs_bio_owns_drive(4));
    drvtbl[2] = (DMD *)buf;
    CHECK(!bio->get_di(4));
    drvtbl[2] = NULL;
    first = bio->get_di(4);
    CHECK(first && !bio->get_di(2));
    bio->free_di(first);

    u = bio->read(second, 1, 1024);
    CHECK(u && u->data[56] == 0x53);
    u = bio->getunit(second, 400, sizeof(buf));
    v = bio->getunit(second, 300, sizeof(buf));
    CHECK(u && v);
    u->data[0] = 45;
    v->data[0] = 67;
    bio->mark_modified(u);
    bio->mark_modified(v);
    bio->mark_modified(u);
    fail_write = 1;
    CHECK(xfs_bio_flush(3) == EWRITF && u->dirty && v->dirty && !writes);
    CHECK(xfs_bio_raw_access(3, 0, 1, FALSE) == EWRITF);
    CHECK(xfs_bio_raw_access(3, 0, 1, TRUE) == EACCDN);
    fail_write = 0;
    CHECK(bio->write(v) == E_OK && writes == 2);
    CHECK(write_sector[0] == 800 && write_sector[1] == 600);
    bio->invalidate(second);
    CHECK(bio->l_read(second, 300, 1, sizeof(buf), buf) == E_OK && buf[0] == 67);

    u = bio->get_resident(second, 400, 1024);
    CHECK(u && u->data[0] == 45);
    bio->lock(u);
    u->data[0] = 99;
    bio->mark_modified(u);
    changed = 1;
    CHECK(!bio->read(second, 400, 1024) && !second->valid && writes == 2);
    bio->free_di(second);
    CHECK(!bio->get_di(3));
    bio->rel_resident(u);
    CHECK(!bio->get_di(3));
    bio->unlock(u);
    second = bio->get_di(3);
    CHECK(second && !changed);
    bio->set_lshift(second, 1024);
    CHECK(bio->l_read(second, 400, 1, 1024, buf) == E_OK && buf[0] == 45);
    bio->free_di(second);
    CHECK(!allocations);

    second = bio->get_di(3);
    CHECK(second);
    bio->set_lshift(second, 1024);
    u = bio->getunit(second, 400, sizeof(buf));
    CHECK(u);
    u->data[0] = 23;
    CHECK(bio->write(u) == E_OK && !u->dirty);
    /* Force writeback under cache pressure. Every failed write leaves the
     * only modified copy recoverable, including across free_di retries. */
    CHECK(bio->config(3, BIO_WB, 1) == E_OK);
    fail_write = 1;
    for (i = 0; i < 200; i++) {
        memset(buf, (unsigned char)i, sizeof(buf));
        if (bio->l_write(second, 800+i, 1, sizeof(buf), buf) < 0)
            break;
    }
    CHECK(i > 1 && i < 200);
    u = bio->lookup(second, 801, 1024);
    CHECK(u && u->dirty && u->data[0] == 1);
    bio->free_di(second);
    CHECK(!bio->get_di(3));
    fail_write = 0;
    second = bio->get_di(3);
    CHECK(second);
    bio->set_lshift(second, 1024);
    for (before = 0; before < i; before++)
        CHECK(bio->l_read(second, 800+before, 1, sizeof(buf), buf) == E_OK &&
              buf[0] == (unsigned char)before && buf[1023] == buf[0]);
    u = bio->read(second, 400, sizeof(buf));
    CHECK(u && u->data[0] == 23);
    bio->lock(u);
    u->data[0] = 67;
    replace_on_write = 1;
    CHECK(bio->write(u) == E_CHNG && !second->valid);
    bio->free_di(second);
    CHECK(!bio->get_di(3));
    bio->unlock(u);
    replace_on_write = 0;
    second = bio->get_di(3);
    CHECK(second);
    bio->set_lshift(second, 1024);
    CHECK(bio->l_read(second, 400, 1, 1024, buf) == E_OK && buf[0] == 23);
    bio->free_di(second);
    CHECK(!allocations);
    /* A protected provider must never receive a physical write. Its
     * queued data survives shutdown sync while a second disk reaches media. */
    first = bio->get_di(2);
    second = bio->get_di(3);
    CHECK(first && second);
    CHECK(bio->config(2, BIO_WP, 1) == E_OK);
    u = bio->getunit(first, 400, 512);
    v = bio->getunit(second, 800, 512);
    CHECK(u && v);
    v->data[0] = 77;
    bio->mark_modified(u);
    bio->mark_modified(v);
    before = writes;
    CHECK(xfs_bio_sync_all() == EWRPRO && writes == before + 1 &&
          u->dirty && !v->dirty);
    CHECK(bio->config(2, BIO_WP, 0) == E_OK && !bio->config(2, BIO_WP, -1));
    first->mode |= BIO_WP_HARD;
    CHECK(bio->config(2, BIO_WP, -1) == 1 && bio->config(2, BIO_WP, 0) == EACCDN);
    CHECK(xfs_bio_sync_all() == EWRPRO && u->dirty && writes == before + 1);
    bio->invalidate(first);
    bio->free_di(first);
    bio->invalidate(second);
    CHECK(bio->l_read(second, 800, 1, 512, buf) == E_OK && buf[0] == 77);
    bio->free_di(second);
    CHECK(!allocations && xfs_bio_sync_all() == E_OK);
    CHECK(!fclose(images[0]) && !fclose(images[1]));
    puts("FreeMiNT BIO ext2 superblock, inode table, ownership and ordered writeback: PASS");
    return 0;
}
