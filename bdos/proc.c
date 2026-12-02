/*
 * proc.c - process management routines
 *
 * Copyright (C) 2001 Lineo, Inc. and Authors:
 *               2002-2022 The EmuTOS development team
 *
 *  KTB     Karl T. Braun (kral)
 *  MAD     Martin Doering
 *  ACH     ???
 *  LVL     Laurent Vogel
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/* #define ENABLE_KDEBUG */

#include "emutos.h"
#include "bdosdefs.h"
#include "fs.h"
#if !CONF_WITH_XFS
#include "fatfs.h"
#endif
#include "console.h"
#include "mem.h"
#include "proc.h"
#include "kproc.h"
#include "ksignal.h"
#if CONF_WITH_PROCESS_FILES
#include "process_files.h"
#endif
#if CONF_WITH_USER_ASPACE
#include "proc_clone.h"
#include "process_observer.h"
#include "process_exec.h"
#include "exec_replace.h"
#if CONF_WITH_EXEC_REPLACE
#include "exec_handoff.h"
#endif
#endif
#if CONF_WITH_USER_ASPACE || CONF_WITH_SHARED_EXEC
#include "launch_args.h"
#endif
#if CONF_WITH_ARM_SHARED_EXEC
#include "argv_legacy.h"
#include "arch/arm/entry.h"
#endif
#include "gemerror.h"
#include "biosbind.h"
#include "string.h"
#include "biosext.h"
#if CONF_WITH_USER_ASPACE || CONF_WITH_SHARED_EXEC || (CONF_WITH_PROCMEM && CONF_WITH_KCALL)
#include "bdosstub.h"
#endif
#include "asm.h"
#include "tosvars.h"
#include "has.h"
#if ARCH_X86_64
#include "process.h"
#endif
#if CONF_WITH_MULTITHREADING
#include "ksched.h"
#include "ksched_lifetime.h"
#include "kthread.h"
#include "../lib/ldso/startup.h"
#if CONF_WITH_CUIS
#include "bdosbind.h"
#endif
#endif
#if CONF_WITH_PRG_VECTORS
#include "binfmt.h"
#if CONF_WITH_MULTITHREADING
#include "kheap.h"
#endif
#endif
#include "../bios/vectors.h"
#if CONF_WITH_X86_64_MEMTEST
#include "../bios/machine/pc-x86_64/pc_x86_64_memtest.h"
#endif
#if CONF_WITH_XFS
#include "xfs_namespace.h"
#endif


/*
 * defines
 */
#define TPASIZE_QUANTUM (128*1024L)     /* see alloc_tpa() */

#if CONF_WITH_PROCMEM
#include "procmem.h"
#endif

/*
 * forward prototypes
 */

static void ixterm( PD *r );
static void init_pd_fields(PD *p, char *tail, long max, char *envptr);
static LONG init_pd_files(PD *p);
static void release_pd_cwd(PD *r);
static char *alloc_env(ULONG flags, char *v);
static UBYTE *alloc_tpa(ULONG flags,LONG needed,LONG *avail);
static void proc_go(PD *p, WORD entry_type);

/*
 * global variables
 */

#if !CONF_WITH_MULTITHREADING
PD      *run;           /* classic single-execution ABI storage */
#endif /* native kernels export the CPU-owned slot from native_sched.c */

#if CONF_WITH_USER_ASPACE
/* Kernel code marks a freshly created ROM basepage here before Pexec(). */
static PD *kernel_code_pd;

void mark_kernel_code_pd(PD *p)
{
    kernel_code_pd = p;
}

/* A process with an address space of its own owns what it creates, and
 * frees nothing else (see doc/x86_64-address-space.txt, "Basepages in
 * ring 3"). */
static BOOL caller_has_aspace(void)
{
    return kproc_user_aspace(run) != NULL;
}

#if CONF_WITH_LEGACY_PEXEC
/* 68k staged modes: the caller may only launch what the kernel made for it. */
static LONG check_launch(PD *p)
{
    return caller_has_aspace() ? kproc_check_launch(p, run) : E_OK;
}

static void hand_over(PD *p)
{
    kproc_set_creator(p, run);
    if (caller_has_aspace())
        kproc_hand_over(run, p);
}
#endif

/*
 * Per-launch setup that can fail for lack of memory, done where Pexec()
 * can still return ENSMEM: a kernel-code process runs in ring 0 and needs
 * nothing; a real one gets its address space here, owned by its KPROC record
 * from now on (see kproc_prepare_user()).
 */
static BOOL prepare_launch(PD *p)
{
    if (kernel_code_pd == p)
        return TRUE;
#if CONF_WITH_MULTITHREADING
    {
        /* A managed THREAD's synchronous child gets its own initial THREAD
         * and a scheduler-owned association with this carrier. Every other
         * direct launch keeps the THREAD-less contract below. */
        LONG nested = ksched_nested_prepare(p);
        if (nested != KSCHED_NESTED_UNMANAGED)
            return nested == E_OK;
    }
#endif
    return kproc_prepare_user(p, run);
}

BOOL take_kernel_code_pd(PD *p)
{
    if (kernel_code_pd != p)
        return FALSE;

    kernel_code_pd = NULL;
    return TRUE;
}
#endif /* CONF_WITH_USER_ASPACE */

#if CONF_WITH_MULTITHREADING
static BOOL schedule_launch(PD *p)
{
    /* ROM entry points and explicit accessory starts retain their existing
     * launch path. A nested Pexec already has a stable group controller. */
    return kernel_code_pd != p && !ksched_dispatching();
}

static LONG run_scheduled(PD *p, BOOL take_ownership)
{
    LONG result, rc = ksched_exec(p, take_ownership, &result);
    return rc < 0 ? rc : result;
}
#endif

#if CONF_WITH_PROCMEM
static void release_pd_files(PD *r);

/* Drops the kernel-private record keyed by a freed process block.  A
 * basepage that was created (inheriting its parent's standard handles and
 * current directories in init_pd_files()) but never launched still holds
 * those references, and nothing else will ever release them: do it now,
 * exactly once -- the record is the proof it has not been done. */
static void proc_release_block(void *base)
{
#if CONF_WITH_MULTITHREADING && (CONF_WITH_SHARED_VM_PEXEC || CONF_WITH_PRIVATE_CLONE)
    if(kproc_shared_exec_retire_source(base)) return;
#endif
    /* the tables are in the record: release through it, then drop it */
    if (kproc_unlaunched((PD *)base))
        release_pd_files((PD *)base);
#if CONF_WITH_USER_ASPACE
    kproc_discard_after_free((PD *)base);
#else
    kproc_discard((PD *)base);
#endif
#if CONF_WITH_USER_ASPACE
    /* a block lent to a launcher with an address space goes back, but only
     * after its basepage has been read: that launcher's page tables are loaded */
    kproc_unborrow(base);
#endif
}

/* Ptermres: an unlaunched child basepage the terminating process owns stays
 * allocated, but its record goes, like reserve_blocks() drops it.  The record
 * is also what says its inherited file and directory references are still
 * held, so they are released now and cleared from the basepage: whoever
 * launches or frees it later must not release them a second time. */
static void proc_drop_child_record(void *base)
{
    PD *child = (PD *)base;
#if CONF_WITH_MULTITHREADING && (CONF_WITH_SHARED_VM_PEXEC || CONF_WITH_PRIVATE_CLONE)
    if(kproc_shared_exec_retire_source(base)) return;
#endif
#if CONF_WITH_USER_ASPACE
    KPROC *observer = kproc_unlaunched(child) ? kproc_retain(child) : NULL;
#endif

    /* (the tables go with the record: later users of the basepage find the
     * basepage's own, zero, ones and release nothing a second time) */
    if (kproc_unlaunched(child))
        release_pd_files(child);
    kproc_discard(child);
#if CONF_WITH_USER_ASPACE
    kproc_unborrow(base);       /* lent to a launcher while it was built */
    if (observer) {
        kproc_publish_observers(observer);
        kproc_release(observer);
    }
#endif
}

/* Pending Ptermres: applied by xterm() once the process's address space is
 * gone, because only then can the unused tail of its block be released. */
static PD *proc_resident_pd;
static ULONG proc_resident_len;

void proc_make_resident(PD *p, ULONG keep_bytes)
{
#if CONF_WITH_USER_ASPACE
    /* The process's own block is not passed to the callback below, and its
     * tail cannot be given back while the launcher still has it mapped: return
     * what a launcher borrowed for it first (its environment goes through the
     * callback). */
    /* (a basepage the launcher owns, launched with PE_GO, stays its: the
     * grant it was given goes on) */
    if (procmem_owner(p) == p)
        kproc_unborrow(p);
#endif
    procmem_keep(p, keep_bytes, proc_drop_child_record);
}

/*
 * Frees every process allocation `p` owns (the counterpart of
 * free_all_owned() for the MPB lists), dropping KPROC records of any
 * basepages among them first.
 */
void proc_free_owned(PD *p)
{
    procmem_free_owned(p, proc_release_block);
}

/* Mfree() of a process allocation: same release, one block.  `trusted` is
 * Pexec()'s own rollback of what it just allocated for its caller. */
static long proc_mfree(void *addr, BOOL trusted)
{
    /* A block that a live process still has mapped (its own environment or
     * basepage, say) cannot be freed from under it, and tearing down the
     * address space the caller is running in would be worse: refuse, and
     * leave the KPROC record alone. */
#if CONF_WITH_USER_ASPACE
    /* A caller with an address space frees what it owns and nothing else: the
     * blocks of a process it launched are not its, nor those a peer retained. */
    if (!trusted && caller_has_aspace() && procmem_owner(addr) != run)
        return EACCDN;
    if (procmem_pins(addr) > kproc_borrow_count(run, addr))
        return EACCDN;
#else
    if (procmem_pins(addr) > 0)
        return EACCDN;
#endif
    {
        ULONG bytes = procmem_size(addr);
        if (bytes && !procmem_mutation_allowed(addr,procmem_gen(addr),0,bytes)) return EACCDN;
    }
#if CONF_WITH_USER_ASPACE
    if (!kproc_allocation_disposal_allowed(addr)) return EACCDN;
#endif
    proc_release_block(addr);     /* also returns it if it was borrowed */
    return procmem_free(addr) ? E_OK : EIMBA;
}

long procmem_mfree(void *addr)
{
    return proc_mfree(addr, FALSE);
}
#endif /* CONF_WITH_PROCMEM */

/* xexec()'s rollback: its blocks are not owned yet, or belong to the child
 * it failed to start, and a launcher with an address space must get back what
 * was lent to it. */
static void xexec_free(void *addr)
{
#if CONF_WITH_PROCMEM
    if (procmem_contains(addr)) {
        proc_mfree(addr, TRUE);
        return;
    }
#endif
    xmfree(addr);
}

/*
 * internal variables
 */

/*
 * common supervisor stack for all processes: every trap #1 call from every
 * process runs its BDOS-side C code on this stack (see other_sp in
 * proc_go() and its use in gouser(), bdos/arch/arm/rwa.S). On ARM, AAPCS
 * requires sp to be 8-byte aligned at every public interface, which gcc's
 * auto-vectorizer (-mfpu=neon-vfpv4) relies on, but a plain WORD array
 * carries no alignment guarantee beyond the compiler's incidental default.
 */
static WORD    supstk[SUPSIZ] __attribute__((aligned(8))); /* common sup stack for all processes */
#if !CONF_WITH_USER_ASPACE && !CONF_WITH_SHARED_EXEC
/* Classic non-MMU launches reuse the supervisor stack and never participate
 * in native scheduling. Preserve their small-ROM loader implementation. */
static jmp_buf bakbuf;
static PD *cur_p;
#endif


/*
 * memory internal routines
 *
 * These violate the encapsulation of the memory internal structure.
 * Could perhaps better go into a memory module; however, moving them to
 * e.g. iumem.c would cost about 40 bytes of ROM space in the 192K ROMs.
 */
static void free_all_owned(PD *p, MPB *mpb);
static void reserve_blocks(PD *pd, MPB *mpb);

/* reserve blocks, i.e. remove them from the allocated list
 *
 * the memory associated with these blocks will remain permanently
 * allocated - this is used by Ptermres()
 */
static void reserve_blocks(PD *p, MPB *mpb)
{
    MD *m, **q;

    for (m = *(q = &mpb->mp_mal); m; m = *q) {
        if (m->m_own == p) {
            /* the block is kept allocated rather than freed, so freeit()
             * will not run; drop child process records here. xterm()
             * removes p's record after calling its termination handler. */
            if ((PD *)m->m_start != p)
                kproc_destroy((PD *)m->m_start);
            *q = m->m_link; /* pouf ! like magic */
            xmfremd(m);
        } else {
            q = &m->m_link;
        }
    }
}

/* free each item in the allocated list, that is owned by 'p' */
static void free_all_owned(PD *p, MPB *mpb)
{
    MD *m, *next;

    for (m = mpb->mp_mal; m; m = next) {
        next = m->m_link;
        if (m->m_own == p)
            freeit(m,mpb);
    }
}

/*
 * ixterm - terminate a process
 *
 * terminate process with PD 'r'.
 *
 * @r: PD of process to terminate
 */
/*
 * release_pd_files - drop the file handles and current-directory references
 * a process holds.  Called when the process terminates and, on x86-64, for
 * a basepage discarded before it ever ran.
 */
#if CONF_WITH_USER_ASPACE
/* SFT owners are compared for identity, never dereferenced. A live inherited
 * slot or an interrupted close may outlive its original owner's basepage. */
static char orphaned_sft_owner;
#endif
#if CONF_WITH_USER_ASPACE
static void release_file_reference(PD *pd, WORD handle)
{
    FS_CLOSE_REPORT result;
    fs_close_bounded(handle,TRUE,&result);
    kproc_note_file_cleanup(pd,result.error,result.disposition==FS_CLOSE_TRANSFERRED);
    if (result.disposition!=FS_CLOSE_CONSUMED && result.disposition!=FS_CLOSE_TRANSFERRED)
        panic("process cleanup: missing file reference");
}
#endif
static void release_pd_files(PD *r)
{
    WORD h;
    WORD i;
#if CONF_WITH_USER_ASPACE
    ULONG explicit_refs[OPNFILES];

    /* Close admission before any callback can attach another reference to
     * this retiring table, including an already-visited standard index. */
    if (!kproc_begin_file_cleanup(r)) return;
#if CONF_WITH_PROCESS_FILES
    if (process_files_managed(r)) {
        process_files_retire(kproc_files(r));
        goto directories;
    }
#endif
    /* Snapshot before removing aliases. Residual kernel references are not
     * a retiring PROCESS's explicit handle, nor another live alias. */
    kproc_standard_file_refs(explicit_refs);
    for (i=0;i<OPNFILES;i++)
        explicit_refs[i]=sft[i].f_own==r && sft[i].f_use>0 &&
            (ULONG)sft[i].f_use>explicit_refs[i]+sft[i].f_cleanup_refs+sft[i].f_staged_refs;
#endif
    for (i=0;i<NUMSTD;i++)
        if ((h=PD_UFT(r)[i])>=NUMSTD) {
#if CONF_WITH_USER_ASPACE
            release_file_reference(r,h);
            /* Consumed or transferred: this PD no longer owns the alias. */
            PD_UFT(r)[i]=get_default_handle(i);
#elif CONF_WITH_PROCMEM && CONF_WITH_KCALL
            kdos_fclose(h);
#else
            xclose(h);
#endif
        }
    for (i=0;i<OPNFILES;i++)
        if (r==sft[i].f_own
#if CONF_WITH_USER_ASPACE
            && explicit_refs[i]
#endif
        ) {
#if CONF_WITH_USER_ASPACE
            release_file_reference(r,i+NUMSTD);
#elif CONF_WITH_PROCMEM && CONF_WITH_KCALL
            kdos_fclose(i+NUMSTD);
#else
            xclose(i+NUMSTD);
#endif
        }

#if CONF_WITH_PROCESS_FILES
directories:
#endif
    release_pd_cwd(r);
#if CONF_WITH_USER_ASPACE
    /* Inherited aliases and service-owned residual references reserve their
     * exact SFT incarnation, never this retiring PD address. */
    for (i = 0; i < OPNFILES; i++)
        if (sft[i].f_own == r)
            sft[i].f_own = (PD *)&orphaned_sft_owner;
#endif
}

/* The current-directory references of every drive, as init_pd_cwd_from()
 * took them. */
static void release_pd_cwd(PD *r)
{
#if CONF_WITH_XFS
    xfs_proc_exit(r);
#else
    WORD i, h;
    fat_dir_exit(r);
    /* Legacy PROCESS slots own only legacy dirtbl references. */
    for (i = 0; i < NUMCURDIR; i++)
    {
        if ((h = PD_CURDIR(r)[i]) != 0) decr_curdir_usage(h);
    }
#endif
}

static void ixterm(PD *r)
{
#if !CONF_WITH_KPROC
    release_pd_files(r);    /* (with records: xterm() did, while the record was there) */
#endif

    /* free each item in the allocated list that is owned by 'r' */

    free_all_owned(r, &pmd);
#if CONF_WITH_ALT_RAM
    if (has_alt_ram)
        free_all_owned(r, &pmdalt);
#endif
#if CONF_WITH_PROCMEM
    proc_free_owned(r);
#endif
}

/* Final process-wide teardown. User-ASPACE exits normally finalize on the
 * resumed launcher, after reclaiming the child's transferred syscall stack.
 * The unassociated legacy fallback still runs before returning to its launcher. */
static void proc_release_resources(PD *p, BOOL resident_exit)
{
#if CONF_WITH_KPROC
    release_pd_files(p);
#endif
    kproc_destroy(p);
#if CONF_WITH_PROCMEM
    if (resident_exit && proc_resident_pd == p) {
        proc_make_resident(p, proc_resident_len);
        proc_resident_pd = NULL;
    }
#else
    UNUSED(resident_exit);
#endif
    ixterm(p);
}


/*
 * proc_envsize - determine size of an owned GEMDOS environment
 *
 * counts bytes starting at 'env' up to and including the terminating
 * double null.
 */
WORD proc_envsize(const char *env)
{
    const char *e;
    WORD cnt;

    for (e = env, cnt = 0; !(*e == '\0' && *(e+1) == '\0'); ++e, ++cnt)
        ;

    return cnt + 2;         /*  count terminating double null  */
}


/*
 * xexec - (Pexec - 0x4b) execute a new process
 *
 * load&go(cmdlin,cmdtail), load/nogo(cmdlin,cmdtail), justgo(psp)
 * create psp - user receives a memory partition
 *
 * @flg: 0: load&go, 3: load/nogo, 4: justgo, 5: create psp, 6: ???
 * @s:   command
 * @t:   tail
 * @v:   environment
 */

/* these variables are used to avoid the following warning:
 * variable `foo' might be clobbered by `longjmp' or `vfork'
 */

struct kproc;
static long exec_common(WORD flag, char *path, char *tail, char *env,
    BOOL deferred, char *directory, struct kproc **observe, void **prepared, void *replacement,
    const struct dl_start_vectors *vectors);
#if CONF_WITH_SHARED_EXEC && CONF_WITH_ELF_LOADER && CONF_WITH_AES
/* Private load-only action for kernel AES. */
#define PE_LOAD_ACCESSORY 0x7003

LONG proc_load_shared_accessory(char *path)
{
    return DISK_CALL(exec_common(PE_LOAD_ACCESSORY,path,"",NULL,
                                 FALSE,NULL,NULL,NULL,NULL,NULL));
}
#endif
/* Public staged modes are a classic compatibility interface.
 * Shared ARM's internal veneer enters exec_common() separately. */
static BOOL pexec_public_mode(WORD flag)
{
#if CONF_WITH_STAGED_PEXEC
#if CONF_WITH_SHARED_EXEC && CONF_WITH_ELF_LOADER && CONF_WITH_AES
    return flag != PE_LOAD_ACCESSORY;
#else
    UNUSED(flag);
    return TRUE;
#endif
#else
    return flag == PE_LOADGO || flag == PE_ASYNC_LOADGO || flag == PE_EXEC_REPLACE;
#endif
}
long xexec(WORD flag, char *path, char *tail, char *env)
{
    /* Only a kernel with user address spaces honours PE_KERNEL; elsewhere
     * the bit is not part of any mode and the call fails as before. */
    WORD kernel = CONF_WITH_USER_ASPACE ? (flag & PE_KERNEL) : 0;
    /* Refused before any argument is used: no image, no ownership change. */
    if (kernel) {
#if CONF_WITH_USER_ASPACE
        if (kproc_user_aspace(run)) return EINVFN;
#endif
        flag &= ~PE_KERNEL;
    } else if (!pexec_public_mode(flag))
        return EINVFN;
#if CONF_WITH_EXEC_REPLACE
    if (flag == PE_EXEC_REPLACE) return proc_exec_replace(path, tail, env);
#endif
#if CONF_WITH_MULTITHREADING && CONF_WITH_USER_ASPACE
    /* #1015: a managed caller's Pexec(0) child is an anchor, launched as by
     * Pexec(100) (it owns its basepage and environment, and can own
     * dependents), and the calling THREAD waits for exactly that child, as
     * FreeMiNT's mode 0 does. The result is the child's 16-bit exit code, as
     * from the nested carrier. */
    if (flag == PE_LOADGO && ksched_anchor_launch_allowed()) {
        LONG pid = exec_common(PE_ASYNC_LOADGO,path,tail,env,FALSE,NULL,NULL,NULL,NULL,NULL);
        LONG result, error;
        if (pid <= 0) return pid ? pid : EINTRN;
        error = ksched_wait_exact((WORD)pid, &result);
        return error < 0 ? error : result;
    }
#endif
    /* exec_common() learns whether this is the kernel's own request. */
    return exec_common(flag|kernel,path,tail,env,FALSE,NULL,NULL,NULL,NULL,NULL);
}
#if CONF_WITH_USER_ASPACE
long proc_exec_kernel_vectors(WORD mode, const char *path,
                              const DL_START_VECTORS *vectors)
{
    if (!vectors || (mode != PE_LOADGO && mode != PE_ASYNC_LOADGO))
        return EINVFN;
    return DISK_CALL(exec_common(mode|PE_KERNEL,(char *)path,NULL,NULL,
                                  FALSE,NULL,NULL,NULL,NULL,vectors));
}
#endif

#if CONF_WITH_SHARED_EXEC
/* The loader returns an unstarted child. The caller frees any temporary
 * input and restores its disk-error scope before leaving the BDOS stack. */
static LONG shared_load_vectors(const char *path, const DL_START_VECTORS *vectors)
{
    return DISK_CALL(exec_common(PE_LOADGO,(char *)path,NULL,NULL,
                                  FALSE,NULL,NULL,NULL,NULL,vectors));
}

static LONG shared_enter_loaded(LONG loaded)
{
    if (loaded > 0)
        proc_go((PD *)loaded, 0);
    return loaded;
}
#endif

#if ARCH_ARM && !CONF_WITH_USER_ASPACE
/* Called from the internal veneer with the launcher's SVC frame saved. */
long arm_kernel_exec(const long *args)
{
    WORD mode = (WORD)args[1];
    char *path = (char *)args[2];
    char *tail = (char *)args[3];
    char *env = (char *)args[4];
#if CONF_WITH_ARM_SHARED_EXEC
    if (mode == (PE_KERNEL | PE_LOADGO))
        return shared_enter_loaded(shared_load_vectors(path, (const DL_START_VECTORS *)tail));
    if (mode == PE_LOADGO) {
        struct {
            LEGACY_START_ARGS start;
            const char *slots[PEXECVE_MAX_ENTRIES + 2];
        } *legacy = xmxalloc(sizeof(*legacy), MX_PREFTTRAM);
        int status;
        LONG loaded;

        if (!legacy)
            return ENSMEM;
        if (!env)
            env = (char *)USERPTR_TO_PTR(run->p_env);
        status = legacy_start_vectors(&legacy->start, path, (const UBYTE *)tail,
                                      PDCLSIZE, (const UBYTE *)env, proc_envsize(env),
                                      legacy->slots, ARRAY_SIZE(legacy->slots));
        if (status == DL_OK)
            loaded = shared_load_vectors(path, &legacy->start.vectors);
        else
            loaded = status == DL_NO_SPACE ? ERANGE : EPLFMT;
        xmfree(legacy);
        return shared_enter_loaded(loaded);
    }
#endif
    return DISK_CALL(exec_common(mode,path,tail,env,FALSE,NULL,NULL,NULL,NULL,NULL));
}
#endif

#if CONF_WITH_ARM_SHARED_EXEC
long proc_exec_kernel_vectors(WORD mode, const char *path, const DL_START_VECTORS *vectors)
{
    if (!vectors || mode != PE_LOADGO)
        return EINVFN;
    return trap1_pexec(PE_KERNEL | mode, path, (const char *)vectors, NULL);
}
#endif

#if CONF_WITH_SHARED_EXEC
LONG xpexecve(WORD mode, UQUAD path, UQUAD argv, UQUAD envp)
{
    PEXECVE_ARGS *args = NULL;
    LONG loaded;

    if (mode != PE_LOADGO)
        return EINVFN;
    loaded = pexecve_args_capture(mode, path, argv, envp, &args);
    if (loaded == E_OK) {
        DL_START_VECTORS vectors = pexecve_start_vectors(args);

        loaded = shared_load_vectors(args->path, &vectors);
    }
    pexecve_args_release(&args);
    return shared_enter_loaded(loaded);
}

#elif CONF_WITH_PEXECVE
LONG xpexecve(WORD mode, UQUAD path, UQUAD argv, UQUAD envp)
{
#if CONF_WITH_MULTITHREADING
    KSCHED_CLEANUP_SCOPE cleanup = {0};
    BOOL wait_for_child = FALSE;
#endif
    PEXECVE_ARGS *args = NULL;
    WORD launch_mode = mode;
    LONG rc;

    switch (mode) {
    case PE_LOADGO:
#if CONF_WITH_MULTITHREADING
        if (ksched_anchor_launch_allowed()) {
            wait_for_child = TRUE;
            launch_mode = PE_ASYNC_LOADGO;
        } else if (!CONF_WITH_NATIVE_ABI)
            return EACCDN;
#endif
        break;
#if CONF_WITH_MULTITHREADING
    case PE_ASYNC_LOADGO:
        if (!ksched_async_allowed())
            return EACCDN;
        break;
#endif
#if CONF_WITH_EXEC_REPLACE
    case PE_EXEC_REPLACE:
        break;
#endif
    default:
        return EINVFN;
    }
    if (!kproc_user_aspace(run))
        return EACCDN;

#if CONF_WITH_MULTITHREADING
    ksched_cleanup_begin(&cleanup);
#endif
    rc = pexecve_args_capture(mode, path, argv, envp, &args);
#if CONF_WITH_EXEC_REPLACE
    if (rc == E_OK && mode == PE_EXEC_REPLACE) {
        /* Replacement has its own cleanup receipt. Transfer the allocation
         * to its caller before that receipt becomes the outermost scope. */
        ksched_cleanup_end(&cleanup);
        return proc_exec_replace_vectors(&args);
    }
#endif
    if (rc == E_OK) {
        DL_START_VECTORS vectors = pexecve_start_vectors(args);

        rc = DISK_CALL(exec_common(launch_mode,(char *)args->path,NULL,NULL,
                                    FALSE,NULL,NULL,NULL,NULL,&vectors));
    }
    pexecve_args_release(&args);
#if CONF_WITH_MULTITHREADING
    ksched_cleanup_end(&cleanup);
    if (wait_for_child && rc >= 0) {
        LONG status;
        if (!rc)
            return EINTRN;
        rc = ksched_wait_exact((WORD)rc, &status);
        return rc < 0 ? rc : status;
    }
#endif
    return rc;
}
#endif
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST
/* The region self-test is kernel code running on behalf of a managed process
 * (bdos/region_selftest.c): its requests are the kernel's own, although run
 * has a user address space. Never reachable from a GEMDOS trap. */
long xexec_selftest(WORD flag, char *path, char *tail, char *env)
{
    return exec_common(flag|PE_KERNEL,path,tail,env,FALSE,NULL,NULL,NULL,NULL,NULL);
}
#endif
#if CONF_WITH_USER_ASPACE && CONF_WITH_MULTITHREADING
long proc_exec_observe(char *path, char *tail, char *env, char *directory,
                       PROCESS_OBSERVER **out)
{
    if (!out || *out) return EINVAL;
    return DISK_CALL(exec_common(PE_ASYNC_LOADGO,path,tail,env,FALSE,directory,out,NULL,NULL,NULL));
}
long proc_exec_prepare(char *path, char *tail, char *env, char *directory, ULONG policy,
                       PROCESS_OBSERVER **out, void **prepared, const DL_START_VECTORS *vectors)
{
    if (!out || *out || !prepared || *prepared || policy > PROCESS_EXEC_DEFER_REPLACEMENT) return EINVAL;
    return DISK_CALL(exec_common(PE_ASYNC_LOADGO,path,tail,env,
                     policy == PROCESS_EXEC_DEFER_REPLACEMENT,directory,out,prepared,NULL,vectors));
}
#endif
#if CONF_WITH_EXEC_REPLACE
LONG proc_exec_replacement_stage(KPROC_EXEC_REPLACEMENT *replacement,
                                char *path, char *tail, char *env,
                                const struct dl_start_vectors *vectors)
{
    LONG result;
    if (kproc_exec_replacement_validate(replacement) || !path || (!tail && !vectors))
        return EACCDN;
    result = DISK_CALL(exec_common(PE_LOAD,path,tail,env,FALSE,
                                  NULL,NULL,NULL,replacement,vectors));
    if (result < 0) return result;
    return kproc_exec_replacement_image_ready(replacement) ? E_OK : EPLFMT;
}
#endif
static long exec_common(WORD flag, char *path, char *tail, char *env,
    BOOL deferred, char *directory, struct kproc **observe, void **prepared,
    void *replacement, const struct dl_start_vectors *vectors)
{
    PD *p, *owner;
    PGMHDR01 hdr;
    char *env_ptr;
    ULONG hdrflags;
    LONG rc;
    LONG max;
#if CONF_WITH_MULTITHREADING
    LONG scheduled_result;
#endif
    BOOL kernel = CONF_WITH_USER_ASPACE && (flag & PE_KERNEL) != 0;
#if CONF_WITH_SHARED_EXEC && CONF_WITH_ELF_LOADER && CONF_WITH_AES
    BOOL accessory = flag == PE_LOAD_ACCESSORY;
#else
    const BOOL accessory = FALSE;
#endif
    long needed;
    PGM_FILE fh;
#if CONF_WITH_BINFMT
    BINFMT_LAUNCH interpreter;
#endif
#if CONF_WITH_PRG_VECTORS
    char prg_tail[PDCLSIZE];
#endif
#if CONF_WITH_SHARED_EXEC
    BOOL vector_launch = vectors != NULL;
#endif
#if CONF_WITH_USER_ASPACE || CONF_WITH_SHARED_EXEC
    PD *cur_p; /* assigned before setjmp, never changed across its return */
    FS_ERROR_SCOPE loader_error;
#endif
#if CONF_WITH_USER_ASPACE && CONF_WITH_MULTITHREADING
    PROCESS_OBSERVER *observed = NULL;
#else
    UNUSED(observe);
    UNUSED(prepared);
#endif
#if !CONF_WITH_MULTITHREADING
    UNUSED(deferred);
    UNUSED(directory);
#endif

    if (accessory) {
        flag = PE_LOAD;
        kernel = TRUE;
    } else if (kernel) flag &= ~PE_KERNEL;
#if !CONF_WITH_LEGACY_PEXEC && !CONF_WITH_USER_ASPACE
    UNUSED(kernel);
#endif
#if CONF_WITH_EXEC_REPLACE
    if (replacement && (flag != PE_LOAD ||
                        kproc_exec_replacement_validate(replacement))) return EACCDN;
#else
    if (replacement) return EINVFN;
#endif
    KDEBUG(("BDOS xexec: flag or mode = %d\n",flag));


    /* first branch - actions that do not require loading files */
    switch(flag) {
#if DETECT_NATIVE_FEATURES
    case PE_RELOCATE:   /* internal use only, see bootstrap() in bios/bios.c */
        p = (PD *) tail;
        rc = kpgm_relocate(p, (long)path);
        if (rc) {
            KDEBUG(("BDOS xexec: kpgm_reloc returned %ld (0x%lx)\n",rc,rc));
            return rc;
        }

        /* invalidate instruction cache for the TEXT segment only
         * programs that jump into their DATA, BSS or HEAP are kindly invited
         * to do their cache management themselves.
         */
        invalidate_instruction_cache( p+1, p->p_tlen);

        return (long)p;
#endif
    case PE_BASEPAGE:           /* just create a basepage */
        path = (char *) 0L;     /* (same as basepage+flags with flags set to zero) */
        FALLTHROUGH;
    case PE_BASEPAGEFLAGS:      /* create a basepage, respecting the flags */
        hdrflags = (ULONG)(uintptr_t)path;
        env_ptr = alloc_env(hdrflags, env);
        if (env_ptr == NULL) {
            KDEBUG(("BDOS xexec: no memory for environment\n"));
            return ENSMEM;
        }
        p = NULL;
#if KPROC_LEGACY_PRG
        /* #1018: a program's basepage gets the TPA TOS gives it, the free
         * memory (at most KPROC_LEGACY_TPA_MAX), for the program it loads
         * there and starts with mode 4/6/104/106; it Mshrink()s the rest. */
        if (!kernel) {
            LONG all = (LONG)procmem_largest_free();

            if (all > (LONG)KPROC_LEGACY_TPA_MAX)
                all = KPROC_LEGACY_TPA_MAX;
            all -= 16;                  /* (alloc_tpa() adds some) */
            if (all > (LONG)sizeof(PD))
                p = (PD *)alloc_tpa((ULONG)(uintptr_t)path, all, &max);
            if (p)
                max &= ~15L;            /* an aligned p_hitpa: the stack is below it */
        }
        if (p == NULL)
#endif
        p = (PD *)alloc_tpa((ULONG)(uintptr_t)path,sizeof(PD),&max);

        if (p == NULL) {    /* not even enough memory for basepage */
            xexec_free(env_ptr);
            KDEBUG(("BDOS xexec: No memory for basepage\n"));
            return ENSMEM;
        }

        /* memory ownership */
        set_owner(p, run);
        set_owner(env_ptr, run);

        /* initialize the PD */
        init_pd_fields(p, tail, max, env_ptr);
        if (!kproc_create(p)) {
            xexec_free(env_ptr);
            xexec_free(p);
            return ENSMEM;
        }
        p->p_flags = (ULONG)(uintptr_t)path;   /* set the flags */
#if KPROC_LEGACY_PRG
        if (!kernel)
            kproc_mark_legacy(p);       /* started by the PRG protocol */
#endif
#if CONF_WITH_XFS || CONF_WITH_USER_ASPACE
        rc = init_pd_files(p);
        if (rc != E_OK) {
            kproc_destroy(p);
            xexec_free(env_ptr);
            xexec_free(p);
            return rc;
        }
#else
        (void)init_pd_files(p);
#endif
#if CONF_WITH_USER_ASPACE && CONF_WITH_LEGACY_PEXEC
        hand_over(p);
#endif

        return (long)p;
#if CONF_WITH_MULTITHREADING && CONF_WITH_LEGACY_PEXEC
    case 104: /* m68k MMU: async shared-VM start of a staged PRG (#1018) */
#if CONF_WITH_SHARED_VM_PEXEC
        return caller_has_aspace() ? proc_shared_vm_exec((PD *)tail,TRUE) : EINVFN;
#else
        return EINVFN;
#endif
    case PE_ASYNC_GO_FREE:
        if (!ksched_async_allowed()) return EINVFN;
        p = (PD *)tail;
        rc = check_launch(p);
        if (rc) return rc;
        if (!kproc_create(p)) return ENSMEM;
        return ksched_spawn(p);
#endif
#if CONF_WITH_MULTITHREADING
    case PE_ASYNC_LOADGO:
        if (!ksched_async_allowed()) return EINVFN;
        break;
#endif
    case PE_GOTHENFREE:
        p = (PD *) tail;
#if CONF_WITH_USER_ASPACE && CONF_WITH_LEGACY_PEXEC
        rc = check_launch(p);
        if (rc)
            return rc;
#endif
        /* The allocation can fail; retain the parent's ownership until it
         * succeeds so an ENSMEM return leaves the retained basepage freeable. */
        if (!kproc_create(p))
            return ENSMEM;
#if CONF_WITH_USER_ASPACE
#if CONF_WITH_MULTITHREADING
        if (schedule_launch(p)) return run_scheduled(p, TRUE);
#endif
        if (!prepare_launch(p))
            return ENSMEM;
#endif
        /* set the owner of the memory to be this process */
        set_owner(p, p);
        set_owner(USERPTR_TO_PTR(p->p_env), p);
        FALLTHROUGH;
    case PE_GO:
#if CONF_WITH_USER_ASPACE && CONF_WITH_LEGACY_PEXEC
        /* Ring-3 mode 4 is shared-VM Pexec of a staged PRG (#894, #1018);
         * without the scheduler it is refused before touching the image. */
        if (flag == PE_GO && caller_has_aspace()) {
#if CONF_WITH_MULTITHREADING && CONF_WITH_SHARED_VM_PEXEC
            return proc_shared_vm_exec((PD *)tail,FALSE);
#else
            return EINVFN;
#endif
        }
#endif
        p = (PD *) tail;
#if CONF_WITH_USER_ASPACE && CONF_WITH_LEGACY_PEXEC
        if (flag == PE_GO && (rc = check_launch(p)) != E_OK)
            return rc;
#endif
        if (flag == PE_GO && !kproc_create(p))
            return ENSMEM;
#if CONF_WITH_USER_ASPACE
#if CONF_WITH_MULTITHREADING
        if (schedule_launch(p)) return run_scheduled(p, FALSE);
#endif
        if (flag == PE_GO && !prepare_launch(p))
            return ENSMEM;
#endif
#if CONF_WITH_M68K_SHARED_EXEC && CONF_WITH_ELF_LOADER
        /* Modes 4 and 6 always build a fresh basepage entry frame.
         * A previous execution can leave its trap stack in saved A7. */
        p->p_areg[7-3] = 0;
#endif
        proc_go(p, 0);
        /*
         * "should not return ?": on m68k/ARM, proc_go()/gouser() (rwa.S)
         * never actually reach this line for a reentrant launch (e.g.
         * aes/gemshlib.c's aes_run_rom_program()) -- gouser()'s own trap-
         * return mechanism (a raw asm jump, invisible to this C code)
         * delivers control straight back to whichever trap #1 call site
         * originally invoked Pexec(), with D0 already holding the exit
         * code xterm()'s own `run->p_dreg[0] = rc;` supplied, bypassing
         * this function's own C-level return entirely.
         *
         * On x86-64, though, proc_go()/gouser() (rwa.c) are ordinary
         * nested C calls with no trap involved (#334's own "no re-trap
         * needed for kernel-internal callers" simplification) -- so this
         * line IS genuinely reached there, once a reentrant launch's own
         * Pterm()/Pterm0() unwinds back via gouser()'s setjmp()/
         * longjmp() pair. By then, xterm() has already reassigned `run`
         * to the parent (this same call's own caller) and stashed the
         * exit code in its p_dreg[0], so returning that instead of
         * (long)p propagates the exit code exactly like the trap-based
         * archs' D0 does -- harmless on m68k/ARM themselves, since they
         * never execute this statement in the first place.
         */
        return run->p_dreg[0];
    case PE_LOAD:
#if CONF_WITH_USER_ASPACE && !CONF_WITH_LEGACY_PEXEC
        /* Only Pexec(200) and the kernel itself stage an image here. A
         * kernel request has no address space to load into: the image is
         * the new process's own (doc/pexec-legacy-modes.txt). */
        if (!replacement && !kernel) return EINVFN;
#endif
        break;
    case PE_LOADGO:
        break;
    default:
        return EINVFN;
    }

    /* we now need to load a file */
    KDEBUG(("BDOS xexec: trying to find %s\n",path));
#if !CONF_WITH_XFS
    if (ixsfirst(path,0,0L)) {
        KDEBUG(("BDOS xexec: command %s not found!!!\n",path));
        return EFILNF;      /*  file not found      */
    }
#endif

    /* Load the header before allocating process memory. Interpreter probes
     * guard disk I/O so their temporary buffers can be freed on failure;
     * the ordinary loader may still return via bdosmain.c's disk longjmp
     * when interpreter support is disabled.
     */
#if CONF_WITH_BINFMT
    rc = binfmt_load_header(path, tail, vectors ? NULL : env ? env : (char *)
#if CONF_WITH_PRIVATE_CLONE
        (uintptr_t)kproc_private_environment(run)
#else
        USERPTR_TO_PTR(run->p_env)
#endif
                           , &hdr, &fh, &interpreter, directory != NULL, vectors);
    if (!rc && interpreter.vector_storage)
        vectors = &interpreter.vectors;
    if (!rc && interpreter.environment) {
        path = interpreter.path;
        tail = interpreter.tail;
        env = interpreter.environment;
    }
#else
    rc = kpgmhdrld(path, &hdr, &fh);
#endif
    if (rc) {
        KDEBUG(("BDOS xexec: kpgmhdrld returned %ld (0x%lx)\n",rc,rc));
        return rc;
    }
#if CONF_WITH_LEGACY_PEXEC
    /* #1018: public mode 3 names an executable and loads a PRG only. An
     * ELF, or an interpreter that resolved to one, is refused here, before
     * an environment or TPA is allocated or any ownership is recorded. */
    if (flag == PE_LOAD && !kernel && !replacement && !kpgm_is_prg()) {
#if CONF_WITH_BINFMT
        binfmt_release(&interpreter);
#endif
        pgm_file_close(fh, NULL);
        return EPLFMT;
    }
#endif

    /* allocate the environment first, depending on memory policy */
#if CONF_WITH_PRG_VECTORS
    if (vectors && kpgm_is_prg()) {
        char *prg_environment;

        if (vectors->entry_type == PTOS_ENTRY_ACCESSORY) {
#if CONF_WITH_BINFMT
            binfmt_release(&interpreter);
#endif
            pgm_file_close(fh, NULL);
            return EPLFMT;
        }
#if CONF_WITH_MULTITHREADING
        prg_environment = kalloc(BINFMT_ENV + 2);
#else
        prg_environment = xmxalloc(BINFMT_ENV + 2, MX_PREFTTRAM);
#endif
        rc = prg_environment ? legacy_pack_vectors(vectors, prg_environment, prg_tail) : ENSMEM;
        env_ptr = rc ? NULL : alloc_env(hdr.h01_flags, prg_environment);
#if CONF_WITH_MULTITHREADING
        kfree(prg_environment);
#else
        if (prg_environment) xmfree(prg_environment);
#endif
        if (rc) {
#if CONF_WITH_BINFMT
            binfmt_release(&interpreter);
#endif
            pgm_file_close(fh, NULL);
            return rc;
        }
        tail = prg_tail;
        vectors = NULL; /* The PRG loader consumes the staged basepage. */
    } else
#endif
    {
        if (vectors && !tail) {
            /* The ELF entry stack carries the explicit vector environment.
             * Its compatibility basepage still owns a valid environment block. */
            static char empty[2];
            tail = empty;
            env = empty;
        }
        env_ptr = alloc_env(hdr.h01_flags, env);
    }
    if (env_ptr == NULL) {
#if CONF_WITH_BINFMT
        binfmt_release(&interpreter);
#endif
        KDEBUG(("BDOS xexec: no memory for environment\n"));
        pgm_file_close(fh, NULL);
        return ENSMEM;
    }
#if CONF_WITH_BINFMT
    if (interpreter.environment) {
        /* The final interpreter name is argv[0] in the generated environment.
         * Use its owned child copy after freeing the temporary argument arena. */
        path = env_ptr + (interpreter.path - interpreter.environment);
        binfmt_release_environment(&interpreter);
    }
#endif

    /* allocate the basepage depending on memory policy */
    needed = hdr.h01_tlen + hdr.h01_dlen + hdr.h01_blen + sizeof(PD);
    p = NULL;
#if KPROC_LEGACY_PRG
    /*
     * A classic PRG gets what TOS gave it: a TPA of the free memory (here at
     * most half of the window, so that the rest stays for its children), which
     * it shrinks with Mshrink() once it has set its stack.
     */
    if (kpgm_is_prg()) {
        LONG all = (LONG)procmem_largest_free();

        if (all > (LONG)KPROC_LEGACY_TPA_MAX)
            all = KPROC_LEGACY_TPA_MAX;
        all -= 16;                  /* (alloc_tpa() adds some) */
        if (all > needed)
            p = (PD *)alloc_tpa(hdr.h01_flags, all, &max);
        if (p)
            max &= ~15L;                /* an aligned p_hitpa: the stack is below it */
    }
#endif
    if (p == NULL) {
#if CONF_WITH_SHARED_EXEC && CONF_WITH_ELF_LOADER
        if (vectors || ((accessory || flag == PE_LOADGO) &&
                        !kpgm_is_prg() && hdr.h01_res1)) {
            /* Keep the initial stack in the child TPA without consuming
             * all remaining GEMDOS memory before it can launch a child. */
            if (needed > 0 && needed <= 0x7fffffffL - DL_SHARED_STACK_SIZE - 15) {
                max = needed + DL_SHARED_STACK_SIZE + 15;
                p = xmxalloc(max, MX_STRAM);
            }
        } else
#endif
            p = (PD *)alloc_tpa(hdr.h01_flags,needed,&max);
    }

    /* if failed, free env_ptr and return */
    if (p == NULL) {
#if CONF_WITH_BINFMT
        binfmt_release(&interpreter);
#endif
        KDEBUG(("BDOS xexec: no memory for TPA\n"));
        xexec_free(env_ptr);
        pgm_file_close(fh, NULL);
        return ENSMEM;
    }

    /* memory ownership - the owner is either the new process being created,
     * or the parent
     */
    owner = (replacement || flag == PE_LOADGO
#if CONF_WITH_MULTITHREADING
             || flag == PE_ASYNC_LOADGO
#endif
            ) ? p : run;
    set_owner(p, owner);
    set_owner(env_ptr, owner);

    /* initialize the fields in the PD structure */
    init_pd_fields(p, tail, max, env_ptr);
    if (!kproc_create(p)) {
#if CONF_WITH_BINFMT
        binfmt_release(&interpreter);
#endif
        xexec_free(env_ptr);
        xexec_free(p);
        pgm_file_close(fh, NULL);
        return ENSMEM;
    }

    /* set the flags (must be done after init_pd) */
    p->p_flags = hdr.h01_flags;
#if KPROC_LEGACY_PRG
    if (kpgm_is_prg())
        kproc_mark_legacy(p);
#endif

#if CONF_WITH_EXEC_REPLACE
    if (replacement) {
        KPROC *image = kproc_retain(p);
        rc = kproc_exec_replacement_load_begin(replacement,image);
        kproc_release(image);
        if (rc != E_OK) {
#if CONF_WITH_BINFMT
            binfmt_release(&interpreter);
#endif
            kproc_destroy(p);
            xexec_free(env_ptr);
            xexec_free(p);
            pgm_file_close(fh, NULL);
            return rc;
        }
    }
#endif
    /* The loaded image and enclosing target belong to this invocation. */
    cur_p = p;

    /* we have now allocated memory, so we need to intercept longjmp. */
#if CONF_WITH_USER_ASPACE || CONF_WITH_SHARED_EXEC
    fs_error_scope_save(loader_error);
#else
    memcpy(bakbuf, errbuf, sizeof(errbuf));
#endif
    if (setjmp(errbuf)) {

        KDEBUG(("Error and longjmp in xexec()!\n"));

        /* free any memory allocated so far & close the file */
#if CONF_WITH_BINFMT
        binfmt_release(&interpreter);
#endif
        kproc_destroy(cur_p);
        xexec_free(USERPTR_TO_PTR(cur_p->p_env));
        xexec_free(cur_p);
        pgm_file_close(fh, NULL);

        /* we still have to jump back to bdosmain.c so that the proper error
         * handling can occur.
         */
#if CONF_WITH_USER_ASPACE || CONF_WITH_SHARED_EXEC
        memcpy(errbuf, fs_error_scope_jump(loader_error), sizeof(errbuf));
        longjmp(errbuf, 1);
#else
        longjmp(bakbuf, 1);
#endif
    }

    /* now, load the rest of the program, perform relocation, close the file */
    rc = kpgmld(cur_p, fh, &hdr, path, vectors,
               CONF_WITH_LEGACY_PEXEC && (flag != PE_LOAD || replacement), accessory);
#if CONF_WITH_BINFMT
    binfmt_release(&interpreter);
#endif
#if KPROC_LEGACY_PRG
    if (rc == E_OK && !kproc_record_legacy_text(cur_p, (ULONG)hdr.h01_tlen)) rc = EPLFMT;
#endif
    /* No later launch/admission/cleanup may retain this loader frame as its
     * disk-error target, especially across nested synchronous Pexec. */
#if CONF_WITH_USER_ASPACE || CONF_WITH_SHARED_EXEC
    fs_error_scope_restore(loader_error);
#endif
    if (rc) {
        KDEBUG(("BDOS xexec: kpgmld returned %ld (0x%lx)\n",rc,rc));
        /* free any memory allocated yet */
        kproc_destroy(cur_p);
        xexec_free(USERPTR_TO_PTR(cur_p->p_env));
        xexec_free(cur_p);

        return rc;
    }

#if CONF_WITH_KPROC
    kproc_set_executable_name(cur_p, path);
#endif
    /* at this point the program has been correctly loaded in memory, and
     * more I/O errors cannot occur, so it is safe now to finish initializing
     * the new process.
     */
    /* Direct launches prepare before taking inherited file/directory
     * references. Managed launches allocate the group before preparation;
     * their later failure path disposes these references explicitly. */
#if CONF_WITH_USER_ASPACE
    if (flag != PE_LOAD
#if CONF_WITH_MULTITHREADING
        && flag != PE_ASYNC_LOADGO
        && !schedule_launch(cur_p)
#endif
        && !prepare_launch(cur_p)) {
#if CONF_WITH_MULTITHREADING
        KSCHED_CLEANUP_SCOPE scope = {0};
        ksched_cleanup_begin(&scope);
#endif
        kproc_destroy(cur_p);
        xexec_free(USERPTR_TO_PTR(cur_p->p_env));
        xexec_free(cur_p);
#if CONF_WITH_MULTITHREADING
        ksched_cleanup_end(&scope);
#endif
        return ENSMEM;
    }
#endif
#if CONF_WITH_XFS || CONF_WITH_USER_ASPACE
#if CONF_WITH_MULTITHREADING
    {
    KSCHED_CLEANUP_SCOPE scope = {0};
    /* A prepared association stays private through inherited-resource
     * acquisition and its complete failure cleanup. */
    ksched_cleanup_begin(&scope);
#endif
#if CONF_WITH_MULTITHREADING && (CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST)
    rc = replacement ? E_OK : (flag == PE_LOADGO && ksched_test_nested_injected(6) ? ENSMEM : init_pd_files(cur_p));
#else
    rc = replacement ? E_OK : init_pd_files(cur_p);
#endif
    if (rc != E_OK) {
#if CONF_WITH_MULTITHREADING
        /* A prepared nested association is still private: retire its THREAD
         * before the PROCESS it is attached to. */
        ksched_nested_cancel(cur_p);
#endif
        kproc_destroy(cur_p);
        xexec_free(USERPTR_TO_PTR(cur_p->p_env));
        xexec_free(cur_p);
#if CONF_WITH_MULTITHREADING
        ksched_cleanup_end(&scope);
#endif
        return rc;
    }
#if CONF_WITH_MULTITHREADING
    ksched_cleanup_end(&scope);
    }
#endif
#else
    if (!replacement) (void)init_pd_files(cur_p);
#endif
#if CONF_WITH_USER_ASPACE && CONF_WITH_LEGACY_PEXEC
    if (flag == PE_LOAD && !replacement)
        hand_over(cur_p);
#endif

    /* invalidate instruction cache for the TEXT segment only
     * programs that jump into their DATA, BSS or HEAP are kindly invited
     * to do their cache management themselves.
     */
    invalidate_instruction_cache(((UBYTE *)cur_p) + sizeof(PD), hdr.h01_tlen);

#if CONF_WITH_MULTITHREADING
    if (flag == PE_ASYNC_LOADGO) {
        rc = directory ? fs_set_process_directory(directory,cur_p) : E_OK;
#if CONF_WITH_USER_ASPACE
        if (rc == E_OK && observe) {
            observed = kproc_retain(cur_p); /* before any task can be published */
            if (!observed) rc = ENSMEM;
        }
#endif
        if (rc == E_OK) {
            if (prepared) rc = ksched_process_prepare(cur_p, deferred, prepared);
            else rc = ksched_spawn(cur_p);
        }
        if (rc < 0) {
            proc_discard_scheduled(cur_p);
#if CONF_WITH_USER_ASPACE
            kproc_release(observed);
#endif
        }
#if CONF_WITH_USER_ASPACE
        else if (observe) *observe = observed; /* kernel output, no fallible work follows */
#endif
        return rc;
    }
#endif
#if CONF_WITH_SHARED_EXEC
    if (vector_launch)
        return (long)cur_p;
#endif
    if (flag != PE_LOAD) {
#if CONF_WITH_MULTITHREADING
        if (schedule_launch(cur_p)) {
            rc = ksched_exec(cur_p, TRUE, &scheduled_result);
            if (rc < 0) proc_discard_scheduled(cur_p);
            return rc < 0 ? rc : scheduled_result;
        }
#endif
        proc_go(cur_p, 0);
#if CONF_WITH_USER_ASPACE
        /* Returns here, unlike without CONF_WITH_USER_ASPACE (see the PE_GO case above), once
         * the child has exited: its exit code is in the launcher's D0. */
        return run->p_dreg[0];
#endif
    }
    return (long)cur_p;
}

/* initialize the structure fields */
static void init_pd_fields(PD *p, char *tail, long max, char *envptr)
{
    int i;
    char *b;

    /* first, zero it out */
    bzero(p, sizeof(PD)) ;

    /* memory values
     *
     * PTR_TO_USERPTR(), not the unchecked cast: p itself comes from
     * alloc_tpa(), whose CONF_WITH_PROCMEM branch (bdos/proc.c) already draws
     * from procmem's low, sub-4GiB window (bios/machine/
     * pc-x86_64/memory.c), so this can never truncate on that arch. */
    p->p_lowtpa = PTR_TO_USERPTR((UBYTE *)p);              /*  M01.01.06   */
    p->p_hitpa  = PTR_TO_USERPTR((UBYTE *)p  +  max);      /*  M01.01.06   */
    proc_align_stack(p);
    /* Same reasoning as p_lowtpa/p_hitpa above: p_cmdlin is a field
     * within p itself, and envptr comes from alloc_env(), whose own
     * CONF_WITH_PROCMEM branch (bdos/proc.c) likewise draws from
     * procmem_alloc() rather than xmxalloc()'s higher-half pool
     * (see #360). */
    p->p_xdta = PTR_TO_USERPTR((DTA *) p->p_cmdlin);       /* default p_xdta is p_cmdlin */
    p->p_env = PTR_TO_USERPTR(envptr);

    /* copy tail */
    b = &p->p_cmdlin[0];
    for (i = 0; (i < PDCLSIZE) && (*tail); i++)
        *b++ = *tail++;

    *b++ = 0;
}

/* duplicate files: a Pexec child gets every descriptor of its parent
 * (exec_all), the clone factory's COPY_STANDARD_HANDLES only handles 0..2.
 * Without PROCESS-local files both share the legacy global table. */
static LONG init_pd_standard_files_from(PD *p, PD *source, BOOL exec_all)
{
    int i;
    LONG error = E_OK, rc;
#if CONF_WITH_PROCESS_FILES
    if (process_files_managed(p))
        return process_files_inherit(p,source,
            exec_all ? PROCESS_FILES_DESCRIPTORS : PROCESS_FILES_STANDARD);
#else
    (void)exec_all;
#endif

    /* Preserve existing Pexec inheritance while allowing checked factory use. */
    for (i = 0; i < NUMSTD; i++) {
        WORD h = PD_UFT(source)[i];
        if (h > 0) {
            rc = ixforce(i, h, p);
            if (rc < 0 && error == E_OK) error = rc;
        }
        else
            PD_UFT(p)[i] = h;
    }

    return error;
}

static LONG init_pd_cwd_from(PD *p, PD *source)
{
#if CONF_WITH_XFS
    return xfs_cwd_inherit(p, source);
#else
    int i, dn;
    for (i = 0; i < NUMCURDIR; i++) {
        dn = PD_CURDIR(source)[i];
        if (dn >= NCURDIR) return EIMBA;
        if (dn && dirtbl[dn].dnd && dirtbl[dn].use == 0x7fff) return ENSMEM;
    }
    for (i = 0; i < NUMCURDIR; i++) {
        dn = PD_CURDIR(source)[i];
        if (dn && !dirtbl[dn].dnd) dn = 0; /* invalidated media: root */
        if (dn) dirtbl[dn].use++;
        PD_CURDIR(p)[i] = dn;
    }
    PD_CURDRV(p) = PD_CURDRV(source);
    return E_OK;
#endif
}

static LONG init_pd_files(PD *p)
{
#if CONF_WITH_XFS || CONF_WITH_USER_ASPACE
    LONG rc = init_pd_cwd_from(p, run);
    if (rc != E_OK) return rc;
#else
    (void)init_pd_cwd_from(p, run);
#endif
    /* A PROCESS-local child must not start without its parent's descriptors
     * (redirected standard handles included): its caller disposes the new
     * PROCESS on failure. The legacy global table keeps its best effort. */
#if CONF_WITH_PROCESS_FILES
    if (process_files_managed(p)) {
        rc = init_pd_standard_files_from(p, run, TRUE);
        if (rc != E_OK) {
            /* Its caller only disposes the PROCESS: give the directories back
             * here, and leave no slot to release twice. */
            WORD i;
            release_pd_cwd(p);
            for (i = 0; i < NUMCURDIR; i++) PD_CURDIR(p)[i] = 0;
        }
        return rc;
    }
#endif
    (void)init_pd_standard_files_from(p, run, TRUE);
    return E_OK;
}

#if CONF_WITH_USER_ASPACE
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_PRIVATE_CLONE_TEST || CONF_WITH_PROCESS_FILES_TEST
static UWORD clone_factory_fail_stage;
void proc_clone_factory_test_fail_after(UWORD stage) { clone_factory_fail_stage = stage; }
static BOOL clone_factory_injected(UWORD stage)
{
    if (clone_factory_fail_stage != stage) return FALSE;
    clone_factory_fail_stage = 0;
    return TRUE;
}
#else
#define clone_factory_injected(stage) FALSE
#endif

LONG proc_create_clone_process(KPROC *source, UWORD resources, KPROC **result)
{
    static const char empty_environment[2] = { 0, 0 };
    PD *parent, *p = NULL;
    char *env;
    LONG size, error = ENSMEM;
    KPROC *process;

    if (!result || *result || (resources & ~PROC_CLONE_RESOURCE_MASK)) return EINVAL;
#if CONF_WITH_PROCESS_FILES
    /* Full descriptor snapshots belong to the publication transaction. */
    if (resources & (PROC_CLONE_COPY_FILES | PROC_CLONE_COPY_DESCRIPTORS)) return EINVAL;
#endif
    parent = kproc_live_pd(source);
    if (!parent) return EACCDN;
    /* Existing allocation helpers map their temporary construction buffers in
     * run. Restrict this first factory to its actual calling PROCESS rather
     * than switching global execution identity or borrowing a foreign PD. */
    if (parent != run) return EINVFN;
    env = alloc_env(PF_STANDARD, (char *)empty_environment);
    if (!env) return ENSMEM;
    if (clone_factory_injected(1)) goto raw_failed;
    p = (PD *)alloc_tpa(PF_STANDARD, sizeof(PD), &size);
    if (!p || clone_factory_injected(2)) goto raw_failed;
    init_pd_fields(p, "", size, env);
    p->p_flags = PF_STANDARD;
    set_owner(p, p); set_owner(env, p);
    if (!kproc_create(p)) goto raw_failed;
    process = kproc_retain(p); /* freshly created lookup: exactly one ref */
    if (!process) panic("clone factory: missing new identity");
    if (clone_factory_injected(3)) goto record_failed;
    error = kproc_clone_inherit_identity(process, source);
    if (error != E_OK) goto record_failed;
    if (resources & PROC_CLONE_COPY_STANDARD_HANDLES) {
        error = init_pd_standard_files_from(p, parent, FALSE);
        if (error != E_OK) goto record_failed;
    }
    error = ENSMEM;
    if (clone_factory_injected(4)) goto record_failed;
    if (resources & PROC_CLONE_COPY_CWD) {
        error = init_pd_cwd_from(p, parent);
        if (error != E_OK) goto record_failed;
    }
    error = ENSMEM;
    if (clone_factory_injected(5)) goto record_failed;
    /* No image staging and no loader grant survives resource construction. */
    kproc_unborrow(env); kproc_unborrow(p);
    *result = process;
    return E_OK;
record_failed:
    proc_dispose_process(process);
    kproc_release(process);
    return error;
raw_failed:
    xexec_free(env);
    if (p) xexec_free(p);
    return ENSMEM;
}
#endif

/* allocate the environment, in ST RAM or alternate RAM, according to the header flags */
static char *alloc_env(ULONG flags, char *env)
{
    char *new_env;
    int size;

    /* determine the env size */
    if (env == NULL)
#if CONF_WITH_PRIVATE_CLONE
        env = (char *)(uintptr_t)kproc_private_environment(run);
#else
        env = (char *)USERPTR_TO_PTR(run->p_env);
#endif
    size = (proc_envsize(env) + 1) & ~1;  /* must be even */

    /* allocate it */
#if CONF_WITH_PROCMEM
    /*
     * Same reasoning as alloc_tpa()'s own CONF_WITH_PROCMEM branch
     * above: xmxalloc()'s ffit()/pmd free list is ultimately built from
     * membot/memtop, which point into _end_os_stram -- an ordinary
     * higher-half kernel symbol, so memory it hands out cannot be
     * stored in a PD's USERPTR_T-typed p_env field without truncation
     * (#360: this is exactly the bug that field's own corruption turned
     * out to be, before this fix). Route through the same dedicated low
     * pool alloc_tpa() already uses instead: an environment string is
     * conceptually just as much "this process's own low memory" as its
     * TPA is, and bdos/umem.c's set_owner()/xmfree() already handle an
     * address outside every known MPB gracefully (see alloc_tpa()'s own
     * comment), exactly what happens for memory from this same pool.
     */
    new_env = (char *)procmem_alloc(size, PROCMEM_ZERO);
#if CONF_WITH_USER_ASPACE
    /* built below under the launcher's page tables: lend it to a launcher
     * with an address space of its own */
    if (new_env && !kproc_borrow(run, new_env)) {
        if (!procmem_free(new_env)) panic("failed environment borrow retained allocation");
        new_env = NULL;
    }
#endif
#else
    new_env = xmxalloc(size, (flags&PF_TTRAMLOAD) ? MX_PREFTTRAM : MX_STRAM);
#endif
    if (new_env)
    {
        memcpy(new_env, env, size);     /* copy it */
    }

    return new_env;
}

/*
 * allocate the TPA
 *
 * we first determine if ST RAM and/or alternate RAM is available for
 * allocation, based on the flags, the amount of RAM required and
 * the presence or absence of TT RAM.
 *
 * if no types are available (the requested amount is too large), we
 * return NULL.
 *
 * if only one type of RAM is available, we allocate it & return a
 * pointer to it.
 *
 * if both types are available, we normally allocate in alternate RAM
 * *except* if the amount of ST RAM is greater than the amount of
 * alternate RAM.  In this case, we use a tiebreaker: bits 31-27
 * of the flags field plus 1 is taken as a 4-bit number, which is
 * multiplied by 128K and added to the base amount needed to get a
 * "would like to have" amount.  If this amount is larger than the
 * amount of alternate RAM, then we allocate in ST RAM.
 *
 * Reference: TT030 TOS Release Notes, Third Edition, 6 September 1991,
 * pages 29-30.
 *
 * returns: ptr to allocated memory (NULL => failed)
 *          updates 'avail' with the size of allocated memory
 */

static UBYTE *alloc_tpa(ULONG flags,LONG needed,LONG *avail)
{
    MD *md;
    LONG st_ram_size;
    BOOL st_ram_available = FALSE;

#if CONF_WITH_PROCMEM
    /*
     * Process memory comes from the procmem window: there is no ST/alternate-RAM distinction to route through
     * ffit()/pmd/pmdalt at all -- and, more fundamentally, membot/
     * memtop (what pmd's free list is ultimately built from) point into
     * _end_os_stram, an ordinary higher-half kernel symbol that cannot
     * be forced low without an unrelated relocation overflow (see
     * procmem.c's own comment on x86_64_low_tpa_init() for why). Route
     * through that dedicated low pool instead.
     *
     * needed+15, not needed: init_pd_fields() (below) rounds p_hitpa
     * (p+max) down to the nearest address satisfying the SysV/x32 ABI's
     * process-entry stack alignment, losing up to 15 bytes -- allocate
     * that much extra slack up front and report the padded size as
     * *avail, so an ELF whose own size exactly equals `needed` still
     * gets a tpalen at least that large after rounding (elf_pgmld()
     * would otherwise wrongly reject an exact-fit image with ENSMEM;
     * Copilot's review of #356 caught this).
     */
    {
        UBYTE *low = procmem_alloc(needed + 15, PROCMEM_ZERO);

#if CONF_WITH_USER_ASPACE
        if (low && !kproc_borrow(run, low)) {   /* see alloc_env() */
            if (!procmem_free(low)) panic("failed TPA borrow retained allocation");
            low = NULL;
        }
#endif
        if (low)
            *avail = needed + 15;
        return low;
    }
#endif

    st_ram_size = (LONG)(uintptr_t)ffit(-1L, &pmd);
    if (st_ram_size >= needed)
        st_ram_available = TRUE;

#if CONF_WITH_ALT_RAM
    {
        LONG alt_ram_size = 0L, tpasize;
        BOOL alt_ram_available = FALSE;

        if (has_alt_ram && (flags & PF_TTRAMLOAD)) {
            alt_ram_size = (LONG)(uintptr_t)ffit(-1L, &pmdalt);
            if (alt_ram_size >= needed)
                alt_ram_available = TRUE;
        }

        if (st_ram_available && alt_ram_available && (st_ram_size > alt_ram_size)) {
            tpasize = (((flags >> 28) & 0x0f) + 1) * TPASIZE_QUANTUM;
            if (needed+tpasize > alt_ram_size)
                alt_ram_available = FALSE;  /* force allocation in ST RAM */
        }

        if (alt_ram_available) {
            *avail = alt_ram_size;
            md = ffit(alt_ram_size, &pmdalt);
            return md->m_start;
        }
    }
#endif

    if (st_ram_available) {
        *avail = st_ram_size;
        md = ffit(st_ram_size, &pmd);
        return md->m_start;
    }

    return NULL;
}

/* proc_go launches the new process by creating the right data
 * structure in memory, then pretending resuming from an ordinary
 * BDOS call by calling gouser().
 *
 * Here is an excerpt of gouser() from rwa.S:
 * _gouser:
 *   move.l  _run,a5
 *   move.l  d0,0x68(a5)
 *   move.l  0x7c(a5),a6     // stack pointer (maybe usp, maybe ssp)
 *   move.l  (a6)+,a4        // other stack pointer
 *   move.w  (a6)+,d0
 *   move.l  (a6)+,a3        // retadd
 *   movem.l (a6)+,d1-d7/a0-a2
 *   btst    #13,d0
 *   jne     retsys          // a6 is (user-supplied) system stack
 *   move.l  a4,sp
 *   move.l  a6,usp
 * gousr:
 *   move.l  a3,-(sp)
 *   move    d0,-(sp)
 *   movem.l 0x68(a5),d0/a3-a6
 *
 */

/* Shared launcher entry for a new PROCESS or an already prepared THREAD. */
static void proc_enter_user(WORD entry_type)
{
#if ARCH_X86_64
    gouser_entry(entry_type);
#else
    (void)entry_type;
#if ARCH_ARM && !CONF_WITH_USER_ASPACE
    /* gouser() would store whatever r0 happens to hold over the basepage
     * proc_launch_prepare() put there for the new process to find in r0 */
    termuser();
#else
    gouser();
#endif
#endif
}

static void proc_go(PD *p, WORD entry_type)
{
#if CONF_WITH_MULTITHREADING
    PD *controller=ksched_launch_controller(p);
#endif
    KDEBUG(("BDOS xexec: trying to load (and execute) a process on %p ...\n",p->p_tbase));
    /* PTR_TO_USERPTR(), not the unchecked cast: `run` here is always
     * either a real, alloc_tpa()'d PD or the first process's parent,
     * initial_basepage (bdosmain.c) -- also low on x86-64 since #360's
     * review (bdosmain.c's osinit_after_xmaddalt() now allocates it from
     * the same pool). Checked because xterm()/ixterm() widen p_parent
     * back and dereference it on every Pterm(), so a truncated value
     * here would fault there instead of trapping at the point of
     * corruption. */
#if CONF_WITH_MULTITHREADING
    p->p_parent=PTR_TO_USERPTR(controller ? controller : run);
#else
    p->p_parent = PTR_TO_USERPTR(run);
#endif
#if CONF_WITH_KPROC
#if CONF_WITH_MULTITHREADING
    if (!controller && !kproc_clone_startup(p))
#endif
        kproc_set_parent(p, run);   /* clone parent retain was prepared before commit */
#endif
#if CONF_WITH_USER_ASPACE
    /* A ring-3 process cannot see its launcher's basepage, nor the
     * launcher's own: it gets read-only copies at a fixed address instead. */
    if (kproc_ancestors_va(p))
        p->p_parent = PTR_TO_USERPTR_UNCHECKED((PD *)(uintptr_t)kproc_ancestors_va(p));
#endif

    proc_launch_prepare(p, &supstk[SUPSIZ]);   /* arch: launch.c */

    /* the new process is the one to run */
#if CONF_WITH_MULTITHREADING
    /* No-fail: a prepared nested execution becomes this carrier's innermost
     * owner, with the enclosing owner and launcher chain recorded. */
    ksched_nested_enter(p);
#endif
#if CONF_WITH_KPROC
    kproc_mark_started(p);
#endif
    run = (PD *)p;

    proc_enter_user(entry_type);
}

#if CONF_WITH_MULTITHREADING
LONG proc_prepare_scheduled(PD *p)
{
    if (!kproc_unlaunched(p)) return EIMBA;
    return kproc_prepare_async(p,run,ksched_controller_pd()) ? E_OK : ENSMEM;
}
LONG proc_start_scheduled(PD *p, BOOL take_ownership)
{
    if (ksched_sibling_launch(p)
#if CONF_WITH_EXEC_REPLACE
        || ksched_exec_handoff_launch(p)
#endif
       ) {
        /* Existing PROCESS: do not reset parent, loader state or start time.
         * The existing launcher consumes this task's independent startup. */
        run = p;
        proc_enter_user(0);
        return run->p_dreg[0];
    }
    if (!kproc_unlaunched(p) || !kproc_user_root(p)) return EIMBA;
    if (take_ownership) {
        set_owner(p, p);
        set_owner(USERPTR_TO_PTR(p->p_env), p);
    }
    proc_go(p, 0);
    return run->p_dreg[0];
}
#endif

#if ARCH_X86_64
LONG proc_prepare_accessory(PD *p)
{
    if (!kproc_unlaunched(p))
        return EIMBA;
    return kproc_prepare_user(p, run) ? E_OK : ENSMEM;
}

LONG proc_start_accessory(PD *p)
{
    if (!kproc_unlaunched(p) || !kproc_user_root(p))
        return EIMBA;
    set_owner(p, p);
    set_owner(USERPTR_TO_PTR(p->p_env), p);
    proc_go(p, ENTRY_ACCESSORY);
    return run->p_dreg[0];
}

#endif

#if ARCH_X86_64 || CONF_WITH_MULTITHREADING
void proc_discard_scheduled(PD *p)
{
#if CONF_WITH_USER_ASPACE
    KPROC *process;
#if CONF_WITH_MULTITHREADING
    KSCHED_CLEANUP_SCOPE scope={0};
    ksched_cleanup_begin(&scope);
#endif
    process=kproc_unlaunched(p)?kproc_retain(p):NULL;
    if (process) {
        if (!kproc_prepare_discard(process)) panic("unstarted allocation disposal authentication failed");
        proc_dispose_process(process);
        kproc_release(process);
    }
#if CONF_WITH_MULTITHREADING
    ksched_cleanup_end(&scope); /* enclosing launch cleanup owns the checkpoint */
#endif
#else
    if (!kproc_unlaunched(p)) return;
    set_owner(p,p);set_owner(USERPTR_TO_PTR(p->p_env),p);
    proc_dispose_detached(p);
#endif
}
#endif

#if ARCH_X86_64
void proc_discard_accessory(PD *p)
{
    proc_discard_scheduled(p);
}

void proc_dispose_detached(PD *p)
{
#if CONF_WITH_USER_ASPACE
    proc_dispose_retained(p);
#else
    proc_release_resources(p, FALSE);
#endif
}
#endif

#if CONF_WITH_USER_ASPACE
void proc_dispose_retained(PD *p)
{
    KPROC *process = kproc_retain(p);
    if (!process)
        return;
    proc_dispose_process(process);
    kproc_release(process);
}

void proc_dispose_process(KPROC *process)
{
    PD *p;
    UWORD status = 0;
    BOOL complete;
    if (!kproc_begin_disposal(process, &p))
        return;
    complete = kproc_pending_completion(process, &status);
#if CONF_WITH_X86_64_MEMTEST
    x86_64_memtest_disposal_committed(p);
#endif
    if (complete) {
        kproc_complete(p, status);
#if CONF_WITH_MULTITHREADING
        ksched_exiting(p, status);
#endif
    }
    proc_release_resources(p, FALSE);
    kproc_finish_discard_allocations(process);
#if CONF_WITH_MULTITHREADING
    if (complete)
        ksched_exited_identity(process, p);
#endif
    kproc_publish_observers(process);
}

/* The launcher calls this only after leaving the child's syscall stack and
 * restoring its own address space. The retained identity owns no stack. */
void proc_finalize_exit(KPROC *process, UWORD status, BOOL resident, ULONG resident_len)
{
    PD *p;
    FS_ERROR_STATE saved_error;
#if CONF_WITH_MULTITHREADING
    BOOL managed, nested;
#endif

    /* Only the disk-error unwinder is supported by cleanup callbacks.
     * kdos_fclose catches recoverable errors locally. An escaping disk error
     * violates the no-unwind contract of the remaining teardown callbacks:
     * do not retry a partially committed cleanup or return to a stale trap.
     * On this fatal path consume the caller's handoff reference ourselves;
     * panic must not return. Arbitrary private longjmp targets are forbidden.
     */
    saved_error = *fs_error_current();
    if (setjmp(errbuf)) {
        *fs_error_current() = saved_error;
#if CONF_WITH_PROCMEM
        proc_resident_pd = NULL;
        proc_resident_len = 0;
#endif
        kproc_release(process);
        panic("exit finalization: cleanup callback escaped");
    }
    if (!kproc_commit_exit_handoff(process, &p))
        panic("invalid exit handoff");
    kproc_complete(p, status);
#if CONF_WITH_MULTITHREADING
    managed = ksched_finalizing_process(process);
    ksched_exiting(p, status);
#endif
#if CONF_WITH_PROCMEM
    if (resident) {
        proc_resident_pd = p;
        proc_resident_len = resident_len;
    }
#else
    UNUSED(resident);
    UNUSED(resident_len);
#endif
    proc_release_resources(p, TRUE);
#if CONF_WITH_MULTITHREADING
    ksched_exited_identity(process, p);
    /* Nested THREAD ownership can be the final KASPACE/allocation pin.
     * Retire it after the launcher has stopped, before making completion
     * observable. The caller's handoff reference keeps PROCESS alive. */
    nested = ksched_nested_leave(process);
#endif
#if CONF_WITH_MULTITHREADING
    if (!managed)
#endif
        kproc_publish_observers(process);
#if CONF_WITH_MULTITHREADING && (CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST)
    if (nested) ksched_test_nested_published(process);
#endif
#if CONF_WITH_MULTITHREADING
    UNUSED(nested);
#endif
    *fs_error_current() = saved_error;
}

BOOL proc_prepare_completion(KPROC *process, struct kthread *thread, UWORD status)
{
#if CONF_WITH_MULTITHREADING
    /* Runnable scheduler integration must account for task completion,
     * orphaning and its separate stack handoff before using this path. */
    if (ksched_active())
        return FALSE;
#endif
    if (!kproc_request_completion(process, thread, status))
        return FALSE;
    return TRUE;
}
#endif


/*
 * x0term - (Pterm0) terminate current process
 *
 * terminates the calling process and returns to the parent process
 * with a return code of zero
 */
void x0term(void)
{
    xterm(0);
}

/*
 * xterm - (Pterm) terminate current process
 *
 * terminate the current process and transfer control to the calling
 * process.  All files opened by the terminating process are closed.
 *
 * Function 0x4C        p_term
 */
void xterm(UWORD rc)
{
    PFVOID userterm;
    PD *p = run;
#if CONF_WITH_USER_ASPACE
    KPROC *fallback_observer = NULL;
#if CONF_WITH_MULTITHREADING
    KPROC *exit_identity;
#endif
#endif
#if CONF_WITH_MULTITHREADING
    KTHREAD *thread = ksched_exit_thread(p);
    if (ksched_cleanup_active()) panic("nonreturning termination inside protected cleanup");
#if CONF_WITH_MULTITHREADING
    if (thread) {
        ksched_enter_exit(p);
        (void)kproc_group_status(kthread_process(thread), &rc);
    }
#endif
#endif

#if CONF_WITH_USER_ASPACE
#if CONF_WITH_MULTITHREADING
    kproc_require_exit_thread(p, thread);
#else
    kproc_require_no_threads(p);
#endif
#endif
#if CONF_WITH_X86_64_MEMTEST && CONF_WITH_USER_CALLBACKS
    x86_64_memtest_callback_exit(p, rc);
#endif

#if CONF_WITH_MULTITHREADING
    if (!thread || (kproc_thread_is_sole(kthread_process(thread), thread)
#if CONF_WITH_SIGNALS
                    && !kproc_signal_killed(kthread_process(thread))
#endif
                   ))
#endif
    {
        userterm = (PFVOID)Setexc(0x102, (long)-1L);
        protect_v((PFLONG)userterm); /* process-wide hook, preserving d2/a2 */
    }
#if CONF_WITH_USER_ASPACE
    {
        BOOL resident = FALSE;
        ULONG resident_len = 0;
#if CONF_WITH_PROCMEM
        if (proc_resident_pd == p) {
            resident = TRUE;
            resident_len = proc_resident_len;
        }
#endif
        if (proc_defer_exit(p, rc, resident, resident_len)) {
#if CONF_WITH_PROCMEM
            if (resident) proc_resident_pd = NULL;
#endif
            run = kproc_get_parent(p);
            run->p_dreg[0] = rc;
            termuser();
        }
    }
#endif
#if CONF_WITH_USER_ASPACE
    /* A backend-associated execution must leave through its verified launcher
     * handoff. Never fall back to in-context teardown of an attached thread. */
    kproc_require_no_threads(p);
    if (!kproc_begin_exit(p))
        panic("xterm: process disposal already committed");
    fallback_observer = kproc_retain(p);
    if (!fallback_observer) panic("fallback observer retention failed");
#if CONF_WITH_MULTITHREADING
    exit_identity = fallback_observer; /* Borrowed from local or launcher ownership. */
#endif
    if (proc_defer_observer(p, fallback_observer)) fallback_observer = NULL;
#endif
#if CONF_WITH_KPROC
    kproc_complete(p, rc);
#endif
#if CONF_WITH_MULTITHREADING
    ksched_exiting(p, rc);
#endif
#if CONF_WITH_KPROC
    /* not run->p_parent: that field is in the process's own writable
     * memory, and run->p_dreg[0] is written through the result below */
    run = kproc_get_parent(p);
#else
    run = (PD *)USERPTR_TO_PTR(run->p_parent);
#endif
    proc_release_resources(p, TRUE);
#if CONF_WITH_MULTITHREADING
    /* All process resources are gone. No cleanup can return to the caller
     * through the disk-error handler after making its successor runnable. */
    ksched_exited_identity(exit_identity, p);
#endif
    /* gouser() will store the current value of D0 in the active PD
     * so it cannot be used here. See proc_go() above.
     * termuser() will enter the gouser() code at the proper place.
     * sep 2005 RCL
     */
#if CONF_WITH_USER_ASPACE
    /* A kernel-code child has no separate syscall stack. User children defer
     * this publication to their retained launcher, after stack reclamation. */
    if (fallback_observer) {
        kproc_publish_observers(fallback_observer);
        kproc_release(fallback_observer);
    }
#endif
    run->p_dreg[0] = rc;
    termuser();
}


#if CONF_WITH_USER_ASPACE
void proc_fault(const char *cause, UQUAD code, UQUAD address, UQUAD pc, UQUAD sp)
{
    ULONG word[4];

    kcprintf("process fault: %s code=0x%lx addr=0x%lx pc=0x%lx sp=0x%lx\n",
             cause, (long)code, (long)address, (long)pc, (long)sp);
#if CONF_WITH_MULTITHREADING
    ksched_fault(run, 11); /* Keep a specific CPU/paging signal if already recorded. */
#else
    kproc_note_fault(run, 11);
#endif
#if CONF_WITH_USER_CALLBACKS
    user_callback_fault();
#endif
    if (kproc_copy_from_user(word, sp, sizeof(word)))
        kcprintf("  stack: 0x%lx 0x%lx 0x%lx 0x%lx\n",
                 (long)word[0], (long)word[1], (long)word[2], (long)word[3]);
    xterm((UWORD)-1);
}
#endif

/*
 * xtermres - Function 0x31 (Ptermres)
 */
long xtermres(long blkln, WORD rc)
{
#if CONF_WITH_MULTITHREADING
    KTHREAD *thread = ksched_exit_thread(run);
    if (thread && !kproc_thread_is_sole(kthread_process(thread), thread))
        return EACCDN;
#endif
#if ARCH_X86_64
    /* An accessory is owned by the AES session and must drain on restart. */
    if (x86_64_process_is_accessory())
        return EACCDN;
#endif
    xsetblk(0,run,blkln);

    reserve_blocks(run, &pmd);
#if CONF_WITH_ALT_RAM
    if (has_alt_ram)
        reserve_blocks(run, &pmdalt);
#endif
#if CONF_WITH_PROCMEM
    /* The window's blocks are not MPB descriptors, so xsetblk() above cannot
     * shrink them: xterm() does it, and makes the rest resident, once the
     * address space that maps them is destroyed. */
    proc_resident_pd = run;
    proc_resident_len = (ULONG)blkln;
#endif
    xterm(rc);
}
