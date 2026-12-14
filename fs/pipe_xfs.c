/* Anonymous GEMDOS pipes backed by XFS open file descriptions.
 * GPL version 2 or later. See doc/license.txt. */
#include "emutos.h"
#include "bdosstub.h"
#include "fpipe.h"
#include "fpoll_kernel.h"
#include "fs.h"
#include "gemerror.h"
#include "kheap.h"
#include "kproc.h"
#include "ksched.h"
#include "../bdos/ksignal.h"
#include "ksched_sequence.h"
#include "process_files.h"
#include "string.h"
#include "user_callback.h"
#include "xfs.h"

#define PIPE_CAPACITY 4096U
#define PIPE_ATOMIC   1024U
#define PIPE_UNLIMITED 0x7fffffffL /* FreeMiNT terminal FIONREAD/FIONWRITE value. */

typedef struct {
    KSCHED_WAIT_SEQUENCE changed;
    unsigned head, used;
    BOOL reader, writer;
    char data[PIPE_CAPACITY];
} PIPE;

typedef struct {
    FILEPTR *file;
    unsigned minimum;
    BOOL write;
} PIPE_WAIT;

static PIPE *pipe_state(const FILEPTR *file)
{
    return (PIPE *)(uintptr_t)file->devinfo;
}

static ULONG smaller(ULONG first, ULONG second)
{
    return first < second ? first : second;
}

static BOOL pipe_can_wait(void)
{
#if CONF_WITH_USER_CALLBACKS
    if (user_callback_active())
        return FALSE;
#endif
    return ksched_spawn_allowed() && ksched_exit_thread(run);
}

static void pipe_changed(PIPE *pipe)
{
    ksched_wake_sequence(&pipe->changed);
    fpoll_notify();
}

static BOOL pipe_ready_to_transfer(void *argument)
{
    const PIPE_WAIT *wait = argument;
    const PIPE *pipe = pipe_state(wait->file);

    if (wait->file->flags & GEMDOS_O_NDELAY)
        return TRUE;
    if (wait->write)
        return !pipe->reader || PIPE_CAPACITY - pipe->used >= wait->minimum;
    return !pipe->writer || pipe->used;
}

/* A chunk owns its user range across sleep. File I/O and peer close are
 * cooperative kernel transactions. No user copies run under the IRQ mask. */
static LONG pipe_transfer(FILEPTR *file, BOOL write, char *kernel,
                          VADDR user, LONG len)
{
    PIPE *pipe = pipe_state(file);
    PIPE_WAIT wait = { file, write && len <= PIPE_ATOMIC ? (unsigned)len : 1, write };
    LONG done = 0, result = E_OK;

    while (done < len) {
        KPROC_USER_COPY copy = {0};
        unsigned limit = smaller((ULONG)(len - done), PIPE_CAPACITY);
        unsigned moved = 0;

        if (ksched_cancellation_pending()) {
            result = EACCDN;
            break;
        }
        if (write && !pipe->reader) {
            result = EPIPE;
            break;
        }
        if (!write && !pipe->writer && !pipe->used)
            break;
        if ((file->flags & GEMDOS_O_NDELAY) &&
            (write ? pipe->used == PIPE_CAPACITY : !pipe->used)) {
            result = EAGAIN;
            break;
        }
        if (!kernel) {
            result = kproc_user_copy_begin(&copy, user + done, limit, !write);
            if (result < 0)
                break;
        }

        for (;;) {
            KSCHED_WAIT_OBSERVATION observation;
            unsigned available, count, index;

            ksched_sequence_observe(&pipe->changed, &observation);
            if (ksched_cancellation_pending()) {
                result = EACCDN;
                break;
            }
            if (write && !pipe->reader) {
                result = EPIPE;
                break;
            }
            available = write ? PIPE_CAPACITY - pipe->used : pipe->used;
            if (!write && !available && !pipe->writer)
                break;
            if (!pipe_ready_to_transfer(&wait)) {
                KSCHED_WAIT_RESULT status;

                if (!pipe_can_wait()) {
                    result = EAGAIN;
                    break;
                }
                status = ksched_wait_signal_observed(pipe_ready_to_transfer,
                                                        &wait, &observation);
                if (status == KSCHED_WAIT_READY)
                    continue;
                result = status == KSCHED_WAIT_SIGNAL ? EINTR :
                     status == KSCHED_WAIT_CANCELLED ? EACCDN : EAGAIN;
                break;
            }
            if (!available) {
                result = EAGAIN;
                break;
            }

            count = smaller(available, limit);
            index = write ? (pipe->head + pipe->used) % PIPE_CAPACITY : pipe->head;
            while (moved < count) {
                unsigned span = smaller(count - moved, PIPE_CAPACITY - index);

                if (kernel) {
                    if (write)
                        memcpy(pipe->data + index, kernel + done + moved, span);
                    else
                        memcpy(kernel + done + moved, pipe->data + index, span);
                } else if (!kproc_user_copy_range(&copy, moved, pipe->data + index, span)) {
                    result = EIMBA;
                    break;
                }
                moved += span;
                index = 0;
            }
            if (moved) {
                if (write)
                    pipe->used += moved;
                else {
                    pipe->head = (pipe->head + moved) % PIPE_CAPACITY;
                    pipe->used -= moved;
                }
                pipe_changed(pipe);
            }
            break;
        }
        kproc_user_copy_end(&copy);
        done += moved;
        if (!write || result < 0 || (file->flags & GEMDOS_O_NDELAY))
            break;
    }
#if CONF_WITH_SIGNALS
    if (result == EPIPE)
        ksignal_pipe();
#endif
    return done ? done : result;
}

static long _cdecl pipe_read(FILEPTR *file, char *buf, long len)
{
    return pipe_transfer(file, FALSE, buf, 0, len);
}

static long _cdecl pipe_write(FILEPTR *file, const char *buf, long len)
{
    return pipe_transfer(file, TRUE, (char *)buf, 0, len);
}

static long _cdecl pipe_user_transfer(FILEPTR *file, BOOL write, ULONG address, LONG len)
{
    return pipe_transfer(file, write, NULL, address, len);
}

static long _cdecl pipe_seek(FILEPTR *file, long offset, int whence)
{
    UNUSED(file);
    UNUSED(offset);
    UNUSED(whence);
    return E_SEEK;
}

static long _cdecl pipe_close(FILEPTR *file, int pid)
{
    PIPE *pipe = pipe_state(file);

    UNUSED(pid);
    if ((file->flags & MODE_FAC) == RO_MODE)
        pipe->reader = FALSE;
    else
        pipe->writer = FALSE;
    if (pipe->reader || pipe->writer)
        pipe_changed(pipe);
    else
        kfree(pipe);
    return E_OK;
}

static long _cdecl pipe_ready(const FILEPTR *file, UWORD events)
{
    const PIPE *pipe = pipe_state(file);

    if ((file->flags & MODE_FAC) == RO_MODE)
        return (pipe->used || !pipe->writer ? events & FS_READY_READ : 0) |
               (!pipe->writer ? FS_READY_HANGUP : 0);
    if (!pipe->reader)
        return FS_READY_ERROR;
    return pipe->used < PIPE_CAPACITY ? events & FS_READY_WRITE : 0;
}

static long _cdecl pipe_ioctl_spec(const FILEPTR *file, UWORD command, XFS_IOCTL_SPEC *spec)
{
    UNUSED(file);
    switch (command) {
    case GEMDOS_F_SETFL:
        spec->kind = XFS_IOCTL_SCALAR;
        spec->size = 0;
        return E_OK;
    case GEMDOS_FIONREAD:
    case GEMDOS_FIONWRITE:
    case GEMDOS_FIOEXCEPT:
        spec->kind = XFS_IOCTL_OUT;
        spec->size = sizeof(LONG);
        return E_OK;
    default:
        return EINVFN;
    }
}

static long _cdecl pipe_ioctl(FILEPTR *file, UWORD command, void *buffer, ULONG size)
{
    PIPE *pipe = pipe_state(file);
    LONG *value = buffer;
    BOOL read_end = (file->flags & MODE_FAC) == RO_MODE;

    if (size != sizeof(*value))
        return EINVAL;
    switch (command) {
    case GEMDOS_F_SETFL:
        file->flags = (file->flags & ~GEMDOS_O_NDELAY) |
                      (*(const ULONG *)buffer & GEMDOS_O_NDELAY);
        pipe_changed(pipe);
        return E_OK;
    case GEMDOS_FIONREAD:
        *value = read_end && (pipe->used || pipe->writer) ? (LONG)pipe->used : PIPE_UNLIMITED;
        return E_OK;
    case GEMDOS_FIONWRITE:
        *value = !read_end && pipe->reader ? (LONG)(PIPE_CAPACITY - pipe->used) : PIPE_UNLIMITED;
        return E_OK;
    case GEMDOS_FIOEXCEPT:
        *value = 0;
        return E_OK;
    default:
        return EINVFN;
    }
}

static const DEVDRV pipe_device = {
    .write = pipe_write,
    .read = pipe_read,
    .lseek = pipe_seek,
    .close = pipe_close
};

static const struct ptos_xfs_extensions pipe_extensions = {
    .version = PTOS_XFS_EXT_VERSION,
    .size = sizeof(pipe_extensions),
    .ready = pipe_ready,
    .ioctl = pipe_ioctl,
    .ioctl_spec = pipe_ioctl_spec,
    .flags = PTOS_XFS_STREAM_IO | PTOS_XFS_CONCURRENT_IO,
    .user_transfer = pipe_user_transfer,
    .device_mode = XFS_IFIFO | 0600
};

static XFS_FILE *pipe_endpoint(PIPE *pipe, UWORD mode)
{
    XFS_FILE *file = ptos_xfs_alloc(sizeof(*file));

    if (file) {
        memset(file, 0, sizeof(*file));
        file->fp.links = 1;
        file->fp.flags = mode;
        file->fp.devinfo = (long)(uintptr_t)pipe;
        /* FILEPTR has a historical non-const pointer to its callback table. */
        file->fp.dev = (DEVDRV *)&pipe_device;
        file->extensions = &pipe_extensions;
    }
    return file;
}

LONG xfpipe(UQUAD address, BOOL wide)
{
    KPROC_USER_COPY output = {0};
    PIPE *pipe;
    XFS_FILE *read, *write;
    LONG result;

    if (!process_files_managed(run))
        return EINVFN;
    if (!address || address > UINT32_MAX)
        return EIMBA;
    result = kproc_user_copy_begin(&output, (VADDR)address, 2 * (wide ? sizeof(PROCESS_FD) : sizeof(WORD)), TRUE);
    if (result < 0)
        return result;

    pipe = kalloc(sizeof(*pipe));
    if (!pipe) {
        result = ENSMEM;
        goto done;
    }
    memset(pipe, 0, sizeof(*pipe));
    read = pipe_endpoint(pipe, RO_MODE);
    write = pipe_endpoint(pipe, WO_MODE);
    if (!read || !write) {
        ptos_xfs_free(read);
        ptos_xfs_free(write);
        kfree(pipe);
        result = ENSMEM;
        goto done;
    }
    pipe->reader = pipe->writer = TRUE;
    result = xfs_publish_device_pair(read, write, &output, 0, wide);

done:
    kproc_user_copy_end(&output);
    return result;
}
