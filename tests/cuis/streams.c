#define SW(h,p,n,b) cuis_stream_service(CUIS_STREAM_WRITE,h,p,n,b,0)
#define SR(h,p,n,b,s) cuis_stream_service(CUIS_STREAM_READ,h,p,n,b,s)
static int stream_checks(void)
{
    LONG a, b, sender_a, sender_b;
    ULONG i, before;
    run = &first; a = cuis_service(CUIS_SESSION_START, 0);
    run = &second; b = cuis_service(CUIS_SESSION_START, 0);
    CHECK(a >= 0 && b >= 0);
    sender_a = find_handle(a)->aes_id; sender_b = find_handle(b)->aes_id;
    {
        CUIS_ENDPOINT_METADATA label = { .fields = CUIS_META_LABEL, .label_length = 8, .label = "GEMTEST " };

        memcpy(stream_input,label.label,8);
        CHECK(test_publish(a,&label) == EACCDN);
        CHECK(test_publish(b,&label) == E_OK);
        CHECK(test_peer(b,0x10000,CUIS_PEER_BY_LABEL,8) == b);
        run = &first;
        CHECK(cuis_peer_service(CUIS_PEER_QUERY,a,b,CUIS_PEER_BY_ENDPOINT,0x20000,0) == E_OK);
        CHECK(test_publish(a,&label) == E_OK);
        CHECK(test_peer(a,0x10000,CUIS_PEER_BY_LABEL,8) == a); /* Oldest duplicate. */
        label.label_length = 0;
        CHECK(test_publish(a,&label) == E_OK);
        CHECK(test_peer(a,0x10000,CUIS_PEER_BY_LABEL,8) == b);
        CHECK(test_peer(a,0x10000,CUIS_PEER_BY_LABEL,33) == EINVAL);
        CHECK(test_peer(a,0,CUIS_PEER_BY_LABEL,8) == EIMBA);
    }
    for (i = 0; i < 32768; i++) stream_input[i] = (UBYTE)i;
    CHECK(SW(b, 0, 0, 0) == 0);
    CHECK(SW(b, 0, 32768, 0) == EINVAL);
    CHECK(SW(b, 0, 1, 0) == EIMBA);
    fail_allocation = TRUE; CHECK(SW(b, 0x10000, 16, 0) == ENSMEM); fail_allocation = FALSE;
    fail_at_allocation = allocations + 1;
    CHECK(SW(b, 0x10000, 16, 0) == ENSMEM && !(*find_owner(&first))->stream_write && !(*find_owner(&second))->stream_data);
    fail_at_allocation = 0;
    CHECK(SW(b, 0x10000, 32767, 0) == 32767);
    CHECK(SW(b, 0x10000, 32767, 0) == 32767);
    CHECK(SW(b, 0x10000, 2, 0) == 2);
    CHECK(SW(b, 0x10000, 1, 0) == EAGAIN);
    CHECK(SR(b, 0x20000, 16, 0, 0) == EACCDN);
    run = &second;
    CHECK(SR(b, 0, 16, 0, 0) == EIMBA);
    fail_copy_address = 0x1000;
    CHECK(SR(b, 0x20000, 16, 0, 0x1000) == EIMBA);
    fail_copy_address = 0;
    CHECK(SR(b, 0x20000, 16, 0, 0x1000) == 16 && copied[0] == sender_a);
    CHECK(!memcmp(stream_output, stream_input, 16));
    run = &first;
    CHECK((*find_owner(&second))->stream_bytes == 65520); /* Partial reads immediately free ring capacity. */
    run = &second;
    CHECK(SR(b, 0x20000, 32767, 0, 0) == 32767); /* Crosses a write boundary. */
    for (i = 0; i < 32751; i++) CHECK(stream_output[i] == (UBYTE)(i + 16));
    for (i = 32751; i < 32767; i++) CHECK(stream_output[i] == (UBYTE)(i - 32751));
    CHECK(SR(b, 0x20000, 32754, 0, 0) == EAGAIN);
    CHECK(SR(b, 0x20000, 32753, 0, 0) == 32753);
    CHECK(SR(b, 0x20000, 1, 0, 0) == EAGAIN);
    run = &first;
    CHECK(SW(b, 0x10000, 32767, 0) == 32767);
    CHECK(SW(b, 0x10000, 32767, 0) == 32767);
    CHECK(SW(b, 0x10000, 2, 0) == 2);
    CHECK(SW(b, 0x10000, 16, 0) == EAGAIN);
    stream_drain_peer = TRUE; stream_peer = &second; stream_peer_handle = b;
    input_sleeps = 0; stream_change_after = 1;
    CHECK(SW(b, 0x10000, 16, 1) == 16 && input_sleeps == 1 && input_irqs);
    {
        CUIS_CLIENT *peer = *find_owner(&second);
        CHECK(peer->stream_data[(peer->stream_head + peer->stream_bytes - 16) % CUIS_STREAM_BYTES] == 0 && stream_input[0] == 99);
    }
    stream_drain_peer = FALSE;
    before = frees; stream_kill_peer = TRUE; input_sleeps = 0; stream_change_after = 1;
    CHECK(SW(b, 0x10000, 16, 1) == EACCDN && frees > before);
    stream_kill_peer = FALSE;
    CHECK(cuis_peer_service(CUIS_PEER_QUERY,a,b,CUIS_PEER_BY_ENDPOINT,0x20000,0) == EFILNF);
    memcpy(stream_input, "GEMTEST ", 8);
    CHECK(test_peer(a,0x10000,CUIS_PEER_BY_LABEL,8) == EFILNF);
    run = &second; b = cuis_service(CUIS_SESSION_START, 0); sender_b = find_handle(b)->aes_id; run = &first;
    stream_peer_handle = a; stream_send_peer = TRUE;
    input_sleeps = 0; stream_change_after = 1;
    CHECK(SR(a, 0x20000, 16, 1, 0x1000) == 16 && input_sleeps == 1 && copied[0] == sender_b);
    stream_send_peer = FALSE;
    run = &second;
    CHECK(SW(a, 0x10000, 16, 0) == 16);
    cuis_process_exit(&second); run = &first;
    CHECK(SR(a, 0x20000, 16, 0, 0x1000) == 16 && copied[0] == sender_b); /* Historical sender identity. */
    CHECK(SW(a, 0x10000, 32767, 0) == 32767 && SR(a, 0x20000, 32767, 0, 0) == 32767);
    CHECK(SW(a, 0x10000, 32731, 0) == 32731 && SR(a, 0x20000, 32731, 0, 0) == 32731);
    CHECK((*find_owner(&first))->stream_head == 65530);
    CHECK(SW(a, 0x10000, 16, 0) == 16);
    fail_copy_address = 0x20006; /* The second copy of a wrapped read fails. */
    CHECK(SR(a, 0x20000, 16, 0, 0) == EIMBA);
    fail_copy_address = 0;
    CHECK(SR(a, 0x20000, 16, 0, 0x1000) == 16 && copied[0] == sender_a && !memcmp(stream_input, stream_output, 16));
    CHECK(SW(a, 0x10000, 8, 0) == 8);
    run = &second; b = cuis_service(CUIS_SESSION_START, 0); sender_b = find_handle(b)->aes_id;
    CHECK(b >= 0 && SW(a, 0x10000, 8, 0) == 8);
    cuis_process_exit(&second); run = &first;
    CHECK(SR(a, 0x20000, 4, 0, 0x1000) == 4 && copied[0] == sender_a);
    CHECK(SR(a, 0x20000, 8, 0, 0x1000) == 8 && copied[0] == sender_a);
    CHECK(SR(a, 0x20000, 4, 0, 0x1000) == 4 && copied[0] == sender_b);
    CHECK(SW(a, 0x10000, 16, 0) == 16 &&
          SR(a, 0x20000, 16, CUIS_STREAM_READ_ORIGIN, 0x1000) == 16 && !copied[0]);
    b = cuis_window_service(CUIS_WINDOW_CREATE, 0, 0, 10, 10, 0);
    CHECK(b >= 0 && cuis_window_service(CUIS_WINDOW_SHOW, b, 0, 0, 0, 0) == E_OK);
    CHECK(SW(a, 0x10000, 32767, 0) == 32767 && SW(a, 0x10000, 32767, 0) == 32767 && SW(a, 0x10000, 2, 0) == 2);
    cuis_process_exit(&first);
    CHECK(allocations == frees && !process_references && input_irqs && !input_bad_idle);
    {
        const UWORD words[] = {0x1234,0x5678,0x9abc,0xdef0,1,2,3,4};
        const UBYTE encoded[] = {0x12,0x34,0x56,0x78,0x9a,0xbc,0xde,0xf0,0,1,0,2,0,3,0,4};
        CUIS_STREAM_STATE snapshot;

        a = cuis_endpoint_start(CUIS_SESSION_BE_WORDS,0);
        CHECK(a >= 0);
        memcpy(stream_input,words,sizeof(words));
        CHECK(SW(a,0x10000,CUIS_STREAM_WORDS | 3,0) == EINVAL);
        CHECK(SW(a,0x10000,sizeof(words),0) == sizeof(words));
        CHECK(SW(a,0x10000,CUIS_STREAM_WORDS | sizeof(words),0) == sizeof(words));
        CHECK(snapshot_stream(a,16,&snapshot) == 16 && !memcmp(stream_output,words,16));
        CHECK(SR(a,0x20000,16,0,0) == 16 && !memcmp(stream_output,words,16));
        CHECK(snapshot_stream(a,16,&snapshot) == 16 && !memcmp(stream_output,encoded,16));
        CHECK(SR(a,0x20000,7,0,0) == 7 && !memcmp(stream_output,encoded,7));
        CHECK(SR(a,0x20000,9,0,0) == 9 && !memcmp(stream_output,encoded+7,9));
        cuis_process_exit(&first);
        CHECK(allocations == frees && !process_references);
    }
    return 0;
}
#undef SW
#undef SR
