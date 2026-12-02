/* Host block transport and allocation failure controls for the BIO tests. */
DMD *drvtbl[BLKDEVNUM];
static FILE *images[2];
static ULONG sectors;
static int reads, writes, fail_write, fail_read, fail_alloc, changed;
static ULONG write_sector[8];
static int allocations, replace_on_write, fail_nth_alloc;
static int (*reject_write)(ULONG block, const unsigned char *data);

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "BIO check failed at %d: %s\n", __LINE__, #test); exit(1); } } while (0)
void *kalloc(ULONG size)
{
    void *p = (fail_alloc || (fail_nth_alloc > 0 && !--fail_nth_alloc)) ? NULL : malloc(size);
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
LONG xfs_bio_volume(WORD drive, BOOL probe, XFS_BIO_VOLUME *v)
{
    (void)probe;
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
        if (fail_write || (reject_write && reject_write(block, data))) return EWRITF;
        if (writes < 8) write_sector[writes] = block;
        writes++;
        return fwrite(data, 512, count, f) == count ? E_OK : EWRITF;
    }
    reads++;
    if (fail_read) return EREADF;
    return fread(data, 512, count, f) == count ? E_OK : EREADF;
}
