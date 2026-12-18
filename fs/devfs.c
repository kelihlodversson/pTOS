/* Device nodes on V:/dev. GPL-2.0-or-later. */
#include "emutos.h"
#include "../bios/bios.h"
#include "bdosstub.h"
#include "biosbind.h"
#include "console.h"
#include "devfs.h"
#if CONF_WITH_CUIS
#include "../aes/cuis_keyboard.h"
#endif
#include "fpipe.h"
#include "fpoll_kernel.h"
#include "fs.h"
#include "gemerror.h"
#include "intmath.h"
#include "kheap.h"
#include "kproc.h"
#include "pty_xfs.h"
#include "shutdown.h"
#include "string.h"
#include "vfat_name.h"
#include "volumefs_internal.h"
#include "xfs_bio_disk.h"
#include "xfs_buffer.h"
#include "../bios/blkdev.h"
#include "../bios/disk.h"

enum device_kind { DEV_ROOT, DEV_CON, DEV_AUX, DEV_PRN, DEV_NULL, DEV_PTMX, DEV_PTS, DEV_PTY, DEV_BLOCK, DEV_KBD };

#define DEV_FIXED_COUNT (ARRAY_SIZE(characters) + 2 + !!CONF_WITH_CUIS)

static const struct {
    const char *name;
    WORD handle;
} characters[] = {
    { "con", H_Console },
    { "aux", H_Aux },
    { "prn", H_Print },
    { "null", 0 }
};

static FILESYS devfs_driver;
static struct ptos_xfs_mount devfs_mount;
static VOLUMEFS_REGISTRATION devfs_volume;

static void device_cookie(fcookie *cookie, UWORD kind, unsigned unit)
{
    *cookie = (fcookie){ &devfs_driver, VOLUMEFS_DRIVE, kind, unit };
}

static PTY_PAIR *device_pair(const fcookie *cookie)
{
    return (PTY_PAIR *)(uintptr_t)cookie->index;
}

static LONG slave_cookie(fcookie *cookie, PTY_PAIR *pair)
{
    LONG rc = pty_hold(pair);

    if (rc < 0) return rc;
    *cookie = (fcookie){ &devfs_driver, VOLUMEFS_DRIVE, DEV_PTY, (long)(uintptr_t)pair };
    return E_OK;
}

static long _cdecl device_release(fcookie *cookie)
{
    if (cookie->aux == DEV_PTY) pty_release(device_pair(cookie));
    return E_OK;
}

static long _cdecl device_duplicate(fcookie *out, fcookie *cookie)
{
    if (cookie->aux == DEV_PTY) return slave_cookie(out, device_pair(cookie));
    *out = *cookie;
    return E_OK;
}

static BOOL device_directory(const fcookie *cookie)
{
    return cookie->aux == DEV_ROOT || cookie->aux == DEV_PTS;
}

static BOOL device_pty(const FILEPTR *file)
{
    return file->fc.aux == DEV_PTY || file->fc.aux == DEV_PTMX;
}

static long _cdecl device_root(int drive, fcookie *cookie)
{
    if (drive != VOLUMEFS_DRIVE)
        return EDRIVE;
    device_cookie(cookie, DEV_ROOT, 0);
    return E_OK;
}

static long _cdecl device_close(FILEPTR *file, int pid)
{
    (void)file;
    (void)pid;
    return E_OK;
}

#if CONF_WITH_XFS_BIO
static BOOL floppy_boot_only[NUMFLOPPIES];

static BOOL block_unit(unsigned unit)
{
    return unit < UNITSNUM && units[unit].valid &&
           units[unit].psshift >= 9 && units[unit].psshift <= 16;
}

static BOOL classic_mount(unsigned unit)
{
    unsigned drive;

    for (drive = 0; drive < BLKDEVNUM; drive++)
        if ((units[unit].drivemap & (1UL << drive)) && drvtbl[drive])
            return TRUE;
    return FALSE;
}

static LONG block_geometry(unsigned unit, BOOL probe, XFS_BIO_VOLUME *volume)
{
    const UNIT *disk;
    ULONG sectors;

    if (!block_unit(unit))
        return EUNDEV;
    if (unit < NUMFLOPPIES) {
        /* The mounted filesystem owns acknowledgement of media changes. */
        BOOL mounted = classic_mount(unit) || xfs_bio_owns_drive(unit);

        if (probe && !mounted) {
            LONG rc;

            rc = xfs_bio_raw_floppy_volume(unit, volume);
            if (rc == E_OK) floppy_boot_only[unit] = volume->sectors == 1;
            return rc;
        }
        if (probe)
            return xfs_bio_volume(unit, FALSE, volume);
        sectors = floppy_boot_only[unit] && !mounted ? 1 : blkdev[unit].size;
    } else {
        sectors = units[unit].size;
    }
    disk = &units[unit];
    /* Getbpb caches the inserted floppy's capacity in the logical drive.
     * A floppy node is also visible before its first open probes media. */
    *volume = (XFS_BIO_VOLUME){ .unit = unit,
                                .sectors = sectors,
                                .sector_size = 1UL << disk->psshift,
                                .removable = (disk->features & UNIT_REMOVABLE) != 0 };
    return E_OK;
}

static long _cdecl block_open(FILEPTR *file)
{
    XFS_BIO_VOLUME volume;

#if CONF_WITH_PT_LOGIN
    if (kproc_effective_uid(run))
        return EACCDN;
#endif
    return block_geometry(file->fc.index, TRUE, &volume);
}

static long _cdecl block_seek(FILEPTR *file, long offset, int whence)
{
    XFS_BIO_VOLUME volume;
    QUAD size, position = offset;
    LONG rc = block_geometry(file->fc.index, FALSE, &volume);

    if (rc < 0) return rc;
    size = (QUAD)volume.sectors * volume.sector_size;
    if (whence == 1) position += file->pos;
    if (whence == 2) position += size;
    return position >= 0 && position <= size && position <= INT32_MAX ? position : ERANGE;
}

static LONG block_transfer(FILEPTR *file, BOOL write, char *buffer, LONG len)
{
    XFS_BIO_VOLUME volume;
    UBYTE *sector_buffer;
    ULONG position = file->pos;
    LONG done = 0, rc = block_geometry(file->fc.index, FALSE, &volume);

    if (rc < 0 || !len) return rc;
    if (write && xfs_bio_owns_unit(volume.unit)) return EACCDN;
    if (volume.removable) {
        LONG media = volume.unit < NUMFLOPPIES ? xfs_bio_media(volume.unit) : disk_mediach(volume.unit);

        if (media < 0) return media;
        if (media != MEDIANOCHANGE) return E_CHNG;
    }
    if (classic_mount(volume.unit)) {
        if (write) return EACCDN;
        rc = fs_sync();
        if (rc < 0) return rc;
    }
    sector_buffer = xfs_buffer_alloc(volume.sector_size);
    if (!sector_buffer) return ENSMEM;
    while (done < len) {
        ULONG sector = position / volume.sector_size;
        unsigned offset = position % volume.sector_size;
        unsigned count = min((ULONG)(len - done), volume.sector_size - offset);

        if (sector >= volume.sectors) {
            rc = write ? ENOSPC : E_OK;
            break;
        }
        rc = xfs_bio_raw_access(volume.unit, sector, 1, write);
        if (rc < 0) break;
        if (!write || offset || count != volume.sector_size) {
            rc = xfs_bio_transfer(&volume, FALSE, sector, 1, sector_buffer);
            if (rc < 0) break;
        }
        if (write) {
            memcpy(sector_buffer + offset, buffer + done, count);
            rc = xfs_bio_transfer(&volume, TRUE, sector, 1, sector_buffer);
            if (rc < 0) break;
        } else
            memcpy(buffer + done, sector_buffer + offset, count);
        done += count;
        position += count;
    }
    xfs_buffer_free(sector_buffer);
    return done ? done : rc;
}

static long _cdecl block_read(FILEPTR *file, char *buffer, long len)
{
    return block_transfer(file, FALSE, buffer, len);
}

static long _cdecl block_write(FILEPTR *file, const char *buffer, long len)
{
    return block_transfer(file, TRUE, (char *)buffer, len);
}

static const DEVDRV block_device = {
    .open = block_open, .close = device_close,
    .read = block_read, .write = block_write, .lseek = block_seek
};
#endif

static LONG lookup_slave(const char *name, fcookie *cookie)
{
    unsigned number = 0;
    PTY_PAIR *pair;

    if (!*name) return EFILNF;
    while (*name >= '0' && *name <= '9') {
        unsigned digit = *name++ - '0';

        if (number > (UINT32_MAX - digit) / 10) return EFILNF;
        number = number * 10 + digit;
    }
    if (*name) return EFILNF;
    pair = pty_lookup(number);
    return pair ? slave_cookie(cookie, pair) : EFILNF;
}

static long _cdecl device_lookup(fcookie *dir, const char *name, fcookie *cookie)
{
    unsigned i;

    if (!device_directory(dir))
        return EPTHNF;
    if (!strcmp(name, ".")) {
        *cookie = *dir;
        return E_OK;
    }
    if (!strcmp(name, "..")) {
        device_cookie(cookie, DEV_ROOT, 0);
        return E_OK;
    }
    if (dir->aux == DEV_PTS) return lookup_slave(name, cookie);
    if (vfat_equal(name, "ptmx") || vfat_equal(name, "pts")) {
        device_cookie(cookie, vfat_equal(name, "pts") ? DEV_PTS : DEV_PTMX, 0);
        return E_OK;
    }
#if CONF_WITH_CUIS
    if (vfat_equal(name, "kbd")) {
        device_cookie(cookie, DEV_KBD, 0);
        return E_OK;
    }
#endif
    for (i = 0; i < ARRAY_SIZE(characters); i++)
        if (vfat_equal(name, characters[i].name)) {
            device_cookie(cookie, DEV_CON + i, 0);
            return E_OK;
        }
#if CONF_WITH_XFS_BIO
    for (i = 0; i < UNITSNUM; i++) {
        char disk_name[16];

        if (!block_unit(i)) continue;
        sprintf(disk_name, "disk%u", i);
        if (vfat_equal(name, disk_name)) {
            device_cookie(cookie, DEV_BLOCK, i);
            return E_OK;
        }
    }
#endif
    return EFILNF;
}

static long _cdecl device_stat(fcookie *cookie, XATTR *attr)
{
    memset(attr, 0, sizeof(*attr));
    attr->dev = cookie->dev;
    attr->index = cookie->aux + 1;
    attr->nlink = 1;
    if (device_directory(cookie)) {
        attr->mode = XFS_IFDIR | 0555;
        attr->attr = FA_SUBDIR;
    } else if (cookie->aux == DEV_BLOCK) {
#if CONF_WITH_XFS_BIO
        XFS_BIO_VOLUME volume;
        LONG rc = block_geometry(cookie->index, FALSE, &volume);

        if (rc < 0) return rc;
        attr->mode = XFS_IFBLK | 0600;
        attr->rdev = 0x100 + cookie->index;
        attr->index = attr->rdev;
        attr->size = (long)min((UQUAD)INT32_MAX, (UQUAD)volume.sectors * volume.sector_size);
        attr->blksize = volume.sector_size;
        attr->nblocks = min((ULONG)INT32_MAX, volume.sectors);
#else
        return EUNDEV;
#endif
    } else if (cookie->aux == DEV_PTY) {
        PTY_PAIR *pair = device_pair(cookie);

        if (!pty_live(pair)) return EFILNF;
        attr->mode = XFS_IFCHR | 0620;
        attr->rdev = 0x200 + pty_number(pair);
        attr->index = attr->rdev;
    } else {
        attr->mode = XFS_IFCHR | (cookie->aux == DEV_KBD ? 0444 : 0666);
        attr->rdev = cookie->aux;
    }
    return E_OK;
}

static WORD character_handle(const FILEPTR *file)
{
    return characters[file->fc.aux - DEV_CON].handle;
}

static long _cdecl character_open(FILEPTR *file)
{
    (void)file;
    return E_OK;
}

static long _cdecl character_read(FILEPTR *file, char *buffer, long len)
{
    WORD device = character_handle(file);

    if (!device || !len) return 0;
    if (file->flags & GEMDOS_O_NDELAY) {
        LONG byte = console_try_input(HXFORM(device));

        if (byte == EAGAIN) return byte;
        *buffer = (char)byte;
        return 1;
    }
    return fs_read_physical_bios(device, len, buffer);
}

static long _cdecl character_write(FILEPTR *file, const char *buffer, long len)
{
    WORD device = character_handle(file);

    return device ? fs_write_physical_bios(device, len, buffer) : len;
}

static long _cdecl character_seek(FILEPTR *file, long offset, int whence)
{
    (void)offset;
    (void)whence;
    /* GEMDOS returns zero for BIOS char handles, also used by isatty(). */
    return file->fc.aux == DEV_NULL ? E_SEEK : E_OK;
}

static const DEVDRV character_device = {
    .open = character_open, .close = device_close,
    .read = character_read, .write = character_write, .lseek = character_seek
};

WORD devfs_bios_handle(const struct xfs_file *file)
{
    return file && file->fp.dev == &character_device ? character_handle(&file->fp) : 0;
}

BOOL devfs_is_legacy_character(const struct fcookie *cookie)
{
    return cookie->fs == &devfs_driver && cookie->aux >= DEV_CON && cookie->aux <= DEV_NULL;
}

BOOL devfs_is_keyboard(const fcookie *cookie)
{
    return cookie->fs == &devfs_driver && cookie->aux == DEV_KBD;
}

static DEVDRV * _cdecl device_getdev(fcookie *cookie, long *error)
{
    *error = E_OK;
    if (cookie->aux == DEV_PTMX) return (DEVDRV *)&pty_master_device;
    if (cookie->aux == DEV_PTY) return (DEVDRV *)&pty_slave_device;
#if CONF_WITH_CUIS
    if (cookie->aux == DEV_KBD) return (DEVDRV *)&cuis_keyboard_device;
#endif
#if CONF_WITH_XFS_BIO
    if (cookie->aux == DEV_BLOCK)
        return (DEVDRV *)&block_device;
#endif
    if (!device_directory(cookie))
        return (DEVDRV *)&character_device;
    *error = EACCDN;
    return NULL;
}

static long _cdecl device_user_transfer(FILEPTR *file, BOOL write, ULONG address, LONG len)
{
    KPROC_USER_COPY copy = {0};
    char *buffer;
    LONG rc;

    if (device_pty(file)) return pty_user_transfer(file, write, address, len);
#if CONF_WITH_CUIS
    if (file->fc.aux == DEV_KBD) return write ? EACCDN : cuis_keyboard_read(file, address, len);
#endif
    if (!len || file->fc.aux == DEV_NULL)
        return write ? len : 0;
    if (!write && len > INT16_MAX)
        return 0; /* Classic GEMDOS character input count. */
    if (write) {
        LONG done = 0;
        char chunk[128];

        while (done < len) {
            LONG count = min(len - done, (LONG)sizeof(chunk));

            rc = kproc_copy_from_user_checked(chunk, address + done, count);
            if (rc < 0) return done ? done : rc;
            rc = character_write(file, chunk, count);
            if (rc < 0) return done ? done : rc;
            done += rc;
            if (rc < count) break;
        }
        return done;
    }
    buffer = kalloc(len);
    if (!buffer) return ENSMEM;
    rc = kproc_user_copy_begin(&copy, address, len, TRUE);
    if (!rc) {
        rc = character_read(file, buffer, len);
        if (rc > 0 && !kproc_user_copy_range(&copy, 0, buffer, rc))
            rc = EIMBA;
    }
    kproc_user_copy_end(&copy);
    kfree(buffer);
    return rc;
}

static long _cdecl device_ready(const FILEPTR *file, UWORD events, UQUAD *next_tick)
{
    WORD device;
    LONG ready = 0;

    if (device_pty(file)) return pty_ready(file, events);
#if CONF_WITH_CUIS
    if (file->fc.aux == DEV_KBD) return cuis_keyboard_ready(file, events);
#endif
    if (file->fc.aux == DEV_NULL || file->fc.aux == DEV_BLOCK)
        return events & (FS_READY_READ | FS_READY_WRITE);
    device = HXFORM(character_handle(file));
    if ((events & FS_READY_READ) && console_input_status(device))
        ready |= FS_READY_READ;
    if ((events & FS_READY_WRITE) && bcostat(device))
        ready |= FS_READY_WRITE;
    if (next_tick && (events & (FS_READY_READ | FS_READY_WRITE)) != ready) {
        *next_tick = fpoll_now() + 1;
        ready |= FS_READY_RESAMPLE;
    }
    return ready;
}

static long _cdecl device_ready_now(const FILEPTR *file, UWORD events)
{
    return device_ready(file, events, NULL);
}

static long _cdecl device_ioctl_spec(const FILEPTR *file, UWORD command, XFS_IOCTL_SPEC *spec)
{
    if (device_pty(file)) return pty_ioctl_spec(file, command, spec);
#if CONF_WITH_CUIS
    if (file->fc.aux == DEV_KBD && command != GEMDOS_F_SETFL)
        return cuis_keyboard_ioctl_spec(file, command, spec);
#endif
    if (file->fc.aux == DEV_BLOCK || command != GEMDOS_F_SETFL)
        return EINVFN;
    *spec = (XFS_IOCTL_SPEC){ .kind = XFS_IOCTL_SCALAR };
    return E_OK;
}

static long _cdecl device_ioctl(FILEPTR *file, UWORD command, void *buffer, ULONG size)
{
    if (device_pty(file)) return pty_ioctl(file, command, buffer, size);
#if CONF_WITH_CUIS
    if (file->fc.aux == DEV_KBD && command != GEMDOS_F_SETFL)
        return cuis_keyboard_ioctl(file, command, buffer, size);
#endif
    if (command != GEMDOS_F_SETFL || size != sizeof(ULONG))
        return EINVFN;
    file->flags = (file->flags & ~GEMDOS_O_NDELAY) | (*(const ULONG *)buffer & GEMDOS_O_NDELAY);
    fpoll_notify();
    return E_OK;
}

static long _cdecl device_opendir(DIR *dir, int flags)
{
    (void)flags;
    if (!device_directory(&dir->fc)) return EPTHNF;
    dir->index = 0;
    return E_OK;
}

static long _cdecl device_rewind(DIR *dir)
{
    dir->index = 0;
    return E_OK;
}

static long _cdecl device_clone(DIR *dir, const DIR *source)
{
    dir->index = source->index;
    return E_OK;
}

static long _cdecl device_closedir(DIR *dir)
{
    (void)dir;
    return E_OK;
}

static long _cdecl device_readdir(DIR *dir, char *out, int size, fcookie *cookie)
{
    unsigned cursor = dir->index, unit = 0;
    UWORD kind;
    char number_name[16];
    const char *name;
    PTY_PAIR *pair = NULL;
    ULONG index;
    int prefix = dir->flags & TOS_SEARCH ? 0 : sizeof(index);

    if (dir->fc.aux == DEV_PTS) {
        pair = pty_next(cursor);
        if (!pair) return ENMFIL;
        cursor = pty_number(pair);
        sprintf(number_name, "%u", cursor);
        name = number_name;
        kind = DEV_PTY;
    } else if (cursor < ARRAY_SIZE(characters)) {
        name = characters[cursor].name;
        kind = DEV_CON + cursor;
    } else if (cursor == ARRAY_SIZE(characters)) {
        name = "ptmx";
        kind = DEV_PTMX;
    } else if (cursor == ARRAY_SIZE(characters) + 1) {
        name = "pts";
        kind = DEV_PTS;
#if CONF_WITH_CUIS
    } else if (cursor == ARRAY_SIZE(characters) + 2) {
        name = "kbd";
        kind = DEV_KBD;
#endif
    } else {
#if CONF_WITH_XFS_BIO
        unit = cursor - DEV_FIXED_COUNT;
        while (unit < UNITSNUM && !block_unit(unit))
            unit++;
        if (unit == UNITSNUM) return ENMFIL;
        cursor = DEV_FIXED_COUNT + unit;
        sprintf(number_name, "disk%u", unit);
        name = number_name;
        kind = DEV_BLOCK;
#else
        return ENMFIL;
#endif
    }
    if (size <= prefix || strlen(name) >= (size_t)(size - prefix)) return ERANGE;
    if (pair) {
        LONG rc = slave_cookie(cookie, pair);

        if (rc < 0) return rc;
        index = 0x200 + cursor;
    } else {
        device_cookie(cookie, kind, unit);
        index = kind == DEV_BLOCK ? 0x100U + unit : kind + 1U;
    }
    if (prefix) memcpy(out, &index, sizeof(index));
    strcpy(out + prefix, name);
    dir->index = cursor + 1;
    return E_OK;
}

static long _cdecl device_label(fcookie *cookie, char *name, int size)
{
    (void)cookie;
    return strlcpy(name, "dev", size) < (size_t)size ? E_OK : ERANGE;
}

static const struct ptos_xfs_extensions devfs_extensions = {
    .version = PTOS_XFS_EXT_VERSION, .size = sizeof(devfs_extensions),
    .flags = PTOS_XFS_NATIVE_OPEN | PTOS_XFS_STREAM_IO |
             PTOS_XFS_CONCURRENT_IO | PTOS_XFS_DIR_INDEX,
    .clone_dir = device_clone, .ready = device_ready_now, .ready_at = device_ready,
    .ioctl_spec = device_ioctl_spec, .ioctl = device_ioctl,
    .user_transfer = device_user_transfer
};

void devfs_init(void)
{
    if (devfs_mount.driver) return;
    devfs_driver = (FILESYS){
        .root = device_root, .lookup = device_lookup, .getdev = device_getdev,
        .getxattr = device_stat, .opendir = device_opendir, .readdir = device_readdir,
        .rewinddir = device_rewind, .closedir = device_closedir, .readlabel = device_label,
        .release = device_release, .dupcookie = device_duplicate
    };
    if (ptos_xfs_prepare_mount(&devfs_mount, &devfs_driver, &devfs_extensions) == E_OK)
        (void)volumefs_register_mount(&devfs_volume, &devfs_mount, VOLUMEFS_DRIVE);
}
