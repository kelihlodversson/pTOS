/* Shared GEM frame colours on the boot volume. Each of the two files holds
 * one complete generation. The older file is replaced under a MiNT share
 * lock so readers see one palette and a failed write preserves its fallback. */
#include "window_settings.h"
#include "frame_colours.h"
#include "gemerror.h"
#include "transport.h"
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
#define VOLATILE_DEFAULTS 63 /* Existing CUIS storage, used on unwritable boot media. */
#define RECORD_BYTES (8 + 4 * NUM_ELEM + 4)

typedef struct {
    AES_WINDOW_COLOURS colours;
    ULONG generation;
} SETTINGS_RECORD;

static LONG gemdos(ULONG function, UQUAD a, UQUAD b, UQUAD c)
{
    return (LONG)aes_gemdos_call(function, a, b, c);
}

static LONG boot_drive(void)
{
    LONG drive = gemdos(0x154, S_GETWVAL, BOOT_DRIVE_WORD, 0);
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
    fd = gemdos(0x3d, (uintptr_t)path, 0, 0);
    if (fd == EFILNF) return E_OK;
    if (fd < 0) return fd;
    result = gemdos(0x3f, fd, sizeof(data), (uintptr_t)data);
    closed = gemdos(0x3e, fd, 0, 0);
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
        fd = gemdos(0x3d, (uintptr_t)path, mode, 0);
        if (fd >= 0) {
            LONG flags = gemdos(0x104, fd, 0, F_GETFD);
            /* A provider can implement classic Fopen by ignoring its
             * high bits. A lock needs the native sharing/open policy. */
            if (flags == FD_PRIVATE) return fd;
            (void)gemdos(0x3e, fd, 0, 0);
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
    fd = gemdos(0x3c, (uintptr_t)path, 0, 0);
    if (fd < 0) return fd;
    result = gemdos(0x40, fd, sizeof(data), (uintptr_t)data);
    closed = gemdos(0x3e, fd, 0, 0);
    if (result >= 0) result = result == sizeof(data) ? closed : EWRITF;
    if (!result) result = gemdos(0x103, lock, 0, 0);
    if (result < 0) (void)gemdos(0x41, (uintptr_t)path, 0, 0);
    return result;
}

static BOOL volatile_only(LONG io_error)
{
    return io_error == EWRPRO || io_error == EDRVNR || io_error == EDRIVE || io_error == EINVFN;
}

static LONG overlay_volatile(AES_WINDOW_COLOURS *colours)
{
    LONG value;
    WORD i;

    for (i = 0; i < NUM_ELEM; i++) {
        value = cuis_call6(CUIS_SETTING, i, 0, 0, 0, 0, 0);
        if (value >= 0) colours->top[i] = (WORD)value;
        else if (value != EFILNF) return value;
        value = cuis_call6(CUIS_SETTING, NUM_ELEM + i, 0, 0, 0, 0, 0);
        if (value >= 0) colours->bottom[i] = (WORD)value;
        else if (value != EFILNF) return value;
    }
    return E_OK;
}

LONG aes_window_defaults_load(AES_WINDOW_COLOURS *colours)
{
    SETTINGS_RECORD record;
    WORD slot;
    LONG drive = boot_drive(), result = drive, lock, closed;
    LONG fallback = cuis_call6(CUIS_SETTING, VOLATILE_DEFAULTS, 0, 0, 0, 0, 0);

    if (fallback < 0 && fallback != EFILNF) return fallback;
    if (drive >= 0) {
        lock = settings_lock(drive, FALSE);
        /* Self-validating records also allow readers to use a complete
         * generation while a writer holds the share or the share is absent. */
        result = lock >= 0 || lock == EFILNF || lock == EINVFN || lock == EACCDN ?
            newest_record(drive, &record, &slot) : lock;
        if (lock >= 0) {
            closed = gemdos(0x3e, lock, 0, 0);
            if (!result) result = closed;
        }
    }
    if (volatile_only(result)) {
        memcpy(record.colours.top, aes_top_colours, sizeof(record.colours.top));
        memcpy(record.colours.bottom, aes_bottom_colours, sizeof(record.colours.bottom));
        result = E_OK;
    }
    if (!result && fallback >= 0) result = overlay_volatile(&record.colours);
    if (!result) *colours = record.colours;
    return result;
}

LONG aes_window_defaults_set(WORD gadget, WORD top, WORD bottom)
{
    SETTINGS_RECORD record;
    WORD slot;
    LONG result, drive, lock, closed;
    LONG fallback = cuis_call6(CUIS_SETTING, VOLATILE_DEFAULTS, 0, 0, 0, 0, 0);

    if (fallback < 0 && fallback != EFILNF) return fallback;
    if (fallback == EFILNF) {
        drive = boot_drive();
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
            closed = gemdos(0x3e, lock, 0, 0);
            if (!result) result = closed;
        }
        if (!volatile_only(result)) return result;
        /* Once needed, the volatile overlay remains in use for this boot. */
        result = cuis_call6(CUIS_SETTING, VOLATILE_DEFAULTS, 1, 0, 0, 1, 0);
        if (result) return result;
    }
    return cuis_call6(CUIS_SETTING, gadget, (UWORD)top, NUM_ELEM + gadget, (UWORD)bottom,
                      (top != -1 ? 1 : 0) | (bottom != -1 ? 2 : 0), 0);
}
