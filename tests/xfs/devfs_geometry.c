/* Exercise devfs floppy geometry and reads against a simulated BIOS. */
#include <stdio.h>
#include <stdlib.h>
#include "../../fs/devfs.c"
#undef assert
#include <assert.h>

UNIT units[UNITSNUM];
BLKDEV blkdev[BLKDEVNUM];
DMD *drvtbl[BLKDEVNUM];
static BOOL bio_mounted, invalid_bpb;
static unsigned floppy_probes, sync_calls, boot_writes;

/* Other endpoints share the provider's table but cannot take part in this test. */
const DEVDRV pty_master_device = {0}, pty_slave_device = {0};
PTY_PAIR *pty_lookup(unsigned number) { (void)number; abort(); }
PTY_PAIR *pty_next(unsigned start) { (void)start; abort(); }
LONG pty_hold(PTY_PAIR *pair) { (void)pair; abort(); }
void pty_release(PTY_PAIR *pair) { (void)pair; abort(); }
long console_input_status(WORD device) { (void)device; abort(); }
long console_try_input(WORD device) { (void)device; abort(); }
long fs_read_physical_bios(WORD fd, long len, void *data) { (void)fd; (void)len; (void)data; abort(); }
long fs_write_physical_bios(WORD fd, long len, const void *data) { (void)fd; (void)len; (void)data; abort(); }
long pty_ready(const FILEPTR *file, UWORD events) { (void)file; (void)events; abort(); }
long _cdecl pty_ioctl_spec(const FILEPTR *file, UWORD cmd, XFS_IOCTL_SPEC *spec)
{ (void)file; (void)cmd; (void)spec; abort(); }
long _cdecl pty_ioctl(FILEPTR *file, UWORD cmd, void *data, ULONG size)
{ (void)file; (void)cmd; (void)data; (void)size; abort(); }
long _cdecl pty_user_transfer(FILEPTR *file, BOOL write, ULONG address, LONG len)
{ (void)file; (void)write; (void)address; (void)len; abort(); }
UQUAD fpoll_now(void) { abort(); }
void fpoll_notify(void) { abort(); }
LONG kproc_user_copy_begin(KPROC_USER_COPY *copy, VADDR address, ULONG len, BOOL write)
{ (void)copy; (void)address; (void)len; (void)write; abort(); }
BOOL kproc_user_copy_range(KPROC_USER_COPY *copy, ULONG offset, void *data, ULONG size)
{ (void)copy; (void)offset; (void)data; (void)size; abort(); }
void kproc_user_copy_end(KPROC_USER_COPY *copy) { (void)copy; abort(); }
LONG kproc_copy_from_user_checked(void *data, VADDR address, ULONG size)
{ (void)data; (void)address; (void)size; abort(); }
long kernel_trap(long call, long a, long b, long c, long d)
{ (void)call; (void)a; (void)b; (void)c; (void)d; abort(); }
LONG bcostat(WORD device) { (void)device; abort(); }

LONG xfs_bio_volume(WORD drive, BOOL probe, XFS_BIO_VOLUME *out)
{
    assert(drive == 0 && !probe);
    if (!blkdev[drive].size) return ESECNF;
    *out = (XFS_BIO_VOLUME){ .unit = drive, .sectors = blkdev[drive].size, .sector_size = 512,
                            .removable = TRUE };
    return E_OK;
}

LONG xfs_bio_raw_floppy_volume(WORD unit, XFS_BIO_VOLUME *out)
{
    assert(unit == 0 && !bio_mounted);
    floppy_probes++;
    blkdev[unit].mediachange = MEDIANOCHANGE;
    if (invalid_bpb) {
        *out = (XFS_BIO_VOLUME){ .unit = unit, .sectors = 1,
                                .sector_size = 512, .removable = TRUE };
        return E_OK;
    }
    blkdev[unit].size = 2880;
    return xfs_bio_volume(unit, FALSE, out);
}

LONG xfs_bio_media(WORD drive)
{
    assert(drive == 0);
    return blkdev[drive].mediachange;
}

LONG disk_mediach(UWORD unit) { (void)unit; abort(); }
BOOL xfs_bio_owns_drive(WORD drive) { assert(drive == 0); return bio_mounted; }
BOOL xfs_bio_owns_unit(UWORD unit) { assert(unit == 0); return bio_mounted; }
LONG fs_sync(void) { sync_calls++; return E_OK; }
BOOL pty_live(const PTY_PAIR *pair) { (void)pair; abort(); }
unsigned pty_number(const PTY_PAIR *pair) { (void)pair; abort(); }

LONG xfs_bio_raw_access(UWORD unit, ULONG sector, UWORD count, BOOL write)
{
    assert(unit == 0 && sector < 2880 && count == 1);
    if (write) assert(invalid_bpb && sector == 0);
    return E_OK;
}

LONG xfs_bio_transfer(const XFS_BIO_VOLUME *volume, BOOL write, ULONG sector,
                      UWORD count, void *data)
{
    UBYTE *bytes = data;
    ULONG i;

    assert(volume->unit == 0 && volume->sectors == (invalid_bpb ? 1 : 2880) && volume->sector_size == 512);
    assert(count == 1);
    if (write) {
        assert(invalid_bpb && sector == 0 && bytes[0] == 0 && bytes[511] == 0x55);
        boot_writes++;
        return E_OK;
    }
    for (i = 0; i < volume->sector_size; i++) bytes[i] = (UBYTE)(sector + i);
    return E_OK;
}

void *kalloc(ULONG size) { return malloc(size); }
void kfree(void *buffer) { free(buffer); }

int main(void)
{
    FILEPTR file = {0};
    DMD classic_media = {0};
    XATTR attr;
    char data[64];
    unsigned i;

    units[0].valid = 1;
    units[0].psshift = 9;
    units[0].features = UNIT_REMOVABLE;
    file.fc.aux = DEV_BLOCK;
    assert(device_stat(&file.fc, &attr) == E_OK && attr.size == 0);
    assert(block_open(&file) == E_OK && units[0].size == 0);
    assert(floppy_probes == 1);
    bio_mounted = TRUE;
    assert(block_open(&file) == E_OK && floppy_probes == 1);
    assert(device_stat(&file.fc, &attr) == E_OK && attr.size == 2880L * 512L);
    file.pos = block_seek(&file, -32, 2);
    assert(file.pos == 2880L * 512L - 32L);
    assert(block_read(&file, data, sizeof(data)) == 32);
    for (i = 0; i < 32; i++) assert((UBYTE)data[i] == (UBYTE)(2879 + 480 + i));

    bio_mounted = FALSE;
    units[0].drivemap = 1;
    drvtbl[0] = &classic_media;
    blkdev[0].mediachange = MEDIACHANGE;
    assert(block_open(&file) == E_OK && floppy_probes == 1);
    assert(block_read(&file, data, sizeof(data)) == E_CHNG && sync_calls == 0);
    /* Once the filesystem has accepted the current disk, a raw read syncs it. */
    blkdev[0].mediachange = MEDIANOCHANGE;
    assert(block_read(&file, data, sizeof(data)) == 32 && sync_calls == 1);

    drvtbl[0] = NULL;
    invalid_bpb = TRUE;
    assert(block_open(&file) == E_OK && floppy_probes == 2);
    assert(device_stat(&file.fc, &attr) == E_OK && attr.size == 512);
    file.pos = block_seek(&file, -32, 2);
    assert(file.pos == 512 - 32);
    assert(block_read(&file, data, sizeof(data)) == 32);
    for (i = 0; i < 32; i++) assert((UBYTE)data[i] == (UBYTE)(480 + i));
    file.pos = 511;
    data[0] = 0x55;
    assert(block_write(&file, data, 2) == 1 && boot_writes == 1);
    file.pos = 512;
    assert(block_write(&file, data, 1) == ENOSPC && boot_writes == 1);
    puts("Devfs floppy geometry, mounted media changes and raw reads: PASS");
    return 0;
}
