/* Shared GEM frame colours on the system volume. Each of the two files holds
 * one complete generation. The older file is replaced under a MiNT share
 * lock so readers see one palette and a failed write preserves its fallback. */
#include "window_settings.h"
#include "native_fd_abi.h"
#include "frame_colours.h"
#include "gemerror.h"
#include "rootfs.h"
#include "runtime_state.h"
#include "string.h"

#define BOOT_DRIVE_WORD 0x446
#define S_GETWVAL 0x000b
#define FOPEN_READ_LOCK  0x20 /* MiNT read-only, deny writers */
#define FOPEN_WRITE_LOCK 0x12 /* MiNT read/write, deny all other opens */
#define FOPEN_CREATE 0x0200   /* MiNT O_CREAT, without truncation */
#define FOPEN_NO_INHERIT 0x2080 /* FO_CLOFORK | MiNT O_NOINHERIT */
#define F_GETFD 1
#define FD_PRIVATE 3          /* FD_CLOEXEC | FD_CLOFORK */
#define SETTINGS_TRIES 32
#define RECORD_BYTES (8 + 4 * NUM_ELEM + 4)

typedef struct {
    AES_WINDOW_COLOURS colours;
    ULONG generation;
} SETTINGS_RECORD;

typedef struct {
    ULONG top_set, bottom_set;
    AES_WINDOW_COLOURS colours;
} VOLATILE_COLOURS;

static LONG gemdos(ULONG function, UQUAD a, UQUAD b, UQUAD c)
{
    return (LONG)aes_gemdos_call(function, a, b, c);
}

static LONG settings_drive(void)
{
    LONG drive;

    if (rootfs_visible(gemdos(0x0e, -1, 0, 0))) return ROOTFS_DRIVE;
    drive = gemdos(0x154, S_GETWVAL, BOOT_DRIVE_WORD, 0);
    if (drive < 0) return drive;
    return drive < 26 ? drive : EDRIVE;
}

static ULONG get_ulong(const UBYTE *p)
{
    return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | ((ULONG)p[2] << 8) | p[3];
}

static void put_ulong(UBYTE *p, ULONG value)
{
    p[0] = value >> 24; p[1] = value >> 16; p[2] = value >> 8; p[3] = value;
}

static ULONG checksum(const UBYTE *p)
{
    ULONG crc = 0xffffffffUL;
    WORD i, bit;

    for (i = 0; i < RECORD_BYTES - 4; i++) {
        crc ^= p[i];
        for (bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320UL : 0);
    }
    return ~crc;
}

static void decode_words(WORD *words, const UBYTE *p)
{
    WORD i;
    for (i = 0; i < NUM_ELEM; i++, p += 2)
        words[i] = (WORD)(((UWORD)p[0] << 8) | p[1]);
}

static void encode_words(UBYTE *p, const WORD *words)
{
    WORD i;
    for (i = 0; i < NUM_ELEM; i++, p += 2) {
        p[0] = (UWORD)words[i] >> 8;
        p[1] = (UWORD)words[i];
    }
}

static void record_path(char path[], LONG drive, WORD slot)
{
    path[0] = 'A' + drive;
    path[8] = '0' + slot;
}

static LONG read_record(LONG drive, WORD slot, SETTINGS_RECORD *record)
{
    char path[] = "A:\\AESET0.DAT";
    UBYTE data[RECORD_BYTES + 1];
    LONG fd, result, closed;

    record->generation = 0;
    record_path(path, drive, slot);
    fd = gemdos(GEMDOS_FOPEN32, (uintptr_t)path, 0, 0);
    if (fd == EFILNF) return E_OK;
    if (fd < 0) return fd;
    result = gemdos(GEMDOS_FREAD32, fd, sizeof(data), (uintptr_t)data);
    closed = gemdos(GEMDOS_FCLOSE32, fd, 0, 0);
    if (result < 0) return result;
    if (closed < 0) return closed;
    if (result != RECORD_BYTES || memcmp(data, "AES1", 4) ||
        get_ulong(data + RECORD_BYTES - 4) != checksum(data)) return E_OK;
    record->generation = get_ulong(data + 4);
    decode_words(record->colours.top, data + 8);
    decode_words(record->colours.bottom, data + 8 + 2 * NUM_ELEM);
    return E_OK;
}

static LONG newest_record(LONG drive, SETTINGS_RECORD *record, WORD *slot)
{
    SETTINGS_RECORD second;
    LONG result = read_record(drive, 0, record);

    if (!result) result = read_record(drive, 1, &second);
    if (result) return result;
    *slot = 0;
    if (second.generation > record->generation) {
        *record = second;
        *slot = 1;
    }
    if (!record->generation) {
        memcpy(record->colours.top, aes_top_colours, sizeof(record->colours.top));
        memcpy(record->colours.bottom, aes_bottom_colours, sizeof(record->colours.bottom));
    }
    return E_OK;
}

static LONG settings_lock(LONG drive, BOOL write)
{
    char path[] = "A:\\AESET.LCK";
    UWORD mode = FOPEN_NO_INHERIT | (write ? FOPEN_WRITE_LOCK | FOPEN_CREATE : FOPEN_READ_LOCK);
    WORD tries;
    LONG fd;

    path[0] = 'A' + drive;
    for (tries = 0; tries < SETTINGS_TRIES; tries++) {
        fd = gemdos(GEMDOS_FOPEN32, (uintptr_t)path, mode, 0);
        if (fd >= 0) {
            LONG flags = gemdos(GEMDOS_FCNTL32, fd, 0, F_GETFD);
            /* A provider can implement classic Fopen by ignoring its
             * high bits. A lock needs the native sharing/open policy. */
            if (flags == FD_PRIVATE) return fd;
            (void)gemdos(GEMDOS_FCLOSE32, fd, 0, 0);
            return flags < 0 ? flags : EINVFN;
        }
        if (fd != EACCDN || !write || aes_process_call(0xff) != E_OK) return fd;
    }
    return EACCDN;
}

static LONG write_record(LONG drive, WORD slot, const SETTINGS_RECORD *record, LONG lock)
{
    char path[] = "A:\\AESET0.DAT";
    UBYTE data[RECORD_BYTES];
    LONG fd, result, closed;

    record_path(path, drive, slot);
    memcpy(data, "AES1", 4);
    put_ulong(data + 4, record->generation);
    encode_words(data + 8, record->colours.top);
    encode_words(data + 8 + 2 * NUM_ELEM, record->colours.bottom);
    put_ulong(data + RECORD_BYTES - 4, checksum(data));
    fd = gemdos(GEMDOS_FCREATE32, (uintptr_t)path, 0, 0);
    if (fd < 0) return fd;
    result = gemdos(GEMDOS_FWRITE32, fd, sizeof(data), (uintptr_t)data);
    closed = gemdos(GEMDOS_FCLOSE32, fd, 0, 0);
    if (result >= 0) result = result == sizeof(data) ? closed : EWRITF;
    if (!result) result = gemdos(GEMDOS_FSYNC32, lock, 0, 0);
    if (result < 0) (void)gemdos(0x41, (uintptr_t)path, 0, 0);
    return result;
}

static BOOL volatile_only(LONG io_error)
{
    return io_error == EWRPRO || io_error == EDRVNR || io_error == EDRIVE || io_error == EINVFN;
}

static void overlay_volatile(AES_WINDOW_COLOURS *colours, const VOLATILE_COLOURS *overlay)
{
    WORD i;

    for (i = 0; i < NUM_ELEM; i++) {
        if (overlay->top_set & (1UL << i)) colours->top[i] = overlay->colours.top[i];
        if (overlay->bottom_set & (1UL << i)) colours->bottom[i] = overlay->colours.bottom[i];
    }
}

static LONG read_volatile(VOLATILE_COLOURS *overlay)
{
    LONG size = aes_state_read(AES_COLOUR_FILE,overlay,sizeof(*overlay));

    if (volatile_only(size)) return 0;
    if (size <= 0) return size;
    return size == sizeof(*overlay) ? size : ERANGE;
}

static LONG update_volatile(WORD gadget, WORD top, WORD bottom)
{
    VOLATILE_COLOURS overlay = {0};
    LONG fd = aes_state_open(AES_COLOUR_FILE,TRUE), size, result;

    if (fd < 0) return fd;
    size = aes_state_read_file(fd,&overlay,sizeof(overlay));
    if (size < 0 || (size && size != sizeof(overlay)))
        return aes_state_close(fd,size < 0 ? size : ERANGE);
    if (top != -1) {
        overlay.top_set |= 1UL << gadget;
        overlay.colours.top[gadget] = top;
    }
    if (bottom != -1) {
        overlay.bottom_set |= 1UL << gadget;
        overlay.colours.bottom[gadget] = bottom;
    }
    result = aes_state_write_file(fd,&overlay,sizeof(overlay));
    return aes_state_close(fd,result);
}

LONG aes_window_defaults_load(AES_WINDOW_COLOURS *colours)
{
    SETTINGS_RECORD record;
    VOLATILE_COLOURS overlay;
    WORD slot;
    LONG drive = settings_drive(), result = drive, lock, closed;
    LONG fallback = read_volatile(&overlay);

    if (fallback < 0) return fallback;
    if (drive >= 0) {
        lock = settings_lock(drive, FALSE);
        /* Self-validating records also allow readers to use a complete
         * generation while a writer holds the share or the share is absent. */
        result = lock >= 0 || lock == EFILNF || lock == EINVFN || lock == EACCDN ?
            newest_record(drive, &record, &slot) : lock;
        if (lock >= 0) {
            closed = gemdos(GEMDOS_FCLOSE32, lock, 0, 0);
            if (!result) result = closed;
        }
    }
    if (volatile_only(result)) {
        memcpy(record.colours.top, aes_top_colours, sizeof(record.colours.top));
        memcpy(record.colours.bottom, aes_bottom_colours, sizeof(record.colours.bottom));
        result = E_OK;
    }
    if (!result && fallback) overlay_volatile(&record.colours,&overlay);
    if (!result) *colours = record.colours;
    return result;
}

LONG aes_window_defaults_set(WORD gadget, WORD top, WORD bottom)
{
    SETTINGS_RECORD record;
    VOLATILE_COLOURS overlay;
    WORD slot;
    LONG result, drive, lock, closed;
    LONG fallback = read_volatile(&overlay);

    if (fallback < 0) return fallback;
    if (!fallback) {
        drive = settings_drive();
        lock = drive < 0 ? drive : settings_lock(drive, TRUE);
        result = lock;
        if (lock >= 0) {
            result = newest_record(drive, &record, &slot);
            if (!result && record.generation == 0xffffffffUL) result = ERANGE;
            if (!result) {
                if (top != -1) record.colours.top[gadget] = top;
                if (bottom != -1) record.colours.bottom[gadget] = bottom;
                record.generation++;
                result = write_record(drive, slot ^ 1, &record, lock);
            }
            closed = gemdos(GEMDOS_FCLOSE32, lock, 0, 0);
            if (!result) result = closed;
        }
        if (!volatile_only(result)) return result;
    }
    return update_volatile(gadget,top,bottom);
}
