/* POSIX job-control bindings for the native pTOS libc SDK. */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_JOB_H
#define PTOS_JOB_H

#include <errno.h>
#include <mint/mintbind.h>
#include <sys/types.h>
#include <stdint.h>
#include "job_control.h"

/* The 1.0.6 libc headers omit these MiNT errno values. */
#ifndef EPERM
#define EPERM 38
#endif
#ifndef ESRCH
#define ESRCH 20
#endif

static __inline__ long __ptos_job_result(long result)
{
    if (result < 0) {
        errno = -result;
        return -1;
    }
    return result;
}

static __inline__ long __ptos_job_call(short operation, pid_t pid, pid_t group)
{
    if (pid < 0 || pid > 32767 || group < 0 || group > 32767) {
        errno = (operation == PTOS_JOB_GETSID || operation == PTOS_JOB_GETPGID) ? ESRCH : EINVAL;
        return -1;
    }
    return __ptos_job_result(trap_1_wwww(GEMDOS_PJOBCONTROL, operation, (short)pid, (short)group));
}

static __inline__ pid_t setsid(void)
{
    return (pid_t)__ptos_job_call(PTOS_JOB_SETSID, 0, 0);
}

static __inline__ pid_t getsid(pid_t pid)
{
    return (pid_t)__ptos_job_call(PTOS_JOB_GETSID, pid, 0);
}

static __inline__ pid_t getpgid(pid_t pid)
{
    return (pid_t)__ptos_job_call(PTOS_JOB_GETPGID, pid, 0);
}

static __inline__ int setpgid(pid_t pid, pid_t group)
{
    return __ptos_job_call(PTOS_JOB_SETPGID, pid, group) < 0 ? -1 : 0;
}

static __inline__ pid_t tcgetpgrp(int fd)
{
    int32_t group;
    long result = Fcntl(fd, (long)(uintptr_t)&group, PTOS_TIOCGPGRP);
    return result < 0 ? (pid_t)__ptos_job_result(result) : (pid_t)group;
}

static __inline__ int tcsetpgrp(int fd, pid_t group)
{
    int32_t value = group;
    return (int)__ptos_job_result(Fcntl(fd, (long)(uintptr_t)&value, PTOS_TIOCSPGRP));
}

static __inline__ pid_t tcgetsid(int fd)
{
    int32_t session;
    long result = Fcntl(fd, (long)(uintptr_t)&session, PTOS_TIOCGSID);
    return result < 0 ? (pid_t)__ptos_job_result(result) : (pid_t)session;
}

#endif
