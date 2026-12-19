/* Fault injection through the production resolver and disk guards (#944). */
#include <stdio.h>
#include <stdlib.h>
#include "emutos.h"
#include "string.h"
#include "fs.h"
#include "xfs.h"
#include "rootfs.h"
#include "proc.h"
#include "bdosstub.h"
#include "gemerror.h"
#include "fs_close.h"
#undef assert
#include <assert.h>

/* The disk-error continuation is per-CPU state behind fs_error.h's macros. */
static FS_ERROR_STATE fixture_error;
FS_ERROR_STATE *fs_error_current(void) { return &fixture_error; }
WORD bootdev = 2;
static PD parent;
PD *run = &parent;
UBYTE *kproc_curdrive(PD *process) { return &process->p_curdrv; }

static const char config[] = "[binfmt.test]\nmagic=601a\ninterpreter=A:/INTERP.TOS\n";
static const UBYTE foreign[] = "\x60\x1apayload", native[] = "\177ELFpayload";
static const UBYTE shebang[] = "#!A:\\INTERP.TOS\n";
static struct { XFS_FILE description; const UBYTE *data; long size, at; int kind; BOOL open; } files[16];
static int allocations, handles, interpreter_opens, source_opens, scenario;
static int allocation_fail_after = -1;
static BOOL interrupted, changed;
enum { NORMAL, CLOSE_PROBE, CLOSE_PREFIX, MEDIA_LOOKUP, READ_THEN_CLOSE, CLOSE_FORMAT, CWD_ERROR };

static void disk_error(long code, int drive)
{
    errcode = rwerr = code; errdrv = drive;
    longjmp(errbuf, 1);
}

void mark_bcbs_invalid(int drive)
{
    assert(drive >= 0 && drive < 26);
}

void *kalloc(ULONG size)
{
    void *p;
    if (allocation_fail_after == 0) return NULL;
    if (allocation_fail_after > 0) allocation_fail_after--;
    p = calloc(1, size);
    assert(p); allocations++;
    return p;
}

void kfree(void *p)
{
    if (p) { assert(allocations > 0); allocations--; free(p); }
}

int kcprintf(const char *format, ...)
{
    (void)format;
    return 0;
}


LONG elf_pgmhdrld(PGM_FILE handle, PGM_REQUIREMENTS *header, BOOL *foreign_format)
{
    (void)handle; (void)foreign_format;
    memset(header, 0, sizeof(*header));
    return 0;
}

static long open_fixture(const char *path, WORD mode)
{
    const UBYTE *data;
    long size;
    int h, kind;
    assert(mode == 0);
    if (!strcmp(path, "C:\\PTOS.INI")) { data = (const UBYTE *)config; size = sizeof(config) - 1; kind = 0; }
    else if (!strcmp(path, "C:\\APP.TOS") || !strcmp(path, "APP.TOS") ||
             !strcmp(path, "\\APP.TOS") || !strcmp(path, "D:APP.TOS") || !strcmp(path, "D:\\APP.TOS")) {
        data = foreign; size = sizeof(foreign) - 1; kind = 1; source_opens++;
    } else if (!strcmp(path, "C:\\NOOPT.SHE")) {
        data = shebang; size = sizeof(shebang) - 1; kind = 1; source_opens++;
    } else if (!strcmp(path, "A:\\INTERP.TOS")) {
        interpreter_opens++;
        if (scenario == MEDIA_LOOKUP && !changed) disk_error(E_CHNG, 0);
        data = native; size = sizeof(native) - 1; kind = 2;
    } else return EFILNF;
    for (h = 6; h < 16 && files[h].open; h++);
    assert(h < 16);
    files[h].data = data; files[h].size = size; files[h].at = 0;
    files[h].kind = kind; files[h].open = TRUE; handles++;
    return h;
}

long xopen_bounded(const char *path, WORD mode, LONG max_fd)
{
    assert(max_fd == INT32_MAX);
    return open_fixture(path, mode);
}

LONG xfs_open_boot_config(WORD device, BOOL physical)
{
    assert(device == 2);
    assert(!physical);
    return open_fixture("C:\\PTOS.INI", RO_MODE);
}

LONG xfs_open_program(const char *path, XFS_FILE **out)
{
    long h = open_fixture(path, RO_MODE);
    if (h < 0) return h;
    *out = &files[h].description;
    return E_OK;
}

static WORD fixture_handle(const XFS_FILE *file)
{
    WORD h;
    for (h = 6; h < 16; h++)
        if (file == &files[h].description && files[h].open) return h;
    abort();
}

LONG xfs_read_at(const XFS_FILE *file, ULONG offset, void *buffer, LONG size)
{
    WORD h = fixture_handle(file);
    files[h].at = offset;
    return xread(h, size, buffer);
}

long xread(WORD handle, long size, void *buffer)
{
    return xread_fd(handle, size, buffer);
}

long xread_fd(PROCESS_FD handle, long size, void *buffer)
{
    long n;
    assert(handle >= 6 && handle < 16 && files[handle].open);
    if (scenario == READ_THEN_CLOSE && files[handle].kind == 2 && !interrupted) {
        interrupted = TRUE;
        disk_error(EREADF, 0);
    }
    n = files[handle].size - files[handle].at;
    if (n > size) n = size;
    memcpy(buffer, files[handle].data + files[handle].at, n);
    files[handle].at += n;
    return n;
}

/* Model of the bounded close in bdos/fsclose.c: up to BLKDEVNUM+1
 * attempts while a hard error
 * interrupts the close before the handle is released. The first result and
 * the first hard error are reported, as kdos_fclose_error() relies on. */
LONG fs_close_bounded(WORD handle, BOOL dispose, FS_CLOSE_REPORT *out)
{
    LONG first = 0;
    UWORD tries;
    (void)dispose;
    memset(out, 0, sizeof(*out));
    for (tries = 0; tries <= BLKDEVNUM; tries++) {
        FS_ERROR_SCOPE saved;
        volatile BOOL returned = FALSE;
        LONG result;
        fs_error_scope_save(saved);
        if (setjmp(errbuf)) {
            result = errcode;
            out->disk_error = TRUE; out->drive = errdrv; out->rw = rwerr;
            if (!tries) {
                out->first_disk_error = TRUE; out->first_drive = errdrv; out->first_rw = rwerr;
            }
            mark_bcbs_invalid(errdrv);
        } else {
            result = xclose(handle);
            returned = TRUE;
        }
        fs_error_scope_restore(saved);
        if (!tries) first = result;
        if (returned) { out->disposition = FS_CLOSE_CONSUMED; break; }
    }
    out->error = first;
    return first;
}

BOOL process_files_managed(PD *pd)
{
    return pd == &parent;
}

LONG process_files_close(PD *pd, PROCESS_FD descriptor, BOOL dispose,
                         FS_CLOSE_REPORT *out)
{
    assert(pd == &parent && descriptor <= INT16_MAX);
    return fs_close_bounded((WORD)descriptor, dispose, out);
}

long xclose(WORD handle)
{
    assert(handle >= 6 && handle < 16 && files[handle].open);
    files[handle].open = FALSE;
    handles--;
    return E_OK;
}

LONG xfs_close_file(XFS_FILE *file)
{
    WORD h = fixture_handle(file);
    int kind = files[h].kind;
    xclose(h);  /* A final XFS close consumes the description even on error. */
    if (kind == 1 && ((scenario == CLOSE_PROBE && source_opens == 1) ||
                      (scenario == CLOSE_PREFIX && source_opens == 2)))
        return EREADF;
    if (scenario == READ_THEN_CLOSE && kind == 2 && interrupted) return E_CHNG;
    return scenario == CLOSE_FORMAT && kind == 1 ? EPLFMT : E_OK;
}

long xlseek(LONG offset, WORD handle, WORD mode)
{
    assert(mode == 0 && handle >= 6 && handle < 16 && files[handle].open);
    files[handle].at = offset;
    return offset;
}

long xgetdir(char *out, WORD drive)
{
    assert(drive == 3 || drive == 4);
    if (scenario == CWD_ERROR) disk_error(E_CHNG, drive - 1);
    strcpy(out, "\\SUB");
    return E_OK;
}

static void reset(int kind)
{
    assert(!allocations && !handles);
    scenario = kind; interrupted = changed = FALSE;
    interpreter_opens = source_opens = 0;
    errcode = rwerr = 0; errdrv = -1;
}

static LONG load_file(const char *name, BOOL qualify, const char *expected)
{
    static char child_environment[BINFMT_ENV];
    BINFMT_LAUNCH launch;
    PGM_REQUIREMENTS header;
    PGM_FILE handle;
    LONG rc = binfmt_load_header((char *)name, "", "X=1\0", &header, &handle, &launch, qualify, NULL);
    if (!rc) {
        char *path = child_environment + (launch.path - launch.environment);
        memcpy(child_environment, launch.environment, sizeof(child_environment));
        binfmt_release_environment(&launch);
        assert(!strcmp(path, "A:\\INTERP.TOS") && launch.tail && !launch.environment);
        assert(!strcmp(launch.tail + 1, expected));
        assert(xfs_close_file(handle) == 0);
    }
    binfmt_release(&launch);
    return rc;
}

static LONG load(void)
{
    return load_file("C:\\APP.TOS", FALSE, "C:\\APP.TOS");
}

static void failure(int kind, long code, int drive, int opens)
{
    reset(kind);
    if (!setjmp(errbuf)) {
        if (kind == CWD_ERROR) (void)load_file("APP.TOS", TRUE, "C:\\SUB\\APP.TOS");
        else (void)load();
        assert(!"disk error must reach the enclosing GEMDOS recovery");
    }
    assert(errcode == code && rwerr == code && errdrv == drive);
    assert(!allocations && !handles && interpreter_opens == opens);
}

static void rewrite_failure(void)
{
    BINFMT_LAUNCH launch;
    PGM_REQUIREMENTS header;
    PGM_FILE handle;
    int i;

    reset(NORMAL);
    assert(binfmt_load_header("C:\\APP.TOS", "\005'oops", "X=1\0",
                              &header, &handle, &launch, FALSE, NULL) == EINVAL);
    assert(interpreter_opens == 1 && !handles && !allocations);
    assert(!launch.path && !launch.tail && !launch.environment);
    for (i = 0; i < 3; i++) {
        reset(NORMAL);
        allocation_fail_after = i;
        assert(load() == ENSMEM);
        assert(interpreter_opens == (i != 0) && !handles && !allocations);
    }
    allocation_fail_after = -1;
}

static void redirect_vectors(void)
{
    static const char *const names[] = {"C:\\APP.TOS", "C:\\NOOPT.SHE"};
    static const char *const argv[] = {"chosen zero", "", "two words", NULL};
    static const char *const envp[] = {"X=1", "", NULL};
    const DL_START_VECTORS input = {.argv = argv, .envp = envp, .argc = 3, .envc = 2};
    BINFMT_LAUNCH launch;
    PGM_REQUIREMENTS header;
    PGM_FILE handle;
    unsigned int i;

    for (i = 0; i < sizeof(names)/sizeof(names[0]); i++) {
        reset(NORMAL);
        assert(binfmt_load_header((char *)names[i], NULL, NULL, &header,
                                  &handle, &launch, FALSE, &input) == 0);
        assert(!launch.environment && !launch.tail && !launch.path);
        assert(launch.vectors.argc == 4 && !launch.vectors.argv[4]);
        assert(!strcmp(launch.vectors.argv[0], "A:\\INTERP.TOS"));
        assert(!strcmp(launch.vectors.argv[1], names[i]));
        assert(launch.vectors.argv[2] == argv[1] && launch.vectors.argv[3] == argv[2]);
        assert(launch.vectors.envp == envp && launch.vectors.envc == 2);
        assert(launch.vectors.original == &input);
        assert(xfs_close_file(handle) == 0);
        binfmt_release(&launch);
        assert(!launch.vectors.argv && !allocations && !handles);
    }
}

int main(void)
{
    parent.p_curdrv = 2;
    binfmt_boot_init(bootdev,FALSE);
    reset(NORMAL);
    assert(load() == 0 && interpreter_opens == 1 && !allocations && !handles);
    reset(CLOSE_PROBE);
    assert(load() == EREADF && !interpreter_opens && !allocations && !handles);
    reset(CLOSE_PREFIX);
    assert(load() == EREADF && !interpreter_opens && !allocations && !handles);
    failure(READ_THEN_CLOSE, EREADF, 0, 1);
    reset(CLOSE_FORMAT);
    assert(load() == EPLFMT && !interpreter_opens && !allocations && !handles);
    failure(MEDIA_LOOKUP, E_CHNG, 0, 1);
    /* osif() remounts the failing drive before restarting the syscall. */
    changed = TRUE;
    assert(load() == 0 && interpreter_opens == 2 && !allocations && !handles);
    reset(NORMAL);
    assert(load_file("APP.TOS", TRUE, "C:\\SUB\\APP.TOS") == 0);
    assert(load_file("\\APP.TOS", TRUE, "C:\\APP.TOS") == 0);
    assert(load_file("D:APP.TOS", TRUE, "D:\\SUB\\APP.TOS") == 0);
    assert(load_file("D:\\APP.TOS", TRUE, "D:\\APP.TOS") == 0);
    assert(load_file("APP.TOS", FALSE, "APP.TOS") == 0);
    assert(!allocations && !handles);
    failure(CWD_ERROR, E_CHNG, 2, 0);
    rewrite_failure();
    redirect_vectors();
    puts("binfmt disk cleanup and media-change recovery: PASS");
    return 0;
}
