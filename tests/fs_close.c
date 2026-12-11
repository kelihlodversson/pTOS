/* Shared disk and driver model for hosted file-ownership tests. */
#include <stdio.h>
extern void abort(void) __attribute__((noreturn));
#include "emutos.h"
#include "fs.h"
#include "xfs.h"
#include "fs_close.h"
#include "console.h"
#include "mem.h"
#include "gemerror.h"
#include "string.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"close:%d: %s\n",__LINE__,#x); abort(); } } while (0)
FTAB sft[OPNFILES];
BCB *bufl[2];
PD owner;
PD *run=&owner;
#ifdef FS_ERROR_H
#if CONF_WITH_MULTITHREADING
static FS_ERROR_STATE fixture_error;
FS_ERROR_STATE *fs_error_current(void) { return &fixture_error; }
#else
FS_ERROR_STATE fs_legacy_error;
#endif
#else
jmp_buf errbuf;
long errcode,rwerr;
int errdrv;
#endif
static unsigned freed,flushes,invalidations,closes,releases;
static BOOL fail_disk,fail_disk_once,probe_busy,rebind_standard,retiring;
static LONG xfs_error,release_error;
static BOOL chain_fixture;
#ifdef FS_SYNC_FIXTURE
static LONG sync_disk_error;
#endif
static CLNO cluster_chain[4];
static OFD file;
static BCB buffer;
static DMD media;
void panic(const char *format, ...) { fprintf(stderr,"panic: %s\n",format); abort(); }
BOOL kproc_file_references_allowed(PD *pd) { return pd!=&owner || !retiring; }
SBYTE *kproc_uft(PD *pd) { return pd->p_uft; }
SBYTE get_default_handle(int i) { (void)i; return -1; }
void kproc_file_owner_invalidate(FTAB *file_owner)
{
    WORD handle = fs_owner_legacy_handle(file_owner);
    int i;

    for (i = 0; i < NUMSTD; i++)
        if (owner.p_uft[i] == handle)
            owner.p_uft[i] = -1;
}
#if !defined(CLOSE_FIXTURE_CUSTOM_HEAP)
extern void *calloc(size_t count, size_t size);
extern void free(void *p);
void *kalloc(ULONG bytes) { return calloc(1, bytes); }
void kfree(void *p) { free(p); }
#endif
void mark_bcbs_invalid(int drive) {
#ifdef PROCESS_SEARCH_FIXTURE
    CHECK(drive==0 || drive==2);
#else
    CHECK(drive==0);
#endif
    invalidations++;
}
void xmfreblk(void *p) { CHECK(p==&file); freed++; }
void flush(BCB *b)
{
    CHECK(b==&buffer); flushes++;
#ifdef FS_SYNC_FIXTURE
    if (sync_disk_error) {
        b->b_bufdrv = -1; /* classic flush invalidates before calling the disk */
        errcode = rwerr = sync_disk_error;
        errdrv = 0;
        longjmp(errbuf, 1);
    }
#endif
    if (probe_busy) {
        FS_CLOSE_REPORT nested;
        CHECK(!fs_sft_accessible(0) && fs_sft_busy(0));
        if ((ULONG)sft[0].f_use>sft[0].f_cleanup_refs) {
            CHECK(fs_close_once(NUMSTD,FALSE,&nested)==EACCDN);
            CHECK(nested.disposition==FS_CLOSE_RETAINED);
        } else {
            CHECK(fs_close_once(NUMSTD,FALSE,&nested)==EIHNDL);
            CHECK(nested.disposition==FS_CLOSE_NOT_OWNED);
        }
    }
    if (fail_disk || fail_disk_once) { fail_disk_once=FALSE; errcode=EWRITF; errdrv=0; rwerr=EWRITF; longjmp(errbuf,1); }
    b->b_dirty=FALSE;
}
long ixlseek(OFD *fd,long n) { (void)fd;(void)n; abort(); }
long ixread(OFD *fd,long n,void *p) { (void)fd;(void)n;(void)p; abort(); }
long ixwrite(OFD *fd,long n,void *p) { (void)fd;(void)n;(void)p; abort(); }
CLNO getrealcl(CLNO n,DMD *d)
{ CHECK(chain_fixture && d==&media && (n==2 || n==3)); return cluster_chain[n]; }
void clfix(CLNO n,CLNO v,DMD *d)
{ CHECK(chain_fixture && d==&media && (n==2 || n==3) && v==FREECLUSTER);
  cluster_chain[n]=v; buffer.b_dirty=TRUE; buffer.b_dm=d; buffer.b_bufdrv=0; }
static XFS_FILE descriptions[2];

static long _cdecl driver_close(FILEPTR *fileptr, int pid)
{
    CHECK((fileptr == &descriptions[0].fp || fileptr == &descriptions[1].fp) &&
          fileptr->links == 0);
    (void)pid;
    closes++;
    return xfs_error;
}

static long _cdecl driver_release(fcookie *cookie)
{
    CHECK((cookie == &descriptions[0].fp.fc && owner.p_uft[0] != NUMSTD) ||
          (cookie == &descriptions[1].fp.fc && owner.p_uft[0] != NUMSTD + 1));
    releases++;
    if (rebind_standard) {
        CHECK(ixforce(0,NUMSTD+1,&owner)==E_OK);
        CHECK(owner.p_uft[0]==NUMSTD+1 && sft[1].f_use==2);
    }
    return release_error;
}

static FILESYS driver_fs = { .release = driver_release };
static DEVDRV driver_device = { .close = driver_close };
static struct ptos_xfs_extensions driver_extensions;

static void attach_xfs_file(FTAB *file_owner, unsigned index)
{
    XFS_FILE *description = &descriptions[index];

    memset(description, 0, sizeof(*description));
    description->fp.links = 1;
    description->fp.dev = &driver_device;
    description->fp.fc.fs = &driver_fs;
    description->extensions = &driver_extensions;
    file_owner->f_xfs = description;
}

static inline void bind_xfs_file(unsigned slot) { attach_xfs_file(&sft[slot], slot); }

#ifndef USE_PRODUCTION_XFS_IO
/* The close-owner fixture supplies native descriptions in static storage.
 * The direct DEVDRV/FILESYS close is also tested in the standalone XFS test. */
BOOL xfs_hold_file(XFS_FILE *description)
{
    CHECK(description->fp.links > 0 && description->fp.links < INT32_MAX);
    description->fp.links++;
    return TRUE;
}
LONG xfs_close_file(XFS_FILE *description)
{
    long rc, released;

    if (--description->fp.links)
        return E_OK;
    rc = description->fp.dev->close(&description->fp, 0);
    released = description->fp.fc.fs->release(&description->fp.fc);
    return rc < 0 ? rc : released;
}
LONG xfs_ready_at(const XFS_FILE *description, UWORD events, UQUAD *tick)
{
    (void)description;
    (void)events;
    (void)tick;
    CHECK(FALSE); /* This fixture's readiness assertions target FAT. */
    return EINVFN;
}
#endif

static inline void open_file(void)
{
    CHECK(fs_sft_claim(0));
    memset(&file,0,sizeof(file));
    file.o_dfd=&file.o_disk; file.o_disk.o_usecnt=1;
    file.o_refs=1;
    sft[0].f_ofd=&file; sft[0].f_own=&owner; sft[0].f_use=1;
    memset(&buffer,0,sizeof(buffer)); buffer.b_bufdrv=0; buffer.b_dirty=TRUE;
    bufl[0]=&buffer;
}
#if !defined(USE_PRODUCTION_XFS_IO)
/* This fixture supplies regular XFS files only. */
LONG xfs_fork_directory(const FS_HANDLE *handle, struct kproc *target, FS_FILE_REFERENCE *out)
{
    (void)handle; (void)target; (void)out;
    return E_OK;
}
#endif
#if !defined(OBSERVER_WITH_CLOSE_FIXTURE)
#include "process_files.h"

/* These backend fixtures operate on legacy SFT aliases. */
void __attribute__((weak)) kproc_files_shutdown(void) { }
LONG __attribute__((weak)) process_files_fdflags(PD *pd, PROCESS_FD fd, BOOL set, UQUAD arg)
{ (void)pd; (void)fd; (void)set; (void)arg; CHECK(0); return EIHNDL; }
BOOL __attribute__((weak)) process_files_managed(PD *pd) { (void)pd; return FALSE; }
LONG __attribute__((weak)) process_files_duplicate(PD *source, PROCESS_FD handle, PD *target, PROCESS_FD destination, PROCESS_FD max_fd)
{ (void)source; (void)handle; (void)target; (void)destination; (void)max_fd; CHECK(0); return EINVFN; }
LONG __attribute__((weak)) process_files_force_bios(PD *pd,PROCESS_FD descriptor,WORD bios)
{ (void)pd; (void)descriptor; (void)bios; CHECK(0); return EINVFN; }
LONG __attribute__((weak)) process_files_resolve(PD *pd, PROCESS_FD descriptor, FS_HANDLE *out)
{ (void)pd; (void)descriptor; (void)out; CHECK(0); return EINVFN; }
#endif
