/* A GEMDOS file description owns one canonical PROCESS observer. */
#include "emutos.h"
#include "bdosstub.h"
#include "fs.h"
#include "gemerror.h"
#include "ksched.h"
#include "process_fd.h"
#include "process_fd_abi.h"
#include "process_files.h"
#include "string.h"
#include "xfs.h"

typedef struct process_file {
    XFS_FILE description;
    PROCESS_OBSERVER *observer;
    BOOL binding;
    BOOL revoked;
} PROCESS_FILE;

static PROCESS_FILE *process_file(const FILEPTR *file)
{
    /* The FILEPTR is the first member of XFS_FILE and the provider record. */
    return (PROCESS_FILE *)(uintptr_t)file;
}

static long _cdecl process_fd_close(FILEPTR *file, int pid)
{
    (void)pid;
    process_observer_release(&process_file(file)->observer);
    return E_OK;
}

static long _cdecl process_fd_read(FILEPTR *file, char *buffer, long bytes)
{
    PROCESS_OBSERVER *observer = process_file(file)->observer;
    PROCESS_COMPLETION completion;

    if (bytes != sizeof(completion))
        return EINVAL;
    if (!process_observer_ready(observer))
        return EAGAIN;
    if (!process_observer_snapshot(observer, &completion))
        return EINTRN;
    memcpy(buffer, &completion, sizeof(completion));
    return sizeof(completion);
}

static long _cdecl process_fd_ready(const FILEPTR *file, UWORD events)
{
    return process_observer_ready(process_file(file)->observer) ? events & FS_READY_READ : 0;
}

static long _cdecl process_fd_ioctl_spec(const FILEPTR *file, UWORD command, XFS_IOCTL_SPEC *spec)
{
    (void)file;
    if (command != PFD_INFO)
        return EINVFN;
    spec->kind = XFS_IOCTL_OUT;
    spec->size = sizeof(PROCESS_COMPLETION);
    return E_OK;
}

static long _cdecl process_fd_ioctl(FILEPTR *file, UWORD command, void *buffer, ULONG bytes)
{
    PROCESS_OBSERVER *observer = process_file(file)->observer;
    PROCESS_COMPLETION completion = {0};

    if (command != PFD_INFO || bytes != sizeof(completion))
        return EINVFN;
    if (observer && !process_observer_snapshot(observer, &completion))
        return EINTRN;
    memcpy(buffer, &completion, sizeof(completion));
    return E_OK;
}

static const DEVDRV process_device = {
    .read = process_fd_read,
    .close = process_fd_close
};
static const struct ptos_xfs_extensions process_extensions = {
    .version = PTOS_XFS_EXT_VERSION,
    .size = sizeof(process_extensions),
    .ready = process_fd_ready,
    .ioctl = process_fd_ioctl,
    .ioctl_spec = process_fd_ioctl_spec,
    .flags = PTOS_XFS_STREAM_IO
};

LONG xpfdopen(void)
{
    PROCESS_FILE *file;
    LONG fd;

    if (!process_files_managed(run))
        return EACCDN;
    file = ptos_xfs_alloc(sizeof(*file));
    if (!file)
        return ENSMEM;
    memset(file, 0, sizeof(*file));
    file->description.fp.links = 1;
    file->description.fp.flags = RO_MODE;
    file->description.fp.dev = (DEVDRV *)&process_device;
    file->description.extensions = &process_extensions;
    fd = xfs_publish_private_device_flags(&file->description, GEMDOS_FD_CLOEXEC | GEMDOS_FD_CLOFORK);
    if (fd < 0)
        xfs_close_file(&file->description);
    return fd;
}

LONG process_fd_pin(LONG descriptor, PROCESS_FD_BINDING *binding)
{
    FS_HANDLE handle;
    LONG result = fs_handle_lookup(descriptor, &handle);

    if (result)
        return result;
    if (handle.bios || !handle.slot->f_xfs || handle.slot->f_xfs->fp.dev != &process_device)
        return EIHNDL;
    result = fs_reference_pin(&handle, &binding->file);
    if (result)
        return result;
    binding->descriptor = descriptor;
    binding->description = (PROCESS_FILE *)handle.slot->f_xfs;
    binding->generation = process_files_binding_generation(run, descriptor);
    return E_OK;
}

void process_fd_unpin(PROCESS_FD_BINDING *binding)
{
    if (binding->file.owned) {
        binding->description = NULL;
        (void)fs_reference_unpin(&binding->file);
    }
}

PROCESS_OBSERVER *process_fd_observer(const PROCESS_FD_BINDING *binding)
{
    return binding->description ? binding->description->observer : NULL;
}

void process_fd_close_exact(PD *pd, const PROCESS_FD_BINDING *binding)
{
    /* A file-table snapshot can defer alias disposal. Revocation still
     * takes effect before the loader can publish to the old reservation. */
    if (binding->description)
        binding->description->revoked = TRUE;
    if (pd && binding->generation)
        process_files_close_exact(pd, binding->descriptor, binding->generation);
}

LONG process_fd_bind_begin(LONG descriptor, PROCESS_FD_BINDING *binding)
{
    LONG result = process_fd_pin(descriptor, binding);

    if (result)
        return result;
    if (binding->description->observer || binding->description->binding || binding->description->revoked) {
        process_fd_unpin(binding);
        return EACCDN;
    }
    binding->description->binding = TRUE;
    return E_OK;
}

LONG process_fd_publish(PROCESS_FD_BINDING *binding, PROCESS_OBSERVER **observer, void **task)
{
    FS_HANDLE handle;
    PROCESS_FILE *file;
    LONG result = fs_reference_lookup(&binding->file, &handle);

    if (result)
        return result;
    if (binding->description->revoked || !binding->generation ||
        process_files_binding_generation(run, binding->descriptor) != binding->generation ||
        ksched_cancellation_pending())
        return EACCDN;
    file = binding->description;
    /* Both stores and runnable admission are in the same no-yield kernel
     * path. Until now the empty descriptor could not be cloned or inherited. */
    file->observer = *observer;
    result = ksched_process_publish(task);
    if (result > 0) {
        *observer = NULL;
        handle.slot->f_process_private = FALSE;
    } else {
        file->observer = NULL;
    }
    return result;
}

void process_fd_bind_end(PROCESS_FD_BINDING *binding)
{
    if (binding->description)
        binding->description->binding = FALSE;
    process_fd_unpin(binding);
}
