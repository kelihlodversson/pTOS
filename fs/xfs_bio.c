/*
 * FreeMiNT BIO for statically linked filesystems. GPL-2.0-or-later.
 * Units belong to one physical partition and logical block size. Cache
 * operations run in process context on the native uniprocessor.
 */
#include "emutos.h"
#include "ptos_xfs_bio.h"
#include "xfs_bio_disk.h"
#include "gemerror.h"
#include "string.h"
#include "biosext.h"
#include "fs.h"
#include "xfs_buffer.h"

/* Drivers use stack arguments on m68k, even inside a fastcall kernel. */
#if CONF_WITH_MFASTCALL
#define BIO_ENTRY(name) ptos_bio_stack_ ## name
#define BIO_CALLBACK(type, name, args) \
    type _cdecl BIO_ENTRY(name) args; \
    type _cdecl name args __asm__("ptos_bio_impl_" #name) __attribute__((used, noinline)); \
    type _cdecl name args
#else
#define BIO_ENTRY(name) name
#define BIO_CALLBACK(type, name, args) static type _cdecl name args
#endif

#define CACHE_BYTES (128UL * 1024)
#define MAX_BLOCK   (64UL * 1024)

typedef struct {
    DI di;
    XFS_BIO_VOLUME volume;
    LONG error;
    BOOL acquired;
    BOOL closing;
    BOOL reserved;
} BIO_DEVICE;

typedef struct cache_entry {
    UNIT unit;
    struct cache_entry *next;
    UWORD residents;
    BOOL stale;
} CACHE_ENTRY;

static BIO_DEVICE devices[XFS_BIO_DEVICE_COUNT];
static CACHE_ENTRY *cache;     /* most recently used first */
static ULONG used;

static BOOL retained(const CACHE_ENTRY *e)
{
    return e->residents || e->unit.lock || e->unit.io_pending;
}

static void discard(CACHE_ENTRY **link)
{
    CACHE_ENTRY *e = *link;
    *link = e->next;
    used -= sizeof(*e) + e->unit.size;
    xfs_buffer_free(e);
}

static void sweep(DI *di)
{
    CACHE_ENTRY **link = &cache;
    while (*link) {
        CACHE_ENTRY *e = *link;
        if (e->unit.di == di && e->stale && !retained(e))
            discard(link);
        else
            link = &e->next;
    }
}

BIO_CALLBACK(void, invalidate, (DI *di))
{
    CACHE_ENTRY *e;
    for (e = cache; e; e = e->next) {
        if (e->unit.di == di) {
            e->stale = TRUE;
            e->unit.dirty = 0;
        }
    }
    di->wb_queue = NULL;
    sweep(di);
}

void xfs_bio_media_lost(WORD drive)
{
    BIO_DEVICE *dev;
    if (drive < 0 || drive >= XFS_BIO_DEVICE_COUNT)
        return;
    dev = &devices[drive];
    if (dev->acquired) {
        dev->di.valid = 0;
        dev->error = E_CHNG;
        invalidate(&dev->di);
    }
}

/* Called before BIOS probes the replacement partition table. Scanning
 * can itself read raw sectors overlapping the retired filesystem. */
void xfs_bio_disk_lost(UWORD unit)
{
    WORD i;
    for (i = 0; i < XFS_BIO_DEVICE_COUNT; i++)
        if (devices[i].acquired && !devices[i].reserved && devices[i].volume.unit == unit)
            xfs_bio_media_lost(i);
}

BIO_CALLBACK(long, disk_change, (DI *di))
{
    return xfs_bio_media(di->drv);
}

static LONG check_media(DI *di)
{
    LONG rc;
    if (!di->valid)
        return E_CHNG;
    rc = di->dskchng ? di->dskchng(di) : E_OK;
    if (!di->valid || rc > 0 || rc == E_CHNG) {
        xfs_bio_media_lost(di->drv);
        return E_CHNG;
    }
    return rc;
}

static BOOL fits(const DI *di, ulong sector, ulong bytes)
{
    ulong count;
    if (!di->rwabs || !di->pssize || !bytes || bytes > MAX_BLOCK ||
        bytes & ((1UL << di->p_l_shift) - 1) || sector > (di->size >> di->lshift))
        return FALSE;
    count = bytes >> di->pshift;
    return count <= di->size - (sector << di->lshift);
}

LONG xfs_bio_check_media(WORD drive)
{
    if (drive < 0 || drive >= XFS_BIO_DEVICE_COUNT || !devices[drive].acquired)
        return EUNDEV;
    return check_media(&devices[drive].di);
}

#if CONF_WITH_GPT_SUPPORT
BOOL xfs_bio_mounted_guid_matches(WORD drive, const UBYTE guid[16])
{
    const BIO_DEVICE *dev;

    if (drive < 0 || drive >= XFS_BIO_DEVICE_COUNT)
        return FALSE;
    dev = &devices[drive];
    return dev->acquired && !dev->reserved && dev->di.valid &&
           !memcmp(dev->volume.guid,guid,16);
}
#endif

BOOL xfs_bio_media_invalidated(WORD drive)
{
    const BIO_DEVICE *dev;

    if (drive < 0 || drive >= XFS_BIO_DEVICE_COUNT)
        return FALSE;
    dev = &devices[drive];
    return dev->acquired && !dev->reserved && !dev->di.valid && !dev->closing;
}

BIO_CALLBACK(long, disk_transfer, (DI *di, ushort write, void *p, ulong size, ulong sector))
{
    BIO_DEVICE *dev = (BIO_DEVICE *)di;
    LONG rc = check_media(di);
    if (rc < 0)
        return rc;
    if (!fits(di, sector, size))
        return ESECNF;
    if (write && (di->mode & (BIO_WP_MODE | BIO_WP_HARD)))
        return EWRPRO;
    return xfs_bio_transfer(&dev->volume, write != 0, sector << di->lshift,
                            size >> di->pshift, p);
}

static LONG write_head(UNIT *u)
{
    CACHE_ENTRY *e = (CACHE_ENTRY *)u;
    DI *di = u->di;
    BIO_DEVICE *dev = (BIO_DEVICE *)di;
    LONG rc;
    if (e->stale || !di->valid)
        return E_CHNG;
    if (u->io_pending)
        return EACCDN;
    if (!u->dirty)
        return E_OK;
    u->io_pending = BIO_UNIT_WRITE;
    rc = (di->mode & (BIO_WP_MODE | BIO_WP_HARD)) ? EWRPRO :
         di->rwabs(di, 1, u->data, u->size, u->sector);
    u->io_pending = BIO_UNIT_READY;
    if (e->stale) {
        sweep(di);
        return E_CHNG;
    }
    if (rc < 0) {
        dev->error = rc;
        if (di->uniterror)
            di->uniterror(di, rc);
        return rc;
    }
    if (u->wb_prev)
        u->wb_prev->wb_next = u->wb_next;
    else
        di->wb_queue = u->wb_next;
    if (u->wb_next)
        u->wb_next->wb_prev = u->wb_prev;
    u->wb_prev = u->wb_next = NULL;
    u->dirty = 0;
    return E_OK;
}

LONG xfs_bio_flush(WORD drive)
{
    BIO_DEVICE *dev;
    LONG rc;
    if (drive < 0 || drive >= XFS_BIO_DEVICE_COUNT)
        return EDRIVE;
    dev = &devices[drive];
    rc = check_media(&dev->di);
    if (rc < 0)
        return rc;
    while (dev->di.wb_queue) {
        rc = write_head(dev->di.wb_queue);
        if (rc < 0)
            return rc;
    }
    dev->error = E_OK;
    return E_OK;
}

/* Shutdown attempts every independent volume even if one disk fails. */
LONG xfs_bio_sync_all(void)
{
    LONG first = E_OK;
    WORD drive;

    for (drive = 0; drive < XFS_BIO_DEVICE_COUNT; drive++) {
        if (devices[drive].di.wb_queue) {
            LONG rc = xfs_bio_flush(drive);
            if (first == E_OK && rc < 0)
                first = rc;
        }
    }
    return first;
}

BIO_CALLBACK(void, sync_drive, (DI *di))
{
    (void)xfs_bio_flush(di->drv);
}

BIO_CALLBACK(void, mark_dirty, (UNIT *u))
{
    UNIT **tail, *prev = NULL;
    if (u->dirty || ((CACHE_ENTRY *)u)->stale)
        return;
    for (tail = &u->di->wb_queue; *tail; tail = &prev->wb_next)
        prev = *tail;
    u->wb_next = NULL;
    u->wb_prev = prev;
    *tail = u;
    u->dirty = 3;
}

/* FreeMiNT write() is a synchronous write even for an unmarked unit. */
BIO_CALLBACK(long, write_unit, (UNIT *u))
{
    DI *di = u->di;
    LONG rc;
    if (((CACHE_ENTRY *)u)->stale || !di->valid)
        return E_CHNG;
    if (di->mode & (BIO_WP_MODE | BIO_WP_HARD))
        return EWRPRO;
    mark_dirty(u);
    while (di->wb_queue != u) {
        rc = write_head(di->wb_queue);
        if (rc < 0)
            return rc;
    }
    return write_head(u);
}

static BOOL overlaps(ulong first, ulong count, ulong other, ulong length)
{
    return first <= other ? other - first < count : first - other < length;
}

/* BIOS Getbpb logs legacy FAT media and acknowledges its change latch.
 * An active BIO filesystem owns that operation across all physical aliases. */
BOOL xfs_bio_owns_drive(WORD drive)
{
    XFS_BIO_VOLUME volume;
    WORD i;

    if (drive < 0 || drive >= BLKDEVNUM)
        return FALSE;
    if (devices[drive].di.valid)
        return TRUE;
    if (xfs_bio_volume(drive, FALSE, &volume) < 0)
        return FALSE;
    for (i = 0; i < XFS_BIO_DEVICE_COUNT; i++) {
        const BIO_DEVICE *dev = &devices[i];
        if (dev->di.valid && !dev->reserved && dev->volume.unit == volume.unit &&
            overlaps(volume.start, volume.sectors, dev->volume.start, dev->volume.sectors))
            return TRUE;
    }
    return FALSE;
}

BOOL xfs_bio_owns_unit(UWORD unit)
{
    WORD i;

    for (i = 0; i < XFS_BIO_DEVICE_COUNT; i++) {
        const BIO_DEVICE *dev = &devices[i];

        if (dev->acquired && !dev->reserved && dev->di.valid && dev->volume.unit == unit)
            return TRUE;
    }
    return FALSE;
}

/* Raw readers see flushed data. Raw writers cannot alter mounted sectors
 * under a filesystem which may retain metadata outside the block cache. */
LONG xfs_bio_raw_access(UWORD unit, ULONG sector, UWORD sectors, BOOL write)
{
    WORD i;
    for (i = 0; i < XFS_BIO_DEVICE_COUNT; i++) {
        BIO_DEVICE *dev = &devices[i];
        if (dev->acquired && !dev->reserved && dev->di.valid && dev->volume.unit == unit &&
            overlaps(sector, sectors, dev->volume.start, dev->volume.sectors)) {
            LONG rc = write ? EACCDN : xfs_bio_flush(i);
            if (rc < 0)
                return rc;
        }
    }
    return E_OK;
}

static CACHE_ENTRY *find(DI *di, ulong sector, ulong size)
{
    CACHE_ENTRY **link;
    for (link = &cache; *link; link = &(*link)->next) {
        CACHE_ENTRY *e = *link;
        if (!e->stale && e->unit.di == di && e->unit.sector == sector && e->unit.size == size) {
            *link = e->next;
            e->next = cache;
            cache = e;
            return e;
        }
    }
    return NULL;
}

BIO_CALLBACK(UNIT *, lookup, (DI *di, ulong sector, ulong size))
{
    CACHE_ENTRY *e;
    if (check_media(di) < 0 || !fits(di, sector, size))
        return NULL;
    e = find(di, sector, size);
    return e && !e->unit.io_pending ? &e->unit : NULL;
}

static LONG evict(void)
{
    CACHE_ENTRY **link, **victim = NULL;
    DI *dirty = NULL;
    for (link = &cache; *link; link = &(*link)->next) {
        if (!retained(*link)) {
            if ((*link)->unit.dirty)
                dirty = (*link)->unit.di;
            else
                victim = link;
        }
    }
    if (victim) {
        discard(victim);
        return E_OK;
    }
    /* Leave the only dirty copy in place on error. After a successful
     * flush the allocation loop can reclaim a clean unit. */
    return dirty ? xfs_bio_flush(dirty->drv) : ENSMEM;
}

void xfs_bio_reclaim(void)
{
    CACHE_ENTRY **link = &cache;

    while (*link) {
        CACHE_ENTRY *e = *link;
        if (!e->unit.dirty && !retained(e))
            discard(link);
        else
            link = &e->next;
    }
}

static UNIT *load(DI *di, ulong sector, ulong size, BOOL read)
{
    BIO_DEVICE *dev = (BIO_DEVICE *)di;
    CACHE_ENTRY *e, **link;
    ULONG allocation;
    LONG rc = check_media(di);
    if (rc < 0 || !fits(di, sector, size)) {
        dev->error = rc < 0 ? rc : ESECNF;
        return NULL;
    }
    e = find(di, sector, size);
    if (e)
        return e->unit.io_pending ? NULL : &e->unit;
    for (link = &cache; *link;) {
        e = *link;
        if (e->stale || e->unit.di != di ||
            !overlaps(sector, size >> di->p_l_shift, e->unit.sector,
                      e->unit.size >> di->p_l_shift)) {
            link = &e->next;
            continue;
        }
        if (retained(e)) {
            dev->error = EACCDN;
            return NULL;
        }
        if (e->unit.dirty && xfs_bio_flush(di->drv) < 0)
            return NULL;
        discard(link);
    }
    allocation = sizeof(*e) + size;
    while (used > CACHE_BYTES - allocation || !(e = xfs_buffer_alloc(allocation))) {
        rc = evict();
        if (rc < 0) {
            dev->error = rc;
            return NULL;
        }
    }
    memset(e, 0, sizeof(*e));
    e->unit.di = di;
    e->unit.sector = sector;
    e->unit.size = size;
    e->unit.data = (unsigned char *)(e + 1);
    e->unit.cbl = (CBL *)e; /* FreeMiNT uses NULL to identify resident units. */
    e->next = cache;
    cache = e;
    used += allocation;
    if (read) {
        e->unit.io_pending = BIO_UNIT_READ;
        rc = di->rwabs(di, 0, e->unit.data, size, sector);
        e->unit.io_pending = BIO_UNIT_READY;
        if (rc < 0 || e->stale) {
            dev->error = rc < 0 ? rc : E_CHNG;
            e->stale = TRUE;
            sweep(di);
            return NULL;
        }
    } else {
        memset(e->unit.data, 0, size);
    }
    return &e->unit;
}

BIO_CALLBACK(UNIT *, read_unit, (DI *di, ulong sector, ulong size))
{
    return load(di, sector, size, TRUE);
}

BIO_CALLBACK(UNIT *, get_unit, (DI *di, ulong sector, ulong size))
{
    return load(di, sector, size, FALSE);
}

BIO_CALLBACK(UNIT *, resident, (DI *di, ulong sector, ulong size))
{
    CACHE_ENTRY *e = (CACHE_ENTRY *)load(di, sector, size, TRUE);
    if (!e || e->residents == 0xffff)
        return NULL;
    e->residents++;
    e->unit.cbl = NULL;
    return &e->unit;
}

BIO_CALLBACK(void, release_resident, (UNIT *u))
{
    CACHE_ENTRY *e = (CACHE_ENTRY *)u;
    if (e->residents && !--e->residents) {
        u->cbl = (CBL *)e;
        sweep(u->di);
    }
}

BIO_CALLBACK(void, lock_unit, (UNIT *u))
{
    if (u->lock == 0xffff)
        panic("BIO unit lock overflow");
    u->lock++;
}

BIO_CALLBACK(void, unlock_unit, (UNIT *u))
{
    if (u->lock && !--u->lock)
        sweep(u->di);
}

static long linear(DI *di, ulong sector, ulong count, ulong size, void *buf, BOOL write)
{
    unsigned char *p = buf;
    BIO_DEVICE *dev = (BIO_DEVICE *)di;
    ulong step;
    if (!di->valid || !fits(di, sector, size))
        return di->valid ? ESECNF : E_CHNG;
    step = size >> di->p_l_shift;
    if (count > ((di->size >> di->lshift) - sector) / step ||
        count > UINT32_MAX / size)
        return ESECNF;
    if (write && (di->mode & (BIO_WP_MODE | BIO_WP_HARD)))
        return EWRPRO;
    while (count--) {
        UNIT *u = load(di, sector, size, !write);
        if (!u)
            return dev->error ? dev->error : EACCDN;
        if (write) {
            memcpy(u->data, p, size);
            mark_dirty(u);
        } else {
            memcpy(p, u->data, size);
        }
        p += size;
        sector += step;
    }
    return write && !(di->mode & BIO_WB_MODE) ? xfs_bio_flush(di->drv) : E_OK;
}

BIO_CALLBACK(long, linear_read, (DI *di, ulong sector, ulong count, ulong size, void *buf))
{
    return linear(di, sector, count, size, buf, FALSE);
}

BIO_CALLBACK(long, linear_write, (DI *di, ulong sector, ulong count, ulong size, const void *buf))
{
    return linear(di, sector, count, size, (void *)buf, TRUE);
}

BIO_CALLBACK(void, set_logical, (DI *di, ulong bytes))
{
    ushort shift = di->pshift;
    CACHE_ENTRY *e;
    if (!di->pssize || bytes < di->pssize || bytes > MAX_BLOCK || (bytes & (bytes - 1)))
        return;
    while ((1UL << shift) < bytes)
        shift++;
    if (di->p_l_shift == shift)
        return;
    for (e = cache; e; e = e->next)
        if (e->unit.di == di && retained(e))
            return;
    if (xfs_bio_flush(di->drv) < 0)
        return;
    invalidate(di);
    di->p_l_shift = shift;
    di->lshift = shift - di->pshift;
}

BIO_CALLBACK(void, set_physical, (DI *di, ulong bytes))
{
    ushort shift = 0;
    if (bytes < 512 || bytes > MAX_BLOCK || (bytes & (bytes - 1)) ||
        (!((BIO_DEVICE *)di)->reserved && bytes != ((BIO_DEVICE *)di)->volume.sector_size))
        return;
    while ((1UL << shift) < bytes)
        shift++;
    di->pssize = bytes;
    di->pshift = shift;
    di->p_l_shift = shift + di->lshift;
}

BIO_CALLBACK(long, validate, (DI *di, ulong size))
{
    if (!di->valid)
        return E_CHNG;
    return size <= MAX_BLOCK ? E_OK : ENSMEM;
}

BIO_CALLBACK(void, release_device, (DI *di))
{
    BIO_DEVICE *dev = (BIO_DEVICE *)di;
    dev->closing = TRUE;
    if (di->valid && xfs_bio_flush(di->drv) < 0)
        return;
    invalidate(di);
    di->valid = 0;
    di->lock = 0;
}

static DI *acquire(ushort drive, BOOL reserve)
{
    XFS_BIO_VOLUME volume = {0};
    BIO_DEVICE *dev;
    DI *di;
    CACHE_ENTRY *e;
    WORD i;
    if (drive >= XFS_BIO_DEVICE_COUNT || (drive < BLKDEVNUM && drvtbl[drive]) ||
        (!reserve && xfs_bio_volume(drive, TRUE, &volume) < 0))
        return NULL;
    dev = &devices[drive];
    if (dev->acquired) {
        if (!dev->closing)
            return NULL;
        release_device(&dev->di);
        if (dev->di.valid)
            return NULL;
        for (e = cache; e; e = e->next)
            if (e->unit.di == &dev->di)
                return NULL;
        dev->acquired = FALSE;
    }
    for (i = 0; i < XFS_BIO_DEVICE_COUNT; i++) {
        BIO_DEVICE *other = &devices[i];
        XFS_BIO_VOLUME legacy;
        if (!reserve && i < BLKDEVNUM && drvtbl[i] && xfs_bio_volume(i, FALSE, &legacy) == E_OK &&
            legacy.unit == volume.unit && overlaps(volume.start, volume.sectors,
                                                   legacy.start, legacy.sectors))
            return NULL;
        if (!reserve && other->acquired && !other->reserved && other->di.valid && other->volume.unit == volume.unit &&
            overlaps(volume.start, volume.sectors, other->volume.start, other->volume.sectors))
            return NULL;
    }
    if (!reserve && (!volume.sectors || volume.sector_size < 512 || volume.sector_size > MAX_BLOCK ||
        (volume.sector_size & (volume.sector_size - 1)) ||
        volume.start > UINT32_MAX - (volume.sectors - 1)))
        return NULL;
    memset(dev, 0, sizeof(*dev));
    dev->volume = volume;
    dev->acquired = TRUE;
    dev->reserved = reserve;
    di = &dev->di;
    di->drv = drive;
    di->valid = di->lock = 1;
    di->rrwabs = &di->rwabs;
    di->rdskchng = &di->dskchng;
    if (reserve)
        return di;
    di->major = volume.unit - 2;  /* XHDI majors start after the floppies. */
    di->start = volume.start;
    di->size = volume.sectors;
    di->mode = BIO_LRECNO | (volume.removable ? BIO_REMOVABLE : 0);
    memcpy(di->id, volume.id, sizeof(di->id));
    set_physical(di, volume.sector_size);
    xfs_bio_accept_media(drive);
    di->rwabs = BIO_ENTRY(disk_transfer);
    di->dskchng = BIO_ENTRY(disk_change);
    return di;
}

BIO_CALLBACK(DI *, get_device, (ushort drive))
{
    return acquire(drive, FALSE);
}

BIO_CALLBACK(DI *, reserve_device, (ushort drive))
{
    return acquire(drive, TRUE);
}

BIO_CALLBACK(long, config, (ushort drive, long which, long mode))
{
    DI *di;
    ushort mask;
    if (which == BIO_MAX_BLOCK)
        return MAX_BLOCK;
    if (drive >= XFS_BIO_DEVICE_COUNT || !devices[drive].di.valid)
        return EUNDEV;
    di = &devices[drive].di;
    if (which != BIO_WP && which != BIO_WB)
        return EINVFN;
    mask = which == BIO_WP ? BIO_WP_MODE : BIO_WB_MODE;
    if (mode == -1)
        return (di->mode & (which == BIO_WP ? mask | BIO_WP_HARD : mask)) != 0;
    if (which == BIO_WP && (di->mode & BIO_WP_HARD))
        return EACCDN;
    if (!!(di->mode & mask) != !!mode) {
        if ((which == BIO_WP && mode) || (which == BIO_WB && !mode)) {
            LONG rc = xfs_bio_flush(drive);
            if (rc < 0)
                return rc;
        }
        if (mode)
            di->mode |= mask;
        else
            di->mode &= ~mask;
    }
    return E_OK;
}

const BIO ptos_bio = {
    .version = BLOCK_IO_VERS, .revision = 1,
    .config = BIO_ENTRY(config), .get_di = BIO_ENTRY(get_device), .res_di = BIO_ENTRY(reserve_device), .free_di = BIO_ENTRY(release_device),
    .set_pshift = BIO_ENTRY(set_physical), .set_lshift = BIO_ENTRY(set_logical),
    .lookup = BIO_ENTRY(lookup), .getunit = BIO_ENTRY(get_unit), .read = BIO_ENTRY(read_unit), .write = BIO_ENTRY(write_unit),
    .l_read = BIO_ENTRY(linear_read), .l_write = BIO_ENTRY(linear_write), .lock = BIO_ENTRY(lock_unit),
    .unlock = BIO_ENTRY(unlock_unit), .mark_modified = BIO_ENTRY(mark_dirty), .sync_drv = BIO_ENTRY(sync_drive),
    .validate = BIO_ENTRY(validate), .invalidate = BIO_ENTRY(invalidate),
    .get_resident = BIO_ENTRY(resident), .rel_resident = BIO_ENTRY(release_resident)
};
