/* Observe and retire the same canonical right used for production launch. */
static void complete_modeled_child(UWORD status)
{
    MODELED_CHILD *child=&modeled_children[2];
    child->completion.state=PROCESS_COMPLETED;
    child->completion.kind=PROCESS_COMPLETION_NORMAL;
    child->completion.status=status;
    child->completion.order_low=++modeled_order;
}
/* Observed and console launches use the same PROCESS preparation. */
static LONG child_validate_error, child_start_error;
static ULONG child_start_calls, child_abort_calls;
static BOOL child_stay_live, retire_during_child_prepare;
static ULONG console_abort_stage;
static intptr_t console_launch_escape[5];
static void abort_console_launch(void)
{
    console_abort_stage = 0;
    cuis_process_exit(run);
    /* Model process termination and retirement of its cleanup scope. */
    kproc_release((KPROC *)run); /* Unwound caller-owned PROCESS lease. */
    cleanup_depth = 0;
    __builtin_longjmp(console_launch_escape,1);
}
static char launched_directory[1024];
LONG proc_exec_copy_request(UQUAD address, UQUAD size, PROCESS_EXEC_REQUEST *request)
{
    if (address != 0x19000 || size != sizeof(*request)) return EIMBA;
    memset(request,0,sizeof(*request));
    request->flags=PROCESS_EXEC_VECTOR_ARGS;
    request->path=0x11000;
    request->tail=0x12000;
    return E_OK;
}
LONG proc_exec_prepare_user_args(KPROC *owner, const PROCESS_EXEC_REQUEST *request)
{
    ULONG length;
    if (owner != (KPROC *)run || !input_irqs || !cleanup_depth ||
        modeled_launch_open || request->policy != PROCESS_EXEC_ASYNC) __builtin_abort();
    if (request->path != 0x11000 || request->tail != 0x12000 ||
        request->environment) return EIMBA;
    if (console_abort_stage == 1) abort_console_launch();
    if (child_validate_error) return child_validate_error;
    if (request->directory) {
        for (length=0;length<sizeof(launched_directory);length++) {
            if (!kproc_copy_from_user(launched_directory+length,request->directory+length,1)) return EIMBA;
            if (!launched_directory[length]) break;
        }
        if (!length) return EPTHNF;
        if (length==sizeof(launched_directory)) return ERANGE;
    }
    child_start_calls++;
    if (child_start_error) return child_start_error;
    if (console_abort_stage == 2) abort_console_launch();
    if (!modeled_children[2].references) reset_modeled_child(&modeled_children[2],2);
    modeled_children[2].references++;
    modeled_launch_open=modeled_launch_pending=TRUE;
    if (retire_during_child_prepare) cuis_process_exit(run);
    return MODELED_LAUNCH_RIGHT;
}
LONG proc_exec_handle_commit(KPROC *owner,ULONG handle)
{
#ifdef RECEIPT_RUNTIME_FIXTURE
    if (receipt_fixture_active) return receipt_fixture_commit(owner,handle);
#endif
    if (owner!=(KPROC *)run || handle!=MODELED_LAUNCH_RIGHT || input_irqs || !modeled_launch_open ||
        !modeled_launch_pending || (console_launcher && console_owner!=&third)) __builtin_abort();
    modeled_launch_pending=FALSE;
    if (!child_stay_live) complete_modeled_child(0x2468);
    else modeled_children[2].completion.state=PROCESS_RUNNING;
    return 2;
}
LONG proc_exec_handle_close(KPROC *owner,ULONG handle)
{
#ifdef RECEIPT_RUNTIME_FIXTURE
    if (receipt_fixture_active) return receipt_fixture_close(owner,handle);
#endif
    if (owner!=(KPROC *)run || handle!=MODELED_LAUNCH_RIGHT || !input_irqs ||
        !modeled_launch_open || !modeled_children[2].references) __builtin_abort();
    if (modeled_launch_pending) child_abort_calls++;
    modeled_children[2].references--;
    modeled_launch_open=modeled_launch_pending=FALSE;
    return E_OK;
}
#ifdef RECEIPT_RUNTIME_FIXTURE
LONG proc_exec_handle_prepare(KPROC *owner,char *path,char *tail,char *environment,char *directory,ULONG policy)
{
    return receipt_fixture_prepare(owner,path,tail,environment,directory,policy);
}
#endif
static LONG launch_child(LONG session, UQUAD flags)
{
    return cuis_launch_attach(session,flags,0x11000,0x12000,0,0);
}
static int child_launch_checks(void)
{
    LONG session, other;
    ULONG aborted=child_abort_calls, before=child_start_calls;
    CHECK(!clients && allocations==frees);
    stream_ring_count=0;
    run=&first; session=cuis_service(CUIS_SESSION_START,0);
    run=&second; other=cuis_service(CUIS_SESSION_START,0); run=&first;
    CHECK(launch_child(other,CUIS_LAUNCH_OBSERVE)==EACCDN && child_start_calls==before);
    child_validate_error=EIMBA;
    CHECK(launch_child(session,CUIS_LAUNCH_OBSERVE)==EIMBA && child_start_calls==before);
    child_validate_error=0;
    child_start_error=ENSMEM;
    CHECK(launch_child(session,CUIS_LAUNCH_OBSERVE)==ENSMEM && child_start_calls==before+1);
    CHECK(!modeled_launch_open && !owned_client(session)->receipt_table);
    child_start_error=0;
    fail_allocation=TRUE;
    CHECK(launch_child(session,CUIS_LAUNCH_OBSERVE)==ENSMEM && child_abort_calls==aborted+1);
    fail_allocation=FALSE;
    retire_during_child_prepare=TRUE;
    CHECK(launch_child(session,CUIS_LAUNCH_OBSERVE | CUIS_LAUNCH_CONSOLE)==EACCDN &&
          child_abort_calls==aborted+2 && !console_owner && !console_launcher);
    retire_during_child_prepare=FALSE;
    CHECK(!modeled_launch_open && !modeled_children[2].references);
    session=cuis_service(CUIS_SESSION_START,0);
    CHECK(launch_child(session,CUIS_LAUNCH_OBSERVE)==2 &&
          modeled_launch_open && owned_client(session)->receipt_table);
    CHECK(read_ready_events(session,CUIS_READY_CHILD,0)==CUIS_READY_CHILD);
    CHECK(cuis_service(CUIS_SESSION_END,session)==E_OK &&
          !modeled_launch_open && !modeled_children[2].references);
    run=&second; cuis_process_exit(run); run=&first;
    CHECK(!clients && allocations==frees);
    return 0;
}
static int console_launch_checks(void)
{
    LONG session, other;
    CHECK(!clients && !console_owner && !text_console_active && allocations==frees);
    run=&first; session=cuis_service(CUIS_SESSION_START,0);
    run=&second; other=cuis_service(CUIS_SESSION_START,0); run=&first;
    CHECK(launch_child(session,4)==EINVAL && launch_child(session,0)==EINVAL);
    child_start_error=ENSMEM;
    CHECK(launch_child(session,CUIS_LAUNCH_CONSOLE | CUIS_LAUNCH_OBSERVE)==ENSMEM);
    CHECK(!console_owner && !console_launcher && !text_console_active);
    child_start_error=0; child_stay_live=TRUE;
    CHECK(cuis_display_lock(session,1,0)==E_OK);
    CHECK(launch_child(session,CUIS_LAUNCH_CONSOLE | CUIS_LAUNCH_OBSERVE)==2);
    CHECK(console_owner==&third && text_console_active && !console_launcher);
    CHECK(cuis_display_lock(session,0,0)==E_OK);
    run=&second;
    CHECK(launch_child(other,CUIS_LAUNCH_CONSOLE | CUIS_LAUNCH_OBSERVE)==EAGAIN);
    CHECK(cuis_display_lock(other,1,0)==EAGAIN);
    run=&first;
    cuis_process_exit(run);
    CHECK(console_owner==&third && !modeled_launch_open && text_console_active);
    cuis_process_exit(&third);
    CHECK(!console_owner && !text_console_active);
    run=&second;
    CHECK(cuis_display_lock(other,1,0)==E_OK && cuis_display_lock(other,0,0)==E_OK);
    CHECK(launch_child(other,CUIS_LAUNCH_CONSOLE)==2);
    CHECK(console_owner==&third && !modeled_launch_open && !owned_client(other)->receipt_table);
    cuis_process_exit(&third);
    cuis_process_exit(run);
    run=&first; child_stay_live=FALSE;
    CHECK(!clients && !console_owner && !text_console_active && allocations==frees);
    return 0;
}
static int console_abandoned_launch_checks(void)
{
    LONG session;
    UQUAD flags;
    volatile WORD stage;
    CHECK(!clients && !console_owner && allocations==frees);
    child_stay_live=TRUE;
    for (stage=1;stage<=4;stage++) {
        run=&first;
        session=cuis_service(CUIS_SESSION_START,0);
        flags=CUIS_LAUNCH_CONSOLE | (stage<=2 ? CUIS_LAUNCH_OBSERVE:0);
        console_abort_stage=stage<=2 ? stage:stage-2;
        if (!__builtin_setjmp(console_launch_escape)) {
            (void)launch_child(session,flags);
            CHECK(FALSE);
        }
        CHECK(!console_abort_stage && !console_launcher);
        CHECK(!console_owner && !text_console_active && !*find_owner(&first));
        run=&second;
        session=cuis_service(CUIS_SESSION_START,0);
        CHECK(launch_child(session,flags)==2);
        CHECK(console_owner==&third && text_console_active);
        cuis_process_exit(&third);
        cuis_process_exit(&second);
        CHECK(!clients && !console_owner && !text_console_active && allocations==frees);
    }
    child_stay_live=FALSE; run=&first;
    return 0;
}

static int launch_directory_checks(void)
{
    LONG session, other;
    CHECK(!clients && allocations == frees);
    run = &first; session = cuis_service(CUIS_SESSION_START,0);
    run = &second; other = cuis_service(CUIS_SESSION_START,0); run = &first;
    strcpy((char *)stream_input+0x3000,"C:\\APPS");
    CHECK(cuis_launch_attach(other,CUIS_LAUNCH_CONSOLE,0x11000,0x12000,0,0x13000) == EACCDN);
    CHECK(cuis_launch_attach(session,0,0x11000,0x12000,0,0x13000) == EINVAL);
    CHECK(cuis_launch_attach(session,CUIS_LAUNCH_CONSOLE,0x11000,0x12000,0,0x13000) == 2);
    CHECK(!strcmp(launched_directory,"C:\\APPS"));
    cuis_process_exit(&third);
    CHECK(cuis_launch_attach(session,CUIS_LAUNCH_CONSOLE,0x11000,0x12000,0,0x18000) == EIMBA);
    stream_input[0x3000] = 0;
    CHECK(cuis_launch_attach(session,CUIS_LAUNCH_CONSOLE,0x11000,0x12000,0,0x13000) == EPTHNF);
    memset(stream_input+0x3000,'X',sizeof(launched_directory));
    CHECK(cuis_launch_attach(session,CUIS_LAUNCH_CONSOLE,0x11000,0x12000,0,0x13000) == ERANGE);
    cuis_process_exit(&first); run = &second; cuis_process_exit(run); run = &first;
    CHECK(!clients && allocations == frees);
    return 0;
}
