/* The CUIS device imports observer rights through ARM. PROCESS completion
 * is modeled here and native tests exercise the real observer owner. */
static struct { ULONG leases; BOOL ready; } wait_target;
static ULONG wait_imports, wait_releases;
static BOOL wait_right_closed;

UQUAD kproc_exec_close_sequence(const KPROC *owner)
{
#ifdef RECEIPT_RUNTIME_FIXTURE
    if (receipt_fixture_active) return receipt_fixture_close_sequence(owner);
#endif
    (void)owner;
    return 0;
}
LONG proc_exec_retain_observer(KPROC *owner,ULONG handle,BOOL prepared,PROCESS_OBSERVER **out)
{
#ifdef RECEIPT_RUNTIME_FIXTURE
    if (receipt_fixture_active) return receipt_fixture_import(owner,handle,prepared,out);
#endif
    if (handle==MODELED_LAUNCH_RIGHT) {
        if (!input_irqs || *out || owner!=(KPROC *)run) __builtin_abort();
        if (!modeled_launch_open) return EIHNDL;
        if (prepared && !modeled_launch_pending) return EACCDN;
        modeled_children[2].references++;
        *out=kproc_retain(&third);
        return E_OK;
    }
    if (!input_irqs || prepared || *out) __builtin_abort();
    if (owner!=(KPROC *)run) return EACCDN;
    if (handle==31) return EACCDN;
    if (handle==99 || (handle==17 && wait_right_closed)) return EIHNDL;
    if (handle!=17 && handle!=18) return EIHNDL;
    *out=(PROCESS_OBSERVER *)&wait_target; wait_target.leases++; wait_imports++;
    return E_OK;
}
BOOL process_observer_ready(void *observer)
{
    MODELED_CHILD *child=modeled_child(observer);
    if (child) return child->completion.state>=PROCESS_COMPLETED;
#ifdef RECEIPT_RUNTIME_FIXTURE
    if (receipt_fixture_active) return receipt_fixture_ready(observer);
#endif
    if (observer != &wait_target) __builtin_abort();
    return wait_target.ready;
}
BOOL process_observer_snapshot(const PROCESS_OBSERVER *observer,PROCESS_COMPLETION *out)
{
    MODELED_CHILD *child=modeled_child(observer);
    if (child) { *out=child->completion; return TRUE; }
#ifdef RECEIPT_RUNTIME_FIXTURE
    if (receipt_fixture_active) return receipt_fixture_snapshot(observer,out);
#endif
    return FALSE;
}
void process_observer_release(PROCESS_OBSERVER **out)
{
    MODELED_CHILD *child;
    if (!*out) return;
    child=modeled_child(*out);
    if (child) {
        if (!input_irqs || !child->references) panic("invalid modeled child release");
        if (*out==(PROCESS_OBSERVER *)&third) kproc_release(*out);
        child->references--;
        *out=NULL;
        return;
    }
#ifdef RECEIPT_RUNTIME_FIXTURE
    if (receipt_fixture_active) { receipt_fixture_release(out); return; }
#endif
    if (!input_irqs || *out!=(PROCESS_OBSERVER *)&wait_target || !wait_target.leases) __builtin_abort();
    wait_target.leases--; wait_releases++; *out=NULL;
}
static int observer_wait_checks(void)
{
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT record;
    FS_CLOSE_REPORT report;
    LONG session, fd;
    ULONG references = process_references;
    UQUAD next;

    run = &first;
    session = cuis_service(CUIS_SESSION_START,0);
    CHECK(session >= 0);
    fd = cuis_endpoint_fd(session,CUIS_FD_ACQUIRE);
    CHECK(fd >= 0);
    request.events = CUIS_READY_CHILD;
    request.observer_count = CUIS_PROCESS_WAIT_MAX+1;
    CHECK(arm_endpoint(&request) == EINVAL);
    request.events = CUIS_READY_TIMER;
    request.observer_count = 2;
    CHECK(arm_endpoint(&request) == EINVAL);
    request.events = CUIS_READY_CHILD;
    request.observers[0] = 17;
    CHECK(arm_endpoint(&request) == EINVAL && !wait_imports);
    request.observers[1] = 17;
    CHECK(arm_endpoint(&request) == EINVAL && !wait_imports);
    request.observers[1] = 31;
    CHECK(arm_endpoint(&request) == EACCDN && wait_imports==1 && wait_releases==1);
    request.observers[1] = 99;
    CHECK(arm_endpoint(&request) == EIHNDL && wait_imports==2 && wait_releases==2);

    request.observers[1] = 18;
    CHECK(arm_endpoint(&request) == E_OK && !request.initial_events && wait_target.leases==2);
    CHECK(read_endpoint(&record) == EAGAIN && wait_target.leases==2);
    wait_right_closed = TRUE;
    wait_target.ready = TRUE;
    CHECK(endpoint_level(&endpoint_slot.f_xfs->fp,FS_READY_READ,&next) == FS_READY_READ &&
          wait_target.leases==2);
    CHECK(read_endpoint(&record) == CUIS_READY_CHILD && record.generation==request.generation);
    CHECK(!wait_target.leases && wait_imports==wait_releases);

    wait_right_closed = FALSE;
    request.generation = request.initial_events = 0;
    CHECK(arm_endpoint(&request) == E_OK);
    cancel_pending = TRUE;
    CHECK(read_endpoint(&record) == EACCDN && wait_target.leases==2);
    cuis_thread_exit(kthread_tid(ksched_exit_thread(run)));
    cancel_pending = FALSE;
    CHECK(!wait_target.leases && wait_imports==wait_releases);

    request.generation = request.initial_events = 0;
    CHECK(arm_endpoint(&request) == E_OK && wait_target.leases==2);
    CHECK(cuis_service(CUIS_SESSION_END,session) == E_OK);
    CHECK(endpoint_level(&endpoint_slot.f_xfs->fp,FS_READY_READ,&next) == FS_READY_HANGUP);
    CHECK(process_files_close(run,fd,TRUE,&report) == E_OK);
    CHECK(process_references==references && wait_imports==wait_releases && !clients &&
          allocations==frees && !cleanup_depth && input_irqs);
    next_handle=0; allocations=frees=stream_ring_count=0;
    return 0;
}
