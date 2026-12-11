/* Exercise GEMDOS raw console routing with a simulated BIOS. */
#include <stdio.h>
#include "emutos.h"
#include "asm.h"
#include "console.h"
#include "fs.h"
#include "gemerror.h"
#include "process_files.h"
#undef assert
#include <assert.h>

static PD caller;
PD *run = &caller;
static BOOL managed = TRUE;
static WORD canonical_bios;
static unsigned outputs;
static WORD output_device;

BOOL process_files_managed(PD *pd)
{
    assert(pd == run);
    return managed;
}

SBYTE *kproc_uft(PD *pd) { return pd->p_uft; }

LONG fs_handle_lookup(PROCESS_FD fd, FS_HANDLE *out)
{
    assert(fd == 0 || fd == 1);
    out->bios = canonical_bios;
    return E_OK;
}

long kernel_trap(long call, long device, long byte, long fourth, long fifth)
{
    assert(call == ((13L << 32) | 3) && byte == 'A' && fourth == 0 && fifth == 0);
    outputs++;
    output_device = device;
    return 0;
}

int main(void)
{
    /* A redirected file has no numeric BIOS handle or legacy mirror. */
    assert(xrawio('A') == 0 && xrawio(0xff) == 0 && outputs == 0);
    canonical_bios = -1;
    assert(xrawio('A') == 0 && outputs == 1 && output_device == 2);

    managed = FALSE;
    caller.p_uft[1] = -2;
    assert(xrawio('A') == 0 && outputs == 2 && output_device == 1);
    puts("Raw console uses canonical BIOS bindings and ignores file mirrors: PASS");
    return 0;
}
