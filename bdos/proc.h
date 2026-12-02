/*
 * proc.h - processes defines
 *
 * Copyright (C) 2001-2022 The EmuTOS development team.
 *
 * Authors:
 *  LVL   Laurent Vogel
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#ifndef PROC_H
#define PROC_H

#include "pghdr.h"
#include "pgmfile.h"

/*
 *  process management
 */

/*
 * in proc.c
 */

long xexec(WORD, char *, char *, char *);
WORD proc_envsize(const char *env);
struct dl_start_vectors;
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST
long xexec_selftest(WORD, char *, char *, char *);
#endif
#if ARCH_ARM && !CONF_WITH_USER_ASPACE
/* Called only from the kernel's reentrant ARM launch veneer. */
long arm_kernel_exec(const long *args);
#endif
#if CONF_WITH_PEXECVE
LONG xpexecve(WORD mode, UQUAD path, UQUAD argv, UQUAD envp);
#endif
#if CONF_WITH_USER_ASPACE && CONF_WITH_MULTITHREADING
struct kproc;
/* Trusted Pexec(100) with an optional explicit CWD and mandatory observer.
 * Kernel-owned empty output handle; acquired before scheduler publication.
 * Load/CWD/admission errors preserve output. No GUI session/token or reaping.
 * Existing loader paths/environment and bounded no-unwind cleanup apply. */
long proc_exec_observe(char *path, char *tail, char *environment, char *directory,
                       struct kproc **observer);
/* Same loader and observer acquisition, but hold a private scheduler admission.
 * Success transfers the image to *prepared and returns E_OK, not a PID. Caller
 * must publish or cancel it exactly once; output references are kernel-owned.
 * Failure leaves both outputs empty and reclaims the unstarted image. */
long proc_exec_prepare(char *path, char *tail, char *environment, char *directory, ULONG policy,
                       struct kproc **observer, void **prepared, const struct dl_start_vectors *vectors);
#endif
void x0term(void);
void xterm(UWORD rc)  NORETURN ;
#if CONF_WITH_USER_ASPACE
/* Request disposal of the currently live PD. Callers must not retain this
 * pointer for retries after cleanup: its address may be reused. */
void proc_dispose_retained(PD *pd);
struct kproc;
/* Identity-based request: a retained identity is safe even after PD reuse.
 * Final cleanup must run from a safe execution stack. */
void proc_dispose_process(struct kproc *process);
struct kthread;
/* Internal preparation for kthread_complete(), which immediately reaps the
 * sole stopped association. Legacy untracked kernel parents must stay valid;
 * native scheduler integration is rejected while it is active. */
BOOL proc_prepare_completion(struct kproc *process, struct kthread *thread, UWORD status);
#endif
long xtermres(long blkln, WORD rc);

#if CONF_WITH_USER_ASPACE
void mark_kernel_code_pd(PD *p);
BOOL take_kernel_code_pd(PD *p);
#endif
#if CONF_WITH_USER_ASPACE
/* The running process faulted (the architecture's exception handler calls
 * this): report it and end just that process, as Pterm(-1) would, so that its
 * launcher resumes and the kernel carries on.  `cause` names the fault, `code`
 * is the architecture's own detail (an error code), `address` the address
 * accessed, `pc` the instruction, `sp` the stack pointer.  Called with the
 * process's address space still in use; never returns. */
void proc_fault(const char *cause, UQUAD code, UQUAD address, UQUAD pc, UQUAD sp) NORETURN;
#endif

/*
 * in kpgmld.c
 */

LONG kpgmhdrld(char *s, PGMHDR01 *hd, PGM_FILE *h);
BOOL kpgm_is_prg(void);
#if CONF_WITH_BINFMT
#include "binfmt.h"
struct disk_error;
LONG kpgmhdrld_error(char *s, PGMHDR01 *hd, PGM_FILE *h, struct disk_error *error);
BOOL kpgm_can_interpret(void);
LONG binfmt_load_header(char *path, char *tail, char *environment,
                       PGMHDR01 *header, PGM_FILE *handle, BINFMT_LAUNCH *launch,
                       BOOL qualify, const DL_START_VECTORS *vectors);
#endif
/* Use standard ELF entry for trusted vectors or a legacy m68k ELF launch.
 * Internal load-only callers can still prepare the classic entry. */
LONG kpgmld(PD *p, PGM_FILE h, PGMHDR01 *hd, const char *filename,
            const struct dl_start_vectors *vectors, BOOL legacy_elf_vectors,
            BOOL accessory);

#if CONF_WITH_ELF_LOADER
/*
 * in elfld.c
 */
LONG elf_pgmhdrld(PGM_FILE h, PGMHDR01 *hd, BOOL *foreign);
#if CONF_WITH_USER_ASPACE
LONG elf_pgmld(PGM_FILE h, PD *p, const char *filename, const struct dl_start_vectors *vectors,
               BOOL legacy_elf_vectors);
#elif CONF_WITH_SHARED_EXEC
LONG elf_pgmld(PGM_FILE h, PD *p, const char *filename, const struct dl_start_vectors *vectors,
               BOOL legacy_elf_vectors, BOOL accessory);
#else
LONG elf_pgmld(PGM_FILE h, PD *p);
#endif
#endif

#if DETECT_NATIVE_FEATURES
LONG kpgm_relocate( PD *p, long length); /* SOP */
#endif

/*
 * in rwa.S (or, on x86-64, rwa.c -- see that file's own header comment)
 *
 * On m68k/ARM gouser() never returns from this specific call in the ordinary
 * sense: control resumes later via termuser()'s raw-asm jump. On x86-64, a
 * "kernel-code process" launch (aes/gemshlib.c's aes_run_rom_program())
 * is an ordinary nested C call with no trap involved, gouser() DOES
 * genuinely return via setjmp()/longjmp() once the launched process
 * calls Pterm().
 */
#if CONF_WITH_USER_ASPACE
void gouser(void);
#else
void gouser(void) NORETURN;
#endif
void termuser(void)  NORETURN;

/*
 * in bdos/arch/<arch>/launch.c
 *
 * proc_align_stack() rounds p_hitpa, the initial stack pointer of the
 * process, as the architecture's entry convention needs.
 * proc_launch_prepare() builds the state gouser() resumes the new process
 * from; super_sp is the top of the shared supervisor stack.
 */
void proc_align_stack(PD *p);
void proc_launch_prepare(PD *p, void *super_sp);

/*
 * Where a program image is in its TPA: on ARM the ELF loader (elfld.c)
 * relocates it by a multiple of 16 bytes, which it moves it up by (up to 15
 * bytes) from the first byte after the basepage, so that the 8 byte aligned
 * data the compiler assumes still is.  The TPA of such an image holds that
 * much more (the gap counts as text length).
 */
#ifdef __arm__
#define PROG_IMAGE_ALIGN 16UL
#else
#define PROG_IMAGE_ALIGN 1UL
#endif

#if CONF_WITH_MULTITHREADING
LONG proc_shared_vm_exec(PD *staged,BOOL asynchronous);
#endif
#endif /* PROC_H */
