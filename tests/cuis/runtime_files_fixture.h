/* Host stand-in for the GEMDOS file operations used by libaes runtime state. */
#include "runtime_state.h"

static UBYTE runtime_data[4][AES_STATE_LIMIT];
static LONG runtime_size[4];
static LONG runtime_slot = -1, runtime_pos, runtime_calls, runtime_writes;
static BOOL runtime_fail_open, runtime_fail_read, runtime_fail_write, runtime_fail_seek, runtime_fail_close;
#define RUNTIME_FD 91

static LONG runtime_file_call(ULONG fn, UQUAD a, UQUAD b, UQUAD c)
{
    static const char *const paths[] = { AES_SHELL_FILE, AES_DEFAULT_FILE, AES_SCRAP_FILE, AES_COLOUR_FILE };
    LONG slot, count;

    if (fn == GEMDOS_DCNTL && a == GEMDOS_FS_INFO && b >= 0x10000 &&
        !__builtin_strcmp((const char *)(uintptr_t)b,AES_RAM_DIR)) {
        GEMDOS_FS_INFORMATION *info = (GEMDOS_FS_INFORMATION *)(uintptr_t)c;
        runtime_calls++;
        info->type = GEMDOS_FS_RAMFS;
        return E_OK;
    }
    if (fn == 0x3d) {
        if (a < 0x10000) return EIMBA;
        for (slot = 0; slot < (LONG)ARRAY_SIZE(paths); slot++)
            if (!__builtin_strcmp((const char *)(uintptr_t)a,paths[slot])) break;
        if (slot == ARRAY_SIZE(paths)) return EINVFN;
        runtime_calls++;
        if (runtime_fail_open || runtime_slot >= 0) return EACCDN;
        if (b != 0x20a0 && b != 0x2292) return EINVAL;
        if (!runtime_size[slot] && !(b & 0x200)) return EFILNF;
        runtime_slot = slot;
        runtime_pos = 0;
        return RUNTIME_FD;
    }
    if (runtime_slot < 0 || (fn == 0x42 ? b : a) != RUNTIME_FD) return EINVFN;
    runtime_calls++;
    slot = runtime_slot;
    if (fn == 0x3e) {
        runtime_slot = -1;
        return runtime_fail_close ? EACCDN : E_OK;
    }
    if (fn == 0x42) {
        if (runtime_fail_seek) return EACCDN;
        if (a || (c != 0 && c != 2)) return EINVAL;
        runtime_pos = c ? runtime_size[slot] : 0;
        return runtime_pos;
    }
    if (b > sizeof(runtime_data[slot])) return ERANGE;
    count = b;
    if (fn == 0x3f) {
        LONG available = runtime_size[slot] - runtime_pos;
        if (count > available) count = available;
        __builtin_memcpy((void *)(uintptr_t)c,runtime_data[slot] + runtime_pos,count);
        runtime_pos += count;
        return runtime_fail_read ? EIMBA : count;
    }
    if (fn == 0x40) {
        if (runtime_fail_write) return EIMBA;
        __builtin_memcpy(runtime_data[slot] + runtime_pos,(const void *)(uintptr_t)c,count);
        runtime_pos += count;
        if (runtime_pos > runtime_size[slot]) runtime_size[slot] = runtime_pos;
        runtime_writes++;
        return count;
    }
    return EINVFN;
}
