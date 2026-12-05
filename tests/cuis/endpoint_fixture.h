/* Drive the production CUIS device callbacks with one modeled file slot and
 * host-backed output. The native probes cover GEMDOS dispatch and blocking. */
static PD *endpoint_owner;
static FTAB endpoint_slot;
static UQUAD endpoint_binding;

void *ptos_xfs_alloc(ulong bytes) { return malloc(bytes); }
void ptos_xfs_free(void *file) { free(file); }

LONG xfs_publish_private_device(XFS_FILE *file)
{
    if (endpoint_slot.f_xfs) return ENHNDL;
    endpoint_owner = run;
    endpoint_slot.f_xfs = file;
    endpoint_binding++;
    return NUMSTD;
}

LONG fs_handle_lookup(int fd, FS_HANDLE *handle)
{
    if (fd != NUMSTD || endpoint_owner != run || !endpoint_slot.f_xfs) return EIHNDL;
    memset(handle,0,sizeof(*handle));
    handle->slot = &endpoint_slot;
    return E_OK;
}

UQUAD process_files_binding_generation(PD *owner, WORD fd)
{
    return owner == endpoint_owner && fd == NUMSTD && endpoint_slot.f_xfs ? endpoint_binding : 0;
}

LONG xfs_close_file(XFS_FILE *file)
{
    LONG result = file->fp.dev->close(&file->fp,0);
    ptos_xfs_free(file);
    return result;
}

LONG process_files_close(PD *owner, WORD fd, BOOL dispose, FS_CLOSE_REPORT *report)
{
    FS_HANDLE handle;
    XFS_FILE *file;

    (void)dispose;
    (void)report;
    if (owner != run || fs_handle_lookup(fd,&handle)) return EIHNDL;
    file = handle.slot->f_xfs;
    endpoint_slot.f_xfs = NULL;
    endpoint_owner = NULL;
    return xfs_close_file(file);
}

KTHREAD *ksched_exit_thread(PD *owner) { return (KTHREAD *)owner; }
static ULONG fixture_tid = 1;
ULONG kthread_tid(const KTHREAD *thread) { return thread ? fixture_tid : 0; }

/* This fixture models only the GUI endpoint provider. The process descriptor
 * provider and typed launch are exercised by the native fork fixture. */
LONG xpfdopen(void) { return EINVFN; }
LONG process_fd_pin(WORD fd, PROCESS_FD_BINDING *binding)
{ (void)fd; (void)binding; return EINVFN; }
void process_fd_unpin(PROCESS_FD_BINDING *binding)
{ if (binding->file.owned) __builtin_abort(); }
PROCESS_OBSERVER *process_fd_observer(const PROCESS_FD_BINDING *binding)
{ if (binding->file.owned) __builtin_abort(); return NULL; }
void process_fd_close_exact(PD *owner, const PROCESS_FD_BINDING *binding)
{ (void)owner; if (binding->generation) __builtin_abort(); }

LONG kproc_user_copy_begin(KPROC_USER_COPY *copy, VADDR address, ULONG bytes, BOOL write)
{
    if (!address || !write) return EIMBA;
    copy->address = address;
    copy->bytes = bytes;
    return E_OK;
}

BOOL kproc_user_copy_write(KPROC_USER_COPY *copy, const void *data)
{
    if (fail_copy) return FALSE;
    memcpy((void *)(uintptr_t)copy->address,data,copy->bytes);
    return TRUE;
}

BOOL kproc_user_copy_range(KPROC_USER_COPY *copy, ULONG offset, void *data, ULONG bytes)
{
    if (fail_copy || offset > copy->bytes || bytes > copy->bytes - offset) return FALSE;
    memcpy((void *)(uintptr_t)(copy->address + offset),data,bytes);
    return TRUE;
}

void kproc_user_copy_end(KPROC_USER_COPY *copy) { (void)copy; }

static LONG arm_endpoint(CUIS_POLL_REQUEST *request)
{
    XFS_FILE *file = endpoint_slot.f_xfs;

    request->size = sizeof(*request);
    return file->extensions->ioctl(&file->fp,CUIS_FD_ARM,request,sizeof(*request));
}

static LONG read_endpoint(CUIS_POLL_RESULT *record)
{
    FILEPTR *file = &endpoint_slot.f_xfs->fp;
    LONG result = file->dev->read(file,(char *)record,sizeof(*record));

    if (result < 0) return result;
    if (result != sizeof(*record)) __builtin_abort();
    return record->events;
}

static LONG read_cuis_event(LONG session, CUIS_POLL_REQUEST *request, CUIS_POLL_RESULT *record)
{
    LONG fd = cuis_endpoint_fd(session,CUIS_FD_ACQUIRE), result;
    FS_CLOSE_REPORT report;

    if (fd < 0) return fd;
    result = arm_endpoint(request);
    if (!result) result = read_endpoint(record);
    if (process_files_close(run,fd,TRUE,&report)) __builtin_abort();
    return result;
}

static LONG read_ready_events(LONG session, ULONG events, ULONG minimum)
{
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT record;

    request.events = events;
    request.minimum = minimum;
    return read_cuis_event(session,&request,&record);
}

static LONG snapshot_stream(LONG session, ULONG length, CUIS_STREAM_STATE *state)
{
    CUIS_STREAM_REQUEST request = { 0,length ? (uintptr_t)stream_output : 0,(uintptr_t)state,
                                    length,(ULONG)session+1,CUIS_STREAM_SNAPSHOT,0 };
    LONG fd = cuis_endpoint_fd(session,CUIS_FD_ACQUIRE), result;
    XFS_FILE *file = endpoint_slot.f_xfs;

    if (fd < 0) return fd;
    result = file->extensions->ioctl(&file->fp,CUIS_FD_STREAM,&request,sizeof(request));
    if (cuis_endpoint_fd(session,CUIS_FD_RELEASE)) __builtin_abort();
    return result;
}
