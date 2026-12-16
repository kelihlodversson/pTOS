/*
 * mintproc.c - the MiNT process calls pTOS can give
 *
 * Process ids, the user and group ids, the audit id, the priority, resource usage
 * and the current directory as a string. A kernel PROCESS owns its identity
 * and credentials. pTOS keeps a priority value for MiNT callers. What it
 * cannot honour is left to osif()'s EINVFN (Dlock: volume locking is not
 * implemented; Pnice has no scheduling effect). See doc/mint-calls.txt.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "emutos.h"
#include "string.h"
#include "fs.h"
#include "gemerror.h"
#include "kproc.h"
#include "bdosstub.h"
#include "mintproc.h"
#include "ksignal.h"
#include "job_control.h"
#include "vfs_encoding.h"
#include "xfs_namespace.h"
#include "xfs_buffer.h"
#include "vfs_path.h"
#include "pclone.h"
#include "clone.h"
#include "ksched.h"
#include "threadcalls.h"

/* what Dgetpath() may write (bdos/uaccess.c UA_PATHBUF) */
#define DGETCWD_BUF     128

#define PRIO_PROCESS    0
#define PRIO_PGRP       1
#define PRIO_USER       2
#define PRIO_MIN        (-20)
#define PRIO_MAX        20

/* into the caller's memory: checked and copied where processes have address
 * spaces, else (every caller is trusted) just copied, if it is a pointer at all */
static BOOL to_user(UQUAD address, const void *src, ULONG n)
{
    return kproc_copy_to_user(address, src, n);
}

/* the process a pid names: only the caller (0 or its own pid) can be, as there is
 * no list of others a program may look at */
static BOOL pid_is_caller(WORD pid)
{
    return pid == 0 || pid == kproc_pid(run);
}

/*
 * Pgetpriority(which, who): FreeMiNT's answer is PRIO_MAX minus the priority, 0
 * to 40, so that an error stays negative. The caller's process, group or
 * effective user can be selected by 0 or by its own number.
 */
static long pgetpriority(WORD which, WORD who)
{
    if (who < 0)
        return EINVAL;
    switch (which)
    {
    case PRIO_PROCESS:
    case PRIO_PGRP:             /* a process leads a group of its own, numbered as it is */
        if (!pid_is_caller(who))
            return ESRCH;
        break;
    case PRIO_USER:
        if (who != 0 && who != kproc_effective_uid(run))
            return ESRCH;
        break;
    default:
        return EINVAL;
    }
    return PRIO_MAX - kproc_get_prio(run);
}

static long psetpriority(WORD which, WORD who, WORD pri)
{
    long rc = pgetpriority(which, who);

    if (rc < 0)
        return rc;
    if (pri < PRIO_MIN)
        pri = PRIO_MIN;
    else if (pri > PRIO_MAX)
        pri = PRIO_MAX;
    kproc_set_prio(run, (SBYTE)pri);
    return E_OK;
}

static long get_credential_id(long fn)
{
    KPROC_CREDENTIALS credentials;

    if (!kproc_credentials(run, &credentials))
        return EACCDN;
    switch (fn) {
    case GEMDOS_PGETUID:  return credentials.user.real;
    case GEMDOS_PGETEUID: return credentials.user.effective;
    case GEMDOS_PGETGID:  return credentials.group.real;
    default:             return credentials.group.effective;
    }
}

static long pgetgroups(WORD capacity, VADDR address)
{
    KPROC_CREDENTIALS credentials;
    LONG rc;

    if (!kproc_credentials(run, &credentials))
        return EACCDN;
    if (capacity == 0)
        return credentials.group_count;
    if (capacity < (WORD)credentials.group_count)
        return ERANGE; /* FreeMiNT EBADARG */
    rc = kproc_copy_to_user_checked(address, credentials.groups,
                                    credentials.group_count * sizeof(UWORD));
    return rc < 0 ? rc : credentials.group_count;
}

static long psetgroups(WORD count, VADDR address)
{
    UWORD groups[KPROC_GROUPS_MAX];
    LONG rc;

    if (kproc_effective_uid(run))
        return EACCDN;
    if (count < 0 || count > KPROC_GROUPS_MAX)
        return ERANGE; /* FreeMiNT EBADARG */
    rc = kproc_copy_from_user_checked(groups, address, count * sizeof(*groups));
    if (rc < 0)
        return rc;
    /* A user copy can back pages. Check privileges again at the commit. */
    return kproc_set_groups(run, count, groups);
}

static LONG read_cwd(char *buf, WORD drv, WORD size)
{
    return xfs_getcwd(buf, drv, size, FALSE);
}

static long dgetcwd(UQUAD path, WORD drv, WORD size)
{
    char local[DGETCWD_BUF];
    char *buf = local;
    DISK_ERROR error = {0};
    LONG rc;

    if (size <= 0)
        return ERANGE;
    if (size > VFS_PATH_MAX)
        size = VFS_PATH_MAX;
    if ((UWORD)size > sizeof(local)) {
        buf = xfs_buffer_alloc(size);
        if (!buf)
            return ENSMEM;
    }
    rc = DISK_CALL_ERROR(read_cwd(buf, drv, size), &error);
    if (error.code == E_CHNG) {
        rc = fs_media_changed(error.drive);
        if (rc == E_OK)
            rc = DISK_CALL(read_cwd(buf, drv, size));
    }
    if (rc == E_OK) {
        size_t bytes = strlen(buf) + 1;
        if (bytes > (UWORD)size)
            rc = ERANGE;
        else if (!to_user(path, buf, bytes))
            rc = EIMBA;
    }
    if (buf != local)
        xfs_buffer_free(buf);
    return rc;
}

/*
 * The arguments of the call, after its number.  On the native ABIs (ARM, x86-64)
 * every argument is a slot of its own, a long, the pointers whole; on the m68k
 * it is the packed trap frame TOS has: a word for a WORD, two for a long or a
 * pointer, one after the other.  So an argument is named by its position among
 * the arguments of the call, ARG_W(n) for the n-th when every one before it
 * is a WORD, and the calls with a pointer say where the words that follow it
 * are.
 */
#if CONF_WITH_NATIVE_ABI
#define ARG_W(n)        ((WORD)((const long *)pw)[n])
#define ARG_P(n)        ((UQUAD)((const long *)pw)[n])      /* the pointer is the n-th slot */
#define ARG_W_AFTER_P(n)    ARG_W((n) + 1)                  /* a WORD after a pointer at slot n */
#define DGETCWD_SIZE        ARG_W(3)                        /* Dgetcwd(path, drv, size) */
#else
#define ARG_W(n)        (((const WORD *)pw)[n])
#define ARG_P(n)        ((UQUAD)(ULONG)*(const ULONG_ALIAS *)&((const WORD *)pw)[n])
#define ARG_W_AFTER_P(n)    ARG_W((n) + 2)                  /* a pointer is two words */
#define DGETCWD_SIZE        ARG_W(4)
#endif

long mintproc_call(long fn, const void *pw, BOOL *handled)
{
    ULONG usage[8];

    *handled = TRUE;
    switch (fn)
    {
#if CONF_WITH_SIGNALS
    case GEMDOS_PGETPGRP:
        return kproc_job_control(PTOS_JOB_GETPGID,0,0,TRUE);
    case GEMDOS_PSETPGRP:
        return kproc_job_control(ARG_W(2) == -1 ? PTOS_JOB_GETPGID : PTOS_JOB_SETPGID,
                                 ARG_W(1),ARG_W(2),TRUE);
    case GEMDOS_PJOBCONTROL:
        return kproc_job_control(ARG_W(1),ARG_W(2),ARG_W(3),FALSE);
    case GEMDOS_PKILL:
        return ksignal_call(fn, ARG_W(1), ARG_W(2), 0);
    case GEMDOS_PSIGNAL:
        return ksignal_call(fn, ARG_W(1), ARG_P(2), 0);
    case GEMDOS_PSIGACTION:
        return ksignal_call(fn, ARG_W(1), ARG_P(2), ARG_P(
#if CONF_WITH_NATIVE_ABI
            3
#else
            4
#endif
        ));
    case GEMDOS_PSIGBLOCK: case GEMDOS_PSIGSETMASK: case GEMDOS_PSIGPAUSE:
        return ksignal_call(fn, ARG_P(1), 0, 0);
    case GEMDOS_PSIGRETURN: case GEMDOS_PSIGPENDING: case GEMDOS_PAUSE:
        return ksignal_call(fn, 0, 0, 0);
    case GEMDOS_TALARM: case GEMDOS_TMALARM:
        return ksignal_call(fn, ARG_P(1), 0, 0);
    case GEMDOS_TSETITIMER:
#if CONF_WITH_NATIVE_ABI
        return ksignal_setitimer(ARG_W(1), ARG_P(2), ARG_P(3), ARG_P(4), ARG_P(5));
#else
        return ksignal_setitimer(ARG_W(1), ARG_P(2), ARG_P(4), ARG_P(6), ARG_P(8));
#endif
#endif
    case GEMDOS_PFORK:
    case GEMDOS_PVFORK:
        /* With CONF_WITH_FORK the architecture trap captures the caller's
         * return image and forks before this dispatcher (proc_clone_fork);
         * a call that reaches here is unsupported or its CPU state was not
         * admitted. Fail before constructing identities or suspending. */
        return EINVFN;
    case GEMDOS_PCLONE:
#if CONF_WITH_NATIVE_ABI
        return xclone((UQUAD)(unsigned long)((const long *)pw)[1],
                      (UQUAD)(unsigned long)((const long *)pw)[2]);
#else
        return xclone(ARG_P(1), ARG_P(3));
#endif
    case GEMDOS_PTHJOIN:
        return ksched_join((ULONG)ARG_P(1), ARG_P(
#if CONF_WITH_NATIVE_ABI
            2
#else
            3
#endif
        ));
    case GEMDOS_PTERMGRP: return ksched_termgrp((UWORD)ARG_W(1));
    case GEMDOS_SYIELD: return ksched_yield();
    case GEMDOS_PWAIT: return ksched_wait(-1, 2, 0);
    case GEMDOS_PWAIT3: return ksched_wait(-1, ARG_W(1), ARG_P(2));
    case GEMDOS_PWAITPID: return ksched_wait(ARG_W(1), ARG_W(2), ARG_P(3));
    case GEMDOS_PGETPID:
        return kproc_pid(run);
    case GEMDOS_PGETPPID:
        return kproc_parent_pid(run);
    case GEMDOS_PGETUID: case GEMDOS_PGETEUID:
    case GEMDOS_PGETGID: case GEMDOS_PGETEGID:
        return get_credential_id(fn);
    case GEMDOS_PSETUID: case GEMDOS_PSETGID:
        return kproc_set_id(run, fn == GEMDOS_PSETGID, (UWORD)ARG_W(1));
    case GEMDOS_PSETEUID: case GEMDOS_PSETEGID:
    {
        UWORD id = (UWORD)ARG_W(1);
        LONG rc = kproc_set_ids(run, fn == GEMDOS_PSETEGID, KPROC_ID_UNCHANGED, id);
        return rc < 0 ? rc : id;
    }
    case GEMDOS_PSETREUID: case GEMDOS_PSETREGID:
        return kproc_set_ids(run, fn == GEMDOS_PSETREGID, (UWORD)ARG_W(1), (UWORD)ARG_W(2));
    case GEMDOS_PGETGROUPS:
        return pgetgroups(ARG_W(1), ARG_P(2));
    case GEMDOS_PUMASK:
        return kproc_set_umask(run, (UWORD)ARG_W(1));
    case GEMDOS_PSETGROUPS:
        return psetgroups(ARG_W(1), ARG_P(2));
    case GEMDOS_PGETAUID:
        return 0;                       /* audit identity is a separate ABI */
    case GEMDOS_PSETAUID:
        return ARG_W(1) == 0 ? E_OK : EINVAL;
    case GEMDOS_PGETPRIORITY:
        return pgetpriority(ARG_W(1), ARG_W(2));
    case GEMDOS_PSETPRIORITY:
        return psetpriority(ARG_W(1), ARG_W(2), ARG_W(3));
    case GEMDOS_PRUSAGE:
        kproc_usage(run, usage);
        return to_user(ARG_P(1), usage, sizeof(usage)) ? E_OK : EIMBA;
    case GEMDOS_DGETCWD:
        return dgetcwd(ARG_P(1), ARG_W_AFTER_P(1), DGETCWD_SIZE);
    default:
        *handled = FALSE;
        return 0;
    }
}
