/* Exact file reference ownership across close errors and PROCESS retirement.
 * Cooperative owner admission only; this is not an SMP lock or retry daemon. */
#include "emutos.h"
#include "fs.h"
#include "xfs.h"
#include "fs_close.h"
#include "gemerror.h"
#include "bdosstub.h"
#include "biosext.h"
#include "console.h"
#include "kproc.h"
#include "string.h"
#if CONF_WITH_PROCESS_FILES
#include "process_files.h"
#include "kheap.h"
#endif

static UQUAD last_incarnation;
#if CONF_WITH_X86_64_MEMTEST
static WORD test_exhaust_handle=-1;
static const FTAB *test_exhaust_owner;
void fs_close_test_exhaust(WORD handle) { test_exhaust_handle=handle; }
void fs_close_test_exhaust_owner(const FTAB *owner) { test_exhaust_owner=owner; }
#endif
static BOOL valid_slot(int n) { return n>=0 && n<OPNFILES; }

WORD fs_owner_legacy_handle(const FTAB *owner)
{
#if CONF_WITH_PROCESS_FILES
    if (owner->f_dynamic)
        return 0;
#endif
    return (WORD)(owner - sft + NUMSTD);
}

#if CONF_WITH_PROCESS_FILES
static FTAB *first_owner, *last_owner;
static PD native_file_owner;

FTAB *fs_owner_create(void)
{
    FTAB *owner;

    if (!run || !kproc_file_references_allowed(run) || last_incarnation == ~(UQUAD)0)
        return NULL;
    owner = kalloc(sizeof(*owner));
    if (!owner)
        return NULL;
    memset(owner, 0, sizeof(*owner));
    owner->f_incarnation = ++last_incarnation;
    owner->f_dynamic = TRUE;
    owner->f_own = &native_file_owner; /* authority remains in the binding */
    owner->f_use = 1;
    owner->f_prev = last_owner;
    if (last_owner)
        last_owner->f_next = owner;
    else
        first_owner = owner;
    last_owner = owner;
    return owner;
}

FTAB *fs_owner_first(void) { return first_owner; }
FTAB *fs_owner_next(const FTAB *owner) { return owner->f_next; }
UQUAD fs_owner_latest_incarnation(void) { return last_incarnation; }

static void reap_owner(FTAB *owner)
{
    if (!owner->f_dynamic || owner->f_use || owner->f_own || owner->f_storage_pins ||
        owner->f_close_busy || owner->f_io_busy)
        return;
    if (owner->f_prev)
        owner->f_prev->f_next = owner->f_next;
    else
        first_owner = owner->f_next;
    if (owner->f_next)
        owner->f_next->f_prev = owner->f_prev;
    else
        last_owner = owner->f_prev;
    kfree(owner);
}

void fs_owner_hold(FTAB *owner)
{
    if (owner->f_dynamic) {
        if (owner->f_storage_pins == UINT32_MAX)
            panic("file owner storage pins exhausted");
        owner->f_storage_pins++;
    }
}

void fs_owner_put(FTAB *owner)
{
    if (owner->f_dynamic) {
        if (!owner->f_storage_pins)
            panic("file owner storage pin underflow");
        owner->f_storage_pins--;
        reap_owner(owner);
    }
}

void fs_owner_discard(FTAB *owner)
{
    if (owner->f_use != 1 || owner->f_staged_refs || owner->f_cleanup_refs || owner->f_close_busy)
        panic("discarding a published file owner");
    owner->f_xfs = NULL;
    owner->f_own = NULL;
    owner->f_use = 0;
    reap_owner(owner);
}
#endif

BOOL fs_sft_busy(int n) { return valid_slot(n) && sft[n].f_close_busy; }

BOOL fs_owner_accessible(const FTAB *owner)
{
    return owner && owner->f_own && !owner->f_close_busy &&
        owner->f_use > 0 && (ULONG)owner->f_use > owner->f_cleanup_refs + owner->f_staged_refs;
}

BOOL fs_sft_accessible(int n)
{
    return valid_slot(n) && fs_owner_accessible(&sft[n]);
}
BOOL fs_sft_claim(int n)
{
    FTAB *f;
    if (!kproc_file_references_allowed(run) || !valid_slot(n) || last_incarnation==~(UQUAD)0) return FALSE;
    f=&sft[n];
    if (f->f_own || f->f_use || f->f_close_busy || f->f_cleanup_refs || f->f_staged_refs) return FALSE;
    if (f->f_io_busy) return FALSE;
    f->f_incarnation=++last_incarnation;
#if CONF_WITH_PROCESS_FILES
    f->f_process_private = FALSE;
#endif
    f->f_cleanup_issued=f->f_cleanup_consumed=f->f_cleanup_invalid_from=0;
    f->f_cleanup_first_error=f->f_cleanup_last_error=0;
    f->f_cleanup_state=0; f->f_close_cleanup=FALSE; f->f_close_staged=FALSE;
    return TRUE;
}
void fs_sft_invalidated(int n)
{
    FTAB *f=&sft[n];
    if (f->f_close_busy) panic("filesystem: invalidation during active close");
    if (f->f_io_busy) panic("filesystem: invalidation during active driver I/O");
    /* The filesystem's normal media-invalidation path owns disposal of the
     * handle group. It is not a forced free by the cleanup service. */
    /* Do this before the filesystem makes the numeric slot reusable. Never
     * let a retired alias close a replacement incarnation during PD cleanup. */
    kproc_file_owner_invalidate(f);
    if (f->f_cleanup_refs) f->f_cleanup_invalid_from=f->f_cleanup_consumed+1;
    f->f_cleanup_consumed=f->f_cleanup_issued;
    f->f_cleanup_refs=0;
    f->f_staged_refs=0; /* authoritative invalidation revokes live staging too */
    f->f_cleanup_state=FS_CLEANUP_INVALIDATED;
    f->f_cleanup_last_error=E_CHNG;
}
/* Residual references keep the backend alive, not ordinary descriptors.
 * Numeric closes may consume the final ordinary alias before the final total
 * count. Clear only aliases naming this slot; preserve callback rebindings. */
static void unpublish_exhausted_aliases(FTAB *owner)
{
    /* Native ordinary rights are always unpublished before their close. */
    if (fs_owner_legacy_handle(owner) && owner->f_use >= 0 &&
        (ULONG)owner->f_use <= owner->f_cleanup_refs + owner->f_staged_refs)
        kproc_file_owner_invalidate(owner);
}
/* pTOS defines jmp_buf as a concrete register array in include/setjmp.h;
 * these copies preserve its own setjmp.S ABI, as DISK_CALL does. This is
 * intentionally not a portable hosted-libc jmp_buf abstraction. CPU-owned
 * execution save/restore also preserves the complete disk-error scope. */
typedef struct { jmp_buf jump; long code,rw; int drive; } CLOSE_ERROR_SCOPE;
static void save_error(CLOSE_ERROR_SCOPE *s)
{ memcpy(s->jump,errbuf,sizeof(errbuf)); s->code=errcode; s->rw=rwerr; s->drive=errdrv; }
static void restore_error(const CLOSE_ERROR_SCOPE *s)
{ memcpy(errbuf,s->jump,sizeof(errbuf)); errcode=s->code; rwerr=s->rw; errdrv=s->drive; }

static LONG close_once(FTAB *f, BOOL cleanup, BOOL staged, FS_CLOSE_REPORT *out)
{
    CLOSE_ERROR_SCOPE saved;
    volatile BOOL consumed = FALSE;
    LONG error;

    memset(out, 0, sizeof(*out));
    out->disposition = FS_CLOSE_NOT_OWNED;
    if (!f || !f->f_own || f->f_use <= 0)
        return out->error = out->last_error = EIHNDL;
    out->token.handle = fs_owner_legacy_handle(f);
    out->token.incarnation = f->f_incarnation;
    if (!f->f_incarnation)
        panic("filesystem: live owner without incarnation");
    if (cleanup ? !f->f_cleanup_refs : staged ? !f->f_staged_refs :
        (ULONG)f->f_use <= f->f_cleanup_refs + f->f_staged_refs)
        return out->error = out->last_error = EIHNDL;
    if (cleanup)
        out->token.reference = f->f_cleanup_consumed + 1;
    out->disposition = FS_CLOSE_RETAINED;
    if (f->f_close_busy)
        return out->error = out->last_error = EACCDN;
    f->f_close_busy = TRUE;
    f->f_close_cleanup = cleanup;
    f->f_close_staged = staged;
    save_error(&saved);
    if (setjmp(errbuf)) {
        if (consumed)
            panic("filesystem: consuming close finalizer escaped");
        error = errcode;
        out->disk_error = out->first_disk_error = TRUE;
        out->drive = out->first_drive = errdrv;
        out->rw = out->first_rw = rwerr;
    } else {
#if CONF_WITH_X86_64_MEMTEST
        if (f == test_exhaust_owner || out->token.handle == test_exhaust_handle) {
            errcode = EWRITF;
            errdrv = 0;
            rwerr = EWRITF;
            longjmp(errbuf, 1);
        }
#endif
        error = fs_close_backend(f, &consumed);
    }
    out->disposition = consumed ? FS_CLOSE_CONSUMED : FS_CLOSE_RETAINED;
    if (consumed && cleanup) {
        if (!f->f_cleanup_refs)
            panic("filesystem: cleanup reference underflow");
        f->f_cleanup_refs--;
        f->f_cleanup_consumed++;
        if (!f->f_cleanup_refs)
            f->f_cleanup_state = FS_CLEANUP_COMPLETE;
    }
    if (consumed && !staged)
        unpublish_exhausted_aliases(f);
    restore_error(&saved);
    f->f_close_busy = FALSE;
    f->f_close_cleanup = FALSE;
    f->f_close_staged = FALSE;
    out->error = out->last_error = error;
    return error;
}

static FTAB *legacy_owner(WORD h)
{
    return valid_slot(h - NUMSTD) ? &sft[h - NUMSTD] : NULL;
}

static LONG bios_close(WORD standard, FS_CLOSE_REPORT *out)
{
    if (standard >= 0)
        PD_UFT(run)[standard] = get_default_handle(standard);
    memset(out, 0, sizeof(*out));
    out->disposition = FS_CLOSE_CONSUMED;
    return E_OK;
}

LONG fs_close_once(WORD handle, BOOL cleanup, FS_CLOSE_REPORT *out)
{
    WORD standard = -1;
    LONG error;

    if (handle >= 0 && handle < NUMSTD) {
        standard = handle;
        handle = PD_UFT(run)[standard];
    }
    if (handle < 0)
        return bios_close(standard, out);
    error = close_once(legacy_owner(handle), cleanup, FALSE, out);
    /* A consuming finalizer may install a new UFT binding during close. */
    if (out->disposition == FS_CLOSE_CONSUMED && standard >= 0 && PD_UFT(run)[standard] == handle)
        PD_UFT(run)[standard] = get_default_handle(standard);
    return error;
}
/* A transfer reclassifies one already-owned reference; it does not increment
 * f_use, retain a PROCESS, allocate memory, or consume a peer's reference. */
static BOOL transfer_reference(FTAB *f, FS_CLOSE_REPORT *r, BOOL staged)
{
    ULONG available,active;
    if (f->f_incarnation!=r->token.incarnation || f->f_use<=0 ||
        (ULONG)f->f_use<f->f_cleanup_refs+f->f_staged_refs ||
        f->f_cleanup_issued==~(UQUAD)0) return FALSE;
    available=staged ? f->f_staged_refs :
        (ULONG)f->f_use-f->f_cleanup_refs-f->f_staged_refs;
    active=f->f_close_busy && !f->f_close_cleanup && f->f_close_staged==staged ? 1UL:0UL;
    if (available<=active) return FALSE;
    r->token.reference=++f->f_cleanup_issued;
    f->f_cleanup_refs++;
    if (!f->f_cleanup_first_error) f->f_cleanup_first_error=r->error;
    f->f_cleanup_last_error=r->last_error;
    f->f_cleanup_state=FS_CLEANUP_PENDING;
    r->disposition=FS_CLOSE_TRANSFERRED;
    return TRUE;
}
static LONG bounded_close(FTAB *f, WORD classic_standard, BOOL cleanup, BOOL staged, BOOL dispose, FS_CLOSE_REPORT *out)
{
    FS_CLOSE_REPORT step;
    LONG first=0;
    BOOL first_disk=FALSE;
    int first_drive=0;
    LONG first_rw=0;
    UWORD tries;
    for (tries=0;tries<=BLKDEVNUM;tries++) {
        if (classic_standard >= 0)
            fs_close_once(classic_standard, cleanup, &step);
        else
            close_once(f, cleanup, staged, &step);
        if (!tries) {
            first=step.error;
            first_disk=step.disk_error;first_drive=step.drive;first_rw=step.rw;
        }
        if (step.disk_error) mark_bcbs_invalid(step.drive);
        if (step.disposition==FS_CLOSE_CONSUMED || !step.disk_error) break;
    }
    *out=step; out->error=first;
    out->first_disk_error=first_disk; out->first_drive=first_drive; out->first_rw=first_rw;
    if (dispose && out->disposition==FS_CLOSE_RETAINED) {
        if (classic_standard >= 0)
            f = legacy_owner(out->token.handle);
        /* Retained EACCDN from a recursive numeric close is not an independent
         * disposal right when the sole ordinary reference is already in flight.
         * Preserve close_once's retryable report; never manufacture a ticket. */
        if (!staged && f->f_close_busy && (ULONG)f->f_use<=f->f_cleanup_refs+
            f->f_staged_refs+(!f->f_close_cleanup && !f->f_close_staged ? 1UL:0UL))
            out->disposition=FS_CLOSE_NOT_OWNED;
        else if (!transfer_reference(f,out,staged))
            panic("filesystem: retirement lost its file reference");
    }
    if (!staged && out->disposition==FS_CLOSE_TRANSFERRED)
        unpublish_exhausted_aliases(f);
    return first;
}
LONG fs_close_bounded(WORD h, BOOL dispose, FS_CLOSE_REPORT *out)
{
    if (h < 0)
        return bios_close(-1, out);
    return bounded_close(legacy_owner(h), h < NUMSTD ? h : -1, FALSE, FALSE, dispose, out);
}

#if CONF_WITH_PROCESS_FILES
LONG fs_owner_close_bounded(FTAB *owner, FS_CLOSE_REPORT *report)
{
    LONG error;

    fs_owner_hold(owner);
    error = bounded_close(owner, -1, FALSE, FALSE, FALSE, report);
    fs_owner_put(owner);
    return error;
}
#endif

static LONG retain_slot(FTAB *file, FS_FILE_REFERENCE *out)
{
    if (file->f_use == INT32_MAX ||
        file->f_staged_refs == ~(ULONG)0)
        return EAGAIN;
    file->f_use++;
    file->f_staged_refs++;
#if CONF_WITH_PROCESS_FILES
    fs_owner_hold(file);
#endif
    out->owner = file;
    out->incarnation = file->f_incarnation;
    out->owned = TRUE;
    return E_OK;
}

static void release_reference(FS_FILE_REFERENCE *reference)
{
    FTAB *owner = reference->owner;

    reference->owned = FALSE;
    reference->owner = NULL;
#if CONF_WITH_PROCESS_FILES
    fs_owner_put(owner);
#else
    (void)owner;
#endif
}

LONG fs_reference_pin(const FS_HANDLE *handle, FS_FILE_REFERENCE *out)
{
    FTAB *file;

    if (!handle || !out || out->owned || out->closing)
        return EINVAL;
    if (!kproc_file_references_allowed(run))
        return EACCDN;
    file = handle->slot;
    if (handle->bios || !file || !fs_owner_accessible(file) ||
        !handle->incarnation || file->f_incarnation != handle->incarnation ||
        file->f_cleanup_state == FS_CLEANUP_INVALIDATED)
        return EIHNDL;
    return retain_slot(file, out);
}

#if CONF_WITH_PROCESS_FILES
static BOOL ordinary_close_active(const FTAB *file)
{
    return file->f_close_busy && !file->f_close_cleanup && !file->f_close_staged;
}
#endif

#if CONF_WITH_FPOLL_TIME64
LONG fs_reference_pin_poll(FTAB *file, UQUAD incarnation, FS_FILE_REFERENCE *out)
{
    if (!out || out->owned || out->closing)
        return EINVAL;
    if (!kproc_file_references_allowed(run))
        return EACCDN;
    if (!file || !incarnation)
        return EIHNDL;
    if (file->f_incarnation != incarnation || !file->f_own ||
        file->f_cleanup_state == FS_CLEANUP_INVALIDATED ||
        file->f_use <= 0 || (ULONG)file->f_use <=
        file->f_cleanup_refs + file->f_staged_refs + ordinary_close_active(file))
        return EIHNDL;
    if (!file->f_bios && !file->f_ofd
        && !file->f_xfs
        )
        return EIHNDL;
    return retain_slot(file, out);
}
#endif

LONG fs_reference_lookup(const FS_FILE_REFERENCE *reference, FS_HANDLE *out)
{
    FTAB *file;

    if (!out)
        return EINVAL;
    if (!reference || !reference->owned || !(file = reference->owner))
        return EIHNDL;
    if (file->f_incarnation != reference->incarnation)
        return EIHNDL;
    if (file->f_cleanup_state == FS_CLEANUP_INVALIDATED)
        return E_CHNG;
    if (reference->closing || file->f_close_busy)
        return EACCDN;
    if (!file->f_own || !file->f_staged_refs || file->f_use <= 0)
        return EIHNDL;
    out->slot = file;
    out->bios = file->f_bios;
    out->incarnation = file->f_incarnation;
    return E_OK;
}

static UWORD file_open_mode(const FS_HANDLE *handle)
{
    if (handle->bios)
        return RW_MODE;
    if (handle->slot->f_xfs)
        return handle->slot->f_open_mode;
    return handle->slot->f_ofd->o_mod & MODE_FAC;
}

LONG xfcntl(PROCESS_FD descriptor, UQUAD arg, UWORD command)
{
    FS_HANDLE handle;
    LONG error = fs_handle_lookup(descriptor, &handle);

    if (error != E_OK)
        return error;
#if CONF_WITH_PROCESS_FILES
    if ((command == GEMDOS_F_GETFD || command == GEMDOS_F_SETFD) && process_files_managed(run))
        return process_files_fdflags(run, descriptor, command == GEMDOS_F_SETFD, arg);
#endif
    if (command == GEMDOS_F_GETFL) {
#if CONF_WITH_FPIPE
        if (!handle.bios && handle.slot->f_xfs)
            return xfs_handle_status_flags(&handle);
#endif
        return file_open_mode(&handle);
    }
    if (!handle.bios && handle.slot->f_xfs)
        return DISK_CALL(xfs_handle_user_ioctl(&handle, command, arg));
    return EINVFN;
}

LONG fs_file_ioctl(WORD descriptor, UWORD command, void *arg, ULONG size)
{
    FS_HANDLE handle;
    LONG error = fs_handle_lookup(descriptor, &handle);

    if (error != E_OK)
        return error;
    if (!handle.bios && handle.slot->f_xfs)
        return xfs_handle_ioctl(&handle, command, arg, size);
    return EINVFN;
}

LONG fs_reference_ready_at(const FS_FILE_REFERENCE *reference, UWORD events, UQUAD *next_tick)
{
    FS_HANDLE handle;
    UWORD mode;
    LONG error = fs_reference_lookup(reference, &handle);

    if (error != E_OK)
        return error == EACCDN ? EAGAIN : error;
    mode = file_open_mode(&handle);
    events &= FS_READY_READ | FS_READY_WRITE | FS_READY_PRIORITY;
    if (mode == WO_MODE)
        events &= ~(FS_READY_READ | FS_READY_PRIORITY);
    if (mode == RO_MODE)
        events &= ~FS_READY_WRITE;
    if (handle.slot->f_xfs) {
        LONG ready = xfs_ready_at(handle.slot->f_xfs, events, next_tick);
        if (next_tick)
            events |= FS_READY_RESAMPLE;
        return ready < 0 ? ready : ready & (events | FS_READY_ERROR | FS_READY_HANGUP);
    }
    /* Regular FAT files can complete I/O synchronously, including EOF. */
    return events & (FS_READY_READ | FS_READY_WRITE);
}

LONG fs_reference_ready(const FS_FILE_REFERENCE *reference, UWORD events)
{
    return fs_reference_ready_at(reference, events, NULL);
}

/* A pin does not flush a still-owned file. If it is the final owner, run
 * the existing consuming close/cleanup protocol before releasing storage. */
LONG fs_reference_unpin(FS_FILE_REFERENCE *reference)
{
    FS_CLOSE_REPORT report;

    if (reference && reference->owned && !reference->closing && reference->owner) {
        FTAB *file = reference->owner;

        if (file->f_incarnation == reference->incarnation && file->f_use > 1 &&
            file->f_staged_refs && file->f_cleanup_state != FS_CLEANUP_INVALIDATED) {
            file->f_use--;
            file->f_staged_refs--;
            release_reference(reference);
            return E_OK;
        }
    }
    return fs_reference_close(reference, TRUE, &report);
}

/* The caller holds source identity and reversible descriptor admission. This
 * check/count publication is non-yielding under today's single-CPU contract. */
static LONG reference_acquire(PD *pd, PROCESS_FD descriptor, UQUAD expected, FS_FILE_REFERENCE *out)
{
    WORD handle;
    FTAB *owner;

    if (!out || out->owned || out->closing || !expected)
        return EINVAL;
    if (!pd || pd != run || !kproc_file_references_allowed(pd))
        return EACCDN;
    if (descriptor < 0)
        return EIHNDL;
#if CONF_WITH_PROCESS_FILES
    if (process_files_managed(pd)) {
        FS_HANDLE file;
        LONG error = process_files_resolve(pd, descriptor, &file);

        if (error)
            return error;
        owner = file.slot;
    } else
#endif
    {
        if (descriptor >= NUMHANDLES)
            return EIHNDL;
        handle = descriptor < NUMSTD ? PD_UFT(pd)[descriptor] : (WORD)descriptor;
        owner = legacy_owner(handle);
        if (!owner || !fs_owner_accessible(owner))
            return EIHNDL;
        if (descriptor >= NUMSTD) {
            ULONG aliases[OPNFILES];

            /* f_own alone survives an explicit close if another PROCESS or
             * the cleanup service still owns an alias. */
            kproc_standard_file_refs(aliases);
#if CONF_WITH_PROCESS_FILES
            {
                WORD i;

                for (i = 0; i < NUMSTD; i++) {
                    WORD alias = PD_UFT(pd)[i];

                    if (valid_slot(alias - NUMSTD))
                        aliases[alias - NUMSTD]++;
                }
            }
#endif
            if (owner->f_own != pd || (ULONG)owner->f_use <=
                aliases[handle - NUMSTD] + owner->f_cleanup_refs + owner->f_staged_refs)
                return EACCDN;
        }
    }
    if (!owner || owner->f_incarnation != expected ||
        owner->f_cleanup_state == FS_CLEANUP_INVALIDATED ||
        (!owner->f_ofd && !owner->f_xfs))
        return EIHNDL;
    return retain_slot(owner, out);
}
LONG fs_reference_acquire(KPROC *source, PROCESS_FD descriptor, UQUAD expected, FS_FILE_REFERENCE *out)
{
    PD *pd=kproc_live_pd(source);
    if (!pd) return EACCDN;
    return reference_acquire(pd,descriptor,expected,out);
}
#if CONF_WITH_PROCESS_FILES
/* Trusted pre-KPROC boot handoff only. A normal PROCESS must authenticate its
 * canonical identity and binding; numeric SFT membership alone grants nothing. */
LONG fs_reference_acquire_boot(PD *source,WORD descriptor,UQUAD expected,FS_FILE_REFERENCE *out)
{
    if (!source || source!=run || process_files_managed(source)) return EACCDN;
    return reference_acquire(source,descriptor,expected,out);
}
#endif
#if CONF_WITH_PROCESS_FILES
BOOL fs_reference_publishable(const FS_FILE_REFERENCE *reference)
{
    FTAB *f;
    if (!reference || !reference->owned || reference->closing || !(f = reference->owner))
        return FALSE;
    return f->f_incarnation==reference->incarnation && f->f_own && f->f_use>0 &&
        f->f_staged_refs && (ULONG)f->f_use>=f->f_staged_refs+f->f_cleanup_refs &&
        f->f_cleanup_state!=FS_CLEANUP_INVALIDATED;
}
LONG fs_reference_copy_staged(const FS_FILE_REFERENCE *source, FS_FILE_REFERENCE *out)
{
    if (!out || out->owned || out->closing) return EINVAL;
    if (!fs_reference_publishable(source)) return EIHNDL;
    return retain_slot(source->owner, out);
}
void fs_reference_publish(FS_FILE_REFERENCE *reference)
{
    if (!fs_reference_publishable(reference)) panic("publishing invalid staged descriptor reference");
    reference->owner->f_staged_refs--;
    release_reference(reference);
}
LONG fs_reference_unpublish(FTAB *f, UQUAD incarnation, FS_FILE_REFERENCE *out)
{
    ULONG ordinary,active;
    if (!out || out->owned || out->closing || !f) return EINVAL;
    if (f->f_incarnation!=incarnation) return EIHNDL;
    if (f->f_cleanup_state==FS_CLEANUP_INVALIDATED) return E_CHNG;
    if (!f->f_own || f->f_use<=0 || (ULONG)f->f_use<f->f_staged_refs+f->f_cleanup_refs)
        panic("descriptor exact ordinary reference lost");
    ordinary=(ULONG)f->f_use-f->f_staged_refs-f->f_cleanup_refs;
    active=ordinary_close_active(f);
    if (ordinary<=active) return EACCDN;
    if (f->f_staged_refs==~(ULONG)0) return EAGAIN;
    f->f_staged_refs++;
    fs_owner_hold(f);
    out->owner=f;out->incarnation=incarnation;out->owned=TRUE;
    return E_OK;
}
LONG fs_reference_dispose(FS_FILE_REFERENCE *reference, FS_CLOSE_REPORT *report)
{
    FS_CLOSE_REPORT transferred = *report;
    FTAB *owner;

    if (!fs_reference_publishable(reference))
        return EIHNDL;
    owner = reference->owner;
    transferred.token.handle = fs_owner_legacy_handle(owner);
    transferred.token.incarnation = reference->incarnation;
    if (!transfer_reference(owner, &transferred, TRUE))
        return EACCDN;
    owner->f_staged_refs--;
    unpublish_exhausted_aliases(owner);
    release_reference(reference);
    *report = transferred;
    return E_OK;
}
#endif

LONG fs_reference_close(FS_FILE_REFERENCE *reference, BOOL dispose, FS_CLOSE_REPORT *out)
{
    FTAB *f;
    LONG error;

    if (!reference || !out)
        return EINVAL;
    memset(out, 0, sizeof(*out));
    out->disposition = FS_CLOSE_NOT_OWNED;
    if (!reference->owned)
        return out->error = out->last_error = EIHNDL;
    if (reference->closing) {
        out->disposition = FS_CLOSE_RETAINED;
        return out->error = out->last_error = EACCDN;
    }
    f = reference->owner;
    if (!f)
        panic("live file reference without owner");
    if (f->f_incarnation != reference->incarnation ||
        (f->f_cleanup_state == FS_CLEANUP_INVALIDATED && !f->f_staged_refs)) {
        error = f->f_incarnation == reference->incarnation ? E_CHNG : EIHNDL;
        release_reference(reference);
        return out->error = out->last_error = error;
    }
    if (!f->f_own || !f->f_staged_refs || f->f_use <= 0 ||
        (ULONG)f->f_use < f->f_staged_refs + f->f_cleanup_refs)
        panic("live file reference ownership lost");
    reference->closing = TRUE;
    error = bounded_close(f, -1, FALSE, TRUE, dispose, out);
    if (out->disposition == FS_CLOSE_CONSUMED || out->disposition == FS_CLOSE_TRANSFERRED) {
        if (f->f_incarnation != reference->incarnation || !f->f_staged_refs)
            panic("live file reference lost during close");
        f->f_staged_refs--;
        unpublish_exhausted_aliases(f);
        release_reference(reference);
    }
    reference->closing = FALSE;
    return error;
}

static FTAB *cleanup_owner(const FS_CLEANUP_TOKEN *token)
{
    FTAB *owner = legacy_owner(token->handle);

#if CONF_WITH_PROCESS_FILES
    if (!token->handle)
        for (owner = fs_owner_first(); owner && owner->f_incarnation < token->incarnation;
             owner = fs_owner_next(owner)) { }
#endif
    return owner && token->incarnation && owner->f_incarnation == token->incarnation ? owner : NULL;
}

LONG fs_cleanup_snapshot(const FS_CLEANUP_TOKEN *token, FS_CLEANUP_STATUS *out)
{
    FTAB *f;

    if (!token || !out)
        return EINVAL;
    f = cleanup_owner(token);
    if (!f || !token->reference || token->reference > f->f_cleanup_issued)
        return EIHNDL;
    out->token = *token;
    out->pending_references = f->f_cleanup_refs;
    out->references = token->reference > f->f_cleanup_consumed ? 1 : 0;
    out->first_error = f->f_cleanup_first_error;
    out->last_error = f->f_cleanup_last_error;
    out->state = out->references ? FS_CLEANUP_PENDING :
        f->f_cleanup_invalid_from && token->reference >= f->f_cleanup_invalid_from ?
        FS_CLEANUP_INVALIDATED : FS_CLEANUP_COMPLETE;
    return E_OK;
}

LONG fs_cleanup_retry(const FS_CLEANUP_TOKEN *token, FS_CLOSE_REPORT *out)
{
    FS_CLEANUP_STATUS status;
    LONG error = fs_cleanup_snapshot(token, &status);
    FTAB *owner;

    if (error)
        return error;
    if (!status.references)
        return EIHNDL;
    owner = cleanup_owner(token);
    if (token->reference != owner->f_cleanup_consumed + 1)
        return EAGAIN;
#if CONF_WITH_PROCESS_FILES
    fs_owner_hold(owner);
#endif
    error = bounded_close(owner, -1, TRUE, FALSE, FALSE, out);
    owner->f_cleanup_last_error = out->last_error;
#if CONF_WITH_PROCESS_FILES
    fs_owner_put(owner);
#endif
    return error;
}
long xclose(WORD h)
{
    return xclose_fd(h);
}

long xclose_fd(PROCESS_FD h)
{
    FS_CLOSE_REPORT result;
    LONG error;

#if CONF_WITH_PROCESS_FILES
    if (h >= 0 && process_files_managed(run))
        error = process_files_close(run, h, FALSE, &result);
    else
#endif
    {
        if (h >= NUMHANDLES || h < INT16_MIN)
            return EIHNDL;
        error = fs_close_once((WORD)h, FALSE, &result);
    }
    if (result.disk_error) {
        /* Preserve osif's existing media-change/error policy. The operation
         * has already unpublished its owner and restored the enclosing target. */
        errcode=error; errdrv=result.drive; rwerr=result.rw;
        longjmp(errbuf,1);
    }
    return error;
}
