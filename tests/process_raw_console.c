/* Exercise GEMDOS raw console routing with a simulated BIOS. */
#include <stdio.h>
#include <stdlib.h>
#include "emutos.h"
#include "asm.h"
#include "console.h"
#include "devfs.h"
#include "fs.h"
#include "gemerror.h"
#include "ksched.h"
#include "process_files.h"
#include "string.h"
#undef assert
#include <assert.h>

static PD caller;
PD *run = &caller;
FTAB sft[OPNFILES];
static BOOL managed = TRUE;
static WORD canonical_bios;
static WORD devfs_bios;
static FTAB opened_console;
static BOOL break_pending;
static int input = -1;
static unsigned outputs;
static WORD output_device;

LONG process_files_bind_bios(PD *pd, PROCESS_FD fd, WORD bios)
{
    (void)pd;
    (void)fd;
    (void)bios;
    assert(!"unmanaged console initialization must use the legacy table");
    return EIHNDL;
}

void panic(const char *format, ...)
{
    (void)format;
    abort();
}

void bzero(void *p, size_t size) { memset(p, 0, size); }

BOOL process_files_managed(PD *pd)
{
    assert(pd == run);
    return managed;
}

SBYTE *kproc_uft(PD *pd) { return pd->p_uft; }

LONG fs_handle_lookup(PROCESS_FD fd, FS_HANDLE *out)
{
    assert(fd == 0 || fd == 1);
    *out = (FS_HANDLE){0};
    out->bios = managed ? canonical_bios : caller.p_uft[fd];
    if (devfs_bios) out->slot = &opened_console;
    return E_OK;
}

WORD devfs_bios_handle(const struct xfs_file *file)
{
    assert(file == opened_console.f_xfs);
    return devfs_bios;
}

void ksched_console_break(void) { break_pending = TRUE; }
BOOL ksched_console_break_pending(void) { return break_pending; }

long kernel_trap(long call, long device, long byte, long fourth, long fifth)
{
    assert((call >> 32) == 13L);
    if ((UWORD)call == 1) {
        assert(device == 2);
        return input >= 0 ? -1 : 0;
    }
    if ((UWORD)call == 2) {
        int key = input;

        assert(device == 2 && key >= 0);
        input = -1;
        return key;
    }
    assert(call == ((13L << 32) | 3) && byte == 'A' && fourth == 0 && fifth == 0);
    outputs++;
    output_device = device;
    return 0;
}

int main(void)
{
    managed = FALSE;
    stdhdl_init();
    managed = TRUE;

    /* A redirected file has no numeric BIOS handle or legacy mirror. */
    assert(xrawio('A') == 0 && xrawio(0xff) == 0 && outputs == 0);
    canonical_bios = -1;
    assert(xrawio('A') == 0 && outputs == 1 && output_device == 2);

#if CONF_WITH_VOLUMEFS
    canonical_bios = 0;
    devfs_bios = H_Console;
    opened_console.f_open_mode = RW_MODE;
    input = 0x1261;
    assert(xrawcin() == 0x1261 && outputs == 1);
    assert(xrawio(0xff) == 0 && outputs == 1);
    assert(xrawio('A') == 0 && outputs == 2 && output_device == 2);
    assert(xconws("A") == 0 && outputs == 3 && output_device == 2);
    opened_console.f_open_mode = RO_MODE;
    assert(xrawio('A') == EACCDN && outputs == 3);
    opened_console.f_open_mode = WO_MODE;
    input = 0x1261;
    assert(xrawio(0xff) == EACCDN && input == 0x1261);
    input = -1;
    devfs_bios = 0;
#endif

    managed = FALSE;
    caller.p_uft[1] = -2;
    {
        unsigned previous = outputs;
        char line[8];

        assert(xrawio('A') == 0 && outputs == previous + 1 && output_device == 1);
        input = 3;
        assert(cgets(2, sizeof(line), line) == EINTR && break_pending && input == -1);
        break_pending = FALSE;
        input = 3;
        assert(!tabout(2, '\t') && break_pending && input == -1 && outputs == previous + 1);
    }
    puts("Raw BIOS console routing and interrupted cooked I/O: PASS");
    return 0;
}
