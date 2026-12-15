/* Actual same-PD endpoint admission through production CUIS (host CPU model). */
static int client_identity_checks(void)
{
    LONG a,b,replacement,sender,old_sender;
    CUIS_PEER_STATE one,two,next;
    ULONG references=process_references;
    UWORD saved=last_aes_id;
    run=&first;
    a=cuis_service(CUIS_SESSION_START,0);
    b=cuis_service(CUIS_SESSION_START,CUIS_SESSION_NEW);
    CHECK(a>=0 && b>a && *find_owner(run)==find_handle(a));
    CHECK(cuis_service(CUIS_SESSION_START,0)==a && process_references==references+2);
    CHECK(cuis_peer_service(CUIS_PEER_QUERY,a,a,CUIS_PEER_BY_ENDPOINT,0x20000,0)==E_OK);
    memcpy(&one,stream_output,sizeof(one));
    CHECK(cuis_peer_service(CUIS_PEER_QUERY,b,b,CUIS_PEER_BY_ENDPOINT,0x20000,0)==E_OK);
    memcpy(&two,stream_output,sizeof(two));
    CHECK(one.client_id!=two.client_id && one.process_low==two.process_low &&
          one.process_high==two.process_high && two.endpoint==(ULONG)b);
    CHECK(test_peer(a,(UQUAD)-1,CUIS_PEER_AFTER,0)==a &&
          test_peer(b,a,CUIS_PEER_AFTER,0)==b);
    /* Sender retirement cannot lend its historical identity to a replacement. */
    old_sender=two.client_id;
    CHECK(cuis_service(CUIS_SESSION_END,b)==0 && cuis_service(CUIS_SESSION_QUERY,a)==0);
    CHECK(cuis_peer_service(CUIS_PEER_QUERY,a,b,CUIS_PEER_BY_ENDPOINT,0x20000,0)==EFILNF);
    replacement=cuis_service(CUIS_SESSION_START,CUIS_SESSION_NEW);
    CHECK(replacement>b && cuis_peer_service(CUIS_PEER_QUERY,a,replacement,CUIS_PEER_BY_ENDPOINT,0x20000,0)==E_OK);
    memcpy(&next,stream_output,sizeof(next)); CHECK((LONG)next.client_id!=old_sender);
    run=&second;
    CHECK(cuis_service(CUIS_SESSION_END,replacement)==EACCDN);
    run=&first; fail_allocation=TRUE;
    CHECK(cuis_service(CUIS_SESSION_START,CUIS_SESSION_NEW)==ENSMEM && process_references==references+2);
    fail_allocation=FALSE;
    CHECK(cuis_service(CUIS_SESSION_END,a)==0 && cuis_service(CUIS_SESSION_QUERY,replacement)==0);
    /* A surviving explicit endpoint does not become the implicit default. */
    CHECK(!*find_owner(run) && *find_any_owner(run)==find_handle(replacement));
    a=cuis_service(CUIS_SESSION_START,0);
    CHECK(a>replacement && !find_handle(a)->explicit_client &&
          *find_owner(run)==find_handle(a) && cuis_service(CUIS_SESSION_START,0)==a);
    CHECK(cuis_peer_service(CUIS_PEER_QUERY,a,next.client_id,CUIS_PEER_BY_ID,0x20000,0)==E_OK);
    memcpy(&next, stream_output, sizeof(next));
    CHECK(next.endpoint==(ULONG)replacement);
    CHECK(cuis_peer_service(CUIS_PEER_QUERY,a,old_sender,CUIS_PEER_BY_ID,0x20000,0)==EFILNF);
    CHECK(cuis_peer_service(CUIS_PEER_QUERY,a,0,CUIS_PEER_BY_ID,0x20000,0)==EINVAL);
    CHECK(cuis_peer_service(CUIS_PEER_QUERY,a,next.client_id,CUIS_PEER_BY_ID,0x20001,0)==EINVAL);
    cuis_process_exit(&first); cuis_process_exit(&first);
    CHECK(!cuis_session_count() && process_references==references && allocations==frees);
    {
        const CUIS_ENDPOINT_METADATA metadata = { .fields = CUIS_META_LABEL | CUIS_META_TAG };
        UQUAD mode = CUIS_SESSION_NEW | CUIS_SESSION_CONTEXT | CUIS_SESSION_EXCHANGE;
        UWORD ordinary = last_aes_id, exchange_floor = first_exchange_id;
        memcpy(stream_input,&metadata,sizeof(metadata));
        a = cuis_endpoint_start(mode,0x10000);
        /* The host fixture models a single wait descriptor. Retire that
         * descriptor while leaving each endpoint registered. */
        CHECK(a > 0 && cuis_endpoint_fd(a,CUIS_FD_RELEASE,0)==E_OK);
        b = cuis_endpoint_start(mode,0x10000);
        CHECK(b > a && cuis_endpoint_fd(b,CUIS_FD_RELEASE,0)==E_OK);
        CHECK(find_handle(a)->aes_id != find_handle(b)->aes_id);
        CHECK(last_aes_id == ordinary && test_peer(a,(UQUAD)-1,CUIS_PEER_AFTER,0)==EFILNF);
        sender = find_handle(a)->aes_id;
        CHECK(cuis_service(CUIS_SESSION_END,a)==E_OK);
        replacement = cuis_endpoint_start(mode,0x10000);
        CHECK(replacement > b && cuis_endpoint_fd(replacement,CUIS_FD_RELEASE,0)==E_OK);
        CHECK(find_handle(replacement)->aes_id == sender);
        CHECK(test_peer(b,sender,CUIS_PEER_BY_ID,0)==replacement && last_aes_id == ordinary);
        cuis_process_exit(&first);
        CHECK(!cuis_session_count() && process_references==references && allocations==frees);
        /* Ordinary registrations cannot reuse a former exchange sender ID. */
        last_aes_id = first_exchange_id-1;
        CHECK(cuis_service(CUIS_SESSION_START,0)==ENSMEM);
        last_aes_id = ordinary;
        first_exchange_id = exchange_floor;
    }
    /* Exhaustion is fail-closed, with no handle, reference or allocation change. */
    last_aes_id=32766;
    a=cuis_service(CUIS_SESSION_START,0); CHECK(a>=0 && find_handle(a)->aes_id==32767);
    sender=next_handle;
    CHECK(cuis_service(CUIS_SESSION_START,CUIS_SESSION_NEW)==ENSMEM && (LONG)next_handle==sender &&
          process_references==references+1 && cuis_service(CUIS_SESSION_START,0)==a);
    cuis_process_exit(&first); CHECK(!cuis_session_count() && process_references==references);
    last_aes_id=saved; /* Host-only isolated boundary injection; no live clients. */
    return 0;
}
