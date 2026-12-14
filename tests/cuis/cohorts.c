/* Opaque all-or-nothing requests and exit/consumption acknowledgements. */
#define CJ(fn,s,t,a,b,c,d) cuis_shutdown_batch(s,CUIS_BATCH_COMMAND(fn,t),a,b,c,d)
static CUIS_BATCH_STATUS test_batch_status(LONG session)
{
    CUIS_BATCH_STATUS state;

    if (CJ(CUIS_BATCH_QUERY,session,0,0x20000,0,0,0) != E_OK) __builtin_abort();
    memcpy(&state,stream_output,sizeof(state));
    return state;
}
#define BQ(session,field) ((LONG)test_batch_status(session).field)

static int cohort_checks(void)
{
    LONG a, b, c, token;
    run = &first; a = fixture_message_session();
    run = &second; b = fixture_message_session();
    run = &third; c = fixture_message_session();
    run = &first;
    CHECK(cuis_display_lock(a,1,0) == E_OK);
    CHECK(cuis_endpoint_barrier(a,CUIS_BARRIER_ACQUIRE,0) == EAGAIN);
    CHECK(cuis_display_lock(a,0,0) == E_OK);
    token = cuis_endpoint_barrier(a,CUIS_BARRIER_ACQUIRE,0);
    CHECK(token > 0 && cohort.remaining == 2);
    CHECK(cuis_endpoint_barrier(a,CUIS_BARRIER_RELEASE,0x100000000ULL | token)==EINVAL);
    CHECK(CJ(CUIS_BATCH_QUERY,a,1,0x20000,0,0,0)==EINVAL);
    CHECK(CJ(0x10000,a,token,0,0,0,0)==EINVFN);
    CHECK(BQ(a,phase) == 1);
    run = &fourth; CHECK(cuis_service(CUIS_SESSION_START,0) == EAGAIN);
    run = &second;
    CHECK(cuis_endpoint_barrier(b,CUIS_BARRIER_RELEASE,token) == EACCDN);
    CHECK(BQ(b,phase) == 0);
    CHECK(BQ(b,work) == 0);
    run = &first;
    memset(stream_input,0x35,16);
    CHECK(CJ(CUIS_BATCH_STAGE,a,token,b,0x10000,16,0) == E_OK);
    CHECK(CJ(CUIS_BATCH_SEAL,a,token,16,0,0,0) == EAGAIN);
    CHECK(CJ(CUIS_BATCH_STAGE,a,token,c,0x10000,16,1) == E_OK);
    CHECK(CJ(CUIS_BATCH_SEAL,a,token,16,0,0,0) == E_OK);
    run = &second;
    CHECK(BQ(b,work) == CUIS_BATCH_REQUEST);
    CHECK(CJ(CUIS_BATCH_READ,b,token,0x20000,15,0,0) == ERANGE);
    CHECK(CJ(CUIS_BATCH_READ,b,token,0x20000,16,0,0) == 16 && stream_output[0] == 0x35);
    CHECK(CJ(CUIS_BATCH_PUBLISH,b,token,0,0,0,0) == E_OK);
    CHECK(read_ready_events(b,CUIS_READY_BATCH|CUIS_READY_MESSAGE,16) == CUIS_READY_MESSAGE);
    {
        FIXTURE_MAILBOX *box = fixture_mailbox(b);
        CHECK(box->count == 1 && box->message[0].length == 16 &&
              box->message[0].tag == (ULONG)token && !box->message[0].part);
        CHECK(BQ(b,request_bytes) == 0);
    }
    CHECK(CJ(CUIS_BATCH_SETTLE,b,token,0,0,0,0) == EAGAIN);
    CHECK(fixture_message_read(b,16) == 16);
    CHECK(BQ(b,request_offset) == 0);
    CHECK(BQ(b,request_bytes) == 16);
    CHECK(BQ(b,work) == CUIS_BATCH_ACCEPT);
    CHECK(CJ(CUIS_BATCH_SETTLE,b,token,0,0,0,0) == E_OK && cohort.remaining == 1);
    CHECK(CJ(CUIS_BATCH_SETTLE,b,token,0,0,0,0) == EAGAIN && cohort.remaining == 1);
    run = &third; CHECK(cuis_service(CUIS_SESSION_END,c) == E_OK);
    run = &first;
    CHECK(BQ(a,work) == CUIS_BATCH_DRAINED);
    CHECK(CJ(CUIS_BATCH_PUBLISH,a,token,0x10000,16,0,0) == EINVAL);
    CHECK(CJ(CUIS_BATCH_PUBLISH,a,token,0,0,0,CUIS_BATCH_DRAINED) == EINVAL);
    CHECK(CJ(CUIS_BATCH_PUBLISH,a,token,0x10000,16,0,CUIS_BATCH_DRAINED) == E_OK);
    CHECK(fixture_message_read(a,16) == 16);
    CHECK(BQ(a,phase) == CUIS_BATCH_FINISHED);
    run = &fourth; CHECK(cuis_service(CUIS_SESSION_START,0) == EAGAIN);
    run = &first; CHECK(cuis_endpoint_barrier(a,CUIS_BARRIER_RELEASE,token) == E_OK);
    run = &fourth; CHECK(cuis_service(CUIS_SESSION_START,0) >= 0); cuis_process_exit(&fourth);
    run = &first;
    token = cuis_endpoint_barrier(a,CUIS_BARRIER_ACQUIRE,0);
    CHECK(token > 0 && CJ(CUIS_BATCH_STAGE,a,token,b,0x10000,16,1) == E_OK);
    CHECK(CJ(CUIS_BATCH_SEAL,a,token,16,0,0,0) == E_OK);
    run = &second;
    memset(stream_input,0x71,16);
    CHECK(CJ(CUIS_BATCH_SETTLE,b,token,0x10000,16,16,0) == EACCDN);
    CHECK(CJ(CUIS_BATCH_PUBLISH,b,token,0,0,0,0) == E_OK);
    CHECK(CJ(CUIS_BATCH_SETTLE,b,token,0x10000,16,16,0) == EACCDN);
    CHECK(fixture_message_read(b,16) == 16);
    CHECK(CJ(CUIS_BATCH_SETTLE,b,token,0x10000,16,16,0) == E_OK);
    run = &first;
    CHECK(CJ(CUIS_BATCH_READ,a,token,0x20000,16,0,0) == 16 && stream_output[0] == 0x71);
    CHECK(CJ(CUIS_BATCH_PUBLISH,a,token,0,0,1,CUIS_BATCH_REPLY) == E_OK && !cohort.owner);
    CHECK(fixture_message_read(a,16) == 16);
    token = cuis_endpoint_barrier(a,CUIS_BARRIER_ACQUIRE,0);
    fail_copy = TRUE;
    CHECK(CJ(CUIS_BATCH_STAGE,a,token,b,0x10000,16,0) == EIMBA);
    fail_copy = FALSE;
    CHECK(CJ(CUIS_BATCH_STAGE,a,token,b,0x10000,16,0) == E_OK);
    CHECK(CJ(CUIS_BATCH_SEAL,a,token,16,0,0,0) == E_OK);
    run = &second;
    region_exit_on_output = TRUE;
    CHECK(CJ(CUIS_BATCH_READ,b,token,0x20000,16,0,0) == EIMBA);
    CHECK(!*find_owner(&second) && cohort.remaining == 0);
    run = &first;
    CHECK(BQ(a,work) == CUIS_BATCH_DRAINED);
    cuis_process_exit(&first);
    CHECK(!cohort.owner && !cuis_session_count() && allocations == frees && input_irqs);
    return 0;
}
static int cohort_origin_checks(void)
{
    LONG owner, member, token;
    unsigned pass;
    run = &first; owner = fixture_message_session();
    run = &second; member = fixture_message_session();
    for (pass = 0; pass < 2; pass++) {
        run = &first;
        CHECK(fixture_message_write(member,16) == 16);
        token = cuis_endpoint_barrier(owner,CUIS_BARRIER_ACQUIRE_WORDS,0);
        CHECK(token > 0 && CJ(CUIS_BATCH_STAGE,owner,token,member,0x10000,32,1) == E_OK);
        CHECK(CJ(CUIS_BATCH_SEAL,owner,token,16,0,0,0) == E_OK);
        run = &second;
        CHECK(CJ(CUIS_BATCH_PUBLISH,member,token,0,0,0,0) == E_OK);
        /* Identical application data cannot acknowledge a protected request. */
        CHECK(fixture_message_read(member,16) == 16);
        CHECK(BQ(member,request_bytes) == 0);
        CHECK(fixture_message_read(member,16) == 16);
        CHECK(BQ(member,request_offset) == 0);
        CHECK(BQ(member,request_bytes) == 16);
        CHECK(fixture_message_read(member,16) == 16);
        CHECK(BQ(member,request_offset) == 16);
        run = &first;
        CHECK(cuis_endpoint_barrier(owner,CUIS_BARRIER_RELEASE,token) == E_OK);
        run = &second;
        CHECK(BQ(member,request_bytes) == 0);
        CHECK(BQ(member,request_bytes) == 0);
    }
    cuis_process_exit(&first); cuis_process_exit(&second);
    CHECK(!cuis_session_count() && allocations == frees && input_irqs);
    return 0;
}
/* A published refusal outlives the cohort, but never inherits a new token. */
static int cohort_result_checks(void)
{
    LONG owner, member, old_token, new_token;
    run = &first; owner = fixture_message_session();
    run = &second; member = fixture_message_session();
    run = &first;
    old_token = cuis_endpoint_barrier(owner,CUIS_BARRIER_ACQUIRE,0);
    CHECK(old_token > 0 && CJ(CUIS_BATCH_STAGE,owner,old_token,member,0x10000,16,1) == E_OK);
    CHECK(CJ(CUIS_BATCH_SEAL,owner,old_token,16,0,0,0) == E_OK);
    run = &second;
    CHECK(fixture_message_write(owner,16) == 16);
    CHECK(CJ(CUIS_BATCH_SETTLE,member,old_token,0x10000,16,0,0) == E_OK);
    run = &first;
    CHECK(CJ(CUIS_BATCH_PUBLISH,owner,old_token,0,0,1,CUIS_BATCH_REPLY) == E_OK && !cohort.owner);
    new_token = cuis_endpoint_barrier(owner,CUIS_BARRIER_ACQUIRE,0);
    CHECK(new_token > old_token);
    CHECK(CJ(CUIS_BATCH_STAGE,owner,new_token,member,0x10000,16,1) == E_OK);
    CHECK(CJ(CUIS_BATCH_SEAL,owner,new_token,16,0,0,0) == E_OK);
    /* An identical ordinary-write prefix has no result provenance. */
    CHECK(fixture_message_read(owner,16) == 16);
    CHECK(BQ(owner,result_token) == 0);
    CHECK(fixture_message_read(owner,16) == 16);
    {
        CUIS_BATCH_STATUS state = test_batch_status(owner);
        CHECK(state.result_token == (ULONG)old_token && !state.result_offset && state.result_bytes == 16 &&
              state.token == (ULONG)new_token);
    }
    run = &second;
    CHECK(BQ(member,result_token) == 0);
    CHECK(CJ(CUIS_BATCH_SETTLE,member,new_token,0x10000,16,0,0) == E_OK);
    run = &first;
    CHECK(CJ(CUIS_BATCH_PUBLISH,owner,new_token,0,0,1,CUIS_BATCH_REPLY) == E_OK && !cohort.owner);
    CHECK(fixture_message_read(owner,16) == 16);
    CHECK(BQ(owner,result_token) == new_token);
    CHECK(BQ(owner,result_bytes) == 16);
    CHECK(BQ(owner,result_offset) == 0);
    run = &second;
    CHECK(fixture_message_write(owner,16) == 16);
    run = &first;
    CHECK(fixture_message_read(owner,16) == 16);
    CHECK(BQ(owner,result_token) == new_token);
    /* Re-encoding a short opaque rejection must obey the normalized size's
     * backpressure, and a failed copy must leave the original result intact. */
    run = &second;
    fixture_mailbox(owner)->full = TRUE;
    run = &first;
    new_token = cuis_endpoint_barrier(owner,CUIS_BARRIER_ACQUIRE_WORDS,0);
    CHECK(new_token > 0 && CJ(CUIS_BATCH_STAGE,owner,new_token,member,0x10000,16,1) == E_OK);
    CHECK(CJ(CUIS_BATCH_SEAL,owner,new_token,16,129,0,0) == EINVAL);
    CHECK(CJ(CUIS_BATCH_SEAL,owner,new_token,16,16,0,0) == E_OK);
    run = &second;
    CHECK(CJ(CUIS_BATCH_SETTLE,member,new_token,0x10000,1,0,0) == E_OK);
    run = &first;
    CHECK(BQ(owner,work) == 0);
    CHECK(read_ready_events(owner,CUIS_READY_BATCH|CUIS_READY_TIMER,0) == CUIS_READY_TIMER);
    CHECK(CJ(CUIS_BATCH_PUBLISH,owner,new_token,0x10000,16,1,CUIS_BATCH_REPLY) == EAGAIN && cohort.bytes == 1);
    fixture_mailbox(owner)->full = FALSE;
    CHECK(BQ(owner,work) == CUIS_BATCH_REPLY);
    CHECK(read_ready_events(owner,CUIS_READY_BATCH|CUIS_READY_TIMER,0) ==
          (CUIS_READY_BATCH|CUIS_READY_TIMER));
    CHECK(CJ(CUIS_BATCH_READ,owner,new_token,0x20000,16,0,0) == 1);
    CHECK(CJ(CUIS_BATCH_PUBLISH,owner,new_token,0,0,1,CUIS_BATCH_REPLY) == EINVAL);
    CHECK(CJ(CUIS_BATCH_PUBLISH,owner,new_token,0x10000,129,1,CUIS_BATCH_REPLY) == EINVAL);
    fail_copy = TRUE;
    CHECK(CJ(CUIS_BATCH_PUBLISH,owner,new_token,0x10000,16,1,CUIS_BATCH_REPLY) == EIMBA && cohort.bytes == 1);
    fail_copy = FALSE;
    CHECK(CJ(CUIS_BATCH_READ,owner,new_token,0x20000,16,0,0) == 1);
    CHECK(CJ(CUIS_BATCH_PUBLISH,owner,new_token,0x10000,16,1,CUIS_BATCH_REPLY) == E_OK && !cohort.owner);

    /* A longer opaque refusal still fits once its replacement fits. */
    CHECK(fixture_message_read(owner,16) == 16);
    new_token = cuis_endpoint_barrier(owner,CUIS_BARRIER_ACQUIRE_WORDS,0);
    CHECK(new_token > 0 && CJ(CUIS_BATCH_STAGE,owner,new_token,member,0x10000,16,1) == E_OK);
    CHECK(CJ(CUIS_BATCH_SEAL,owner,new_token,16,16,0,0) == E_OK);
    run = &second;
    CHECK(CJ(CUIS_BATCH_SETTLE,member,new_token,0x10000,17,0,0) == E_OK);
    run = &first;
    CHECK(BQ(owner,work) == CUIS_BATCH_REPLY);
    CHECK(CJ(CUIS_BATCH_READ,owner,new_token,0x20000,17,0,0) == 17);
    CHECK(CJ(CUIS_BATCH_PUBLISH,owner,new_token,0x10000,16,1,CUIS_BATCH_REPLY) == E_OK && !cohort.owner);
    cuis_process_exit(&first); cuis_process_exit(&second);
    CHECK(!cuis_session_count() && allocations == frees && input_irqs);
    return 0;
}

static LONG refusal_token, refusal_result;
static void cohort_late_refusal(void)
{
    PD *saved=run;
    run=&second;
    refusal_result=CJ(CUIS_BATCH_SETTLE,(*find_owner(run))->handle,refusal_token,0x10010,16,0,0);
    run=saved;
}

/* A refusal from an already accepted member can win up to publication. */
static int cohort_publication_checks(void)
{
    LONG owner, member, previous_token=0;
    unsigned int pass;
    run=&first; owner=fixture_message_session();
    run=&second; member=fixture_message_session();
    CHECK(owner>=0 && member>=0);
    for (pass=0;pass<2;pass++) {
        run=&first;
        refusal_token=cuis_endpoint_barrier(owner,CUIS_BARRIER_ACQUIRE,0);
        CHECK(refusal_token>0);
        memset(stream_input,0x31,16);
        memset(stream_input+16,0x42,16);
        CHECK(CJ(CUIS_BATCH_STAGE,owner,refusal_token,member,0x10000,16,0)==E_OK);
        CHECK(CJ(CUIS_BATCH_SEAL,owner,refusal_token,16,16,0,0)==E_OK);
        run=&second;
        CHECK(CJ(CUIS_BATCH_PUBLISH,member,refusal_token,0,0,0,0)==E_OK);
        CHECK(fixture_message_read(member,16)==16);
        CHECK(CJ(CUIS_BATCH_SETTLE,member,refusal_token,0,0,0,0)==E_OK);
        run=&first;
        CHECK(BQ(owner,work)==CUIS_BATCH_DRAINED);
        refusal_result=EAGAIN;
        if (pass) copy_from_user_hook=cohort_late_refusal;
        else cohort_late_refusal();
        CHECK(CJ(CUIS_BATCH_PUBLISH,owner,refusal_token,0x10000,16,0,CUIS_BATCH_DRAINED)==EAGAIN);
        CHECK(!copy_from_user_hook && refusal_result==E_OK);
        CHECK(find_handle(owner)->cohort_result_token==(ULONG)previous_token && !unix_socket_mailbox_ready(owner));
        CHECK(BQ(owner,work)==CUIS_BATCH_REPLY);
        CHECK(CJ(CUIS_BATCH_READ,owner,refusal_token,0x20000,16,0,0)==16 && stream_output[0]==0x42);
        CHECK(CJ(CUIS_BATCH_PUBLISH,owner,refusal_token,0,0,1,CUIS_BATCH_REPLY)==E_OK && !cohort.owner);
        CHECK(fixture_message_read(owner,16)==16 && stream_output[0]==0x42);
        CHECK(BQ(owner,result_token)==refusal_token);
        previous_token=refusal_token;
    }
    cuis_process_exit(&first); cuis_process_exit(&second);
    CHECK(!cuis_session_count() && allocations==frees && input_irqs);
    return 0;
}
#undef BQ
#undef CJ
