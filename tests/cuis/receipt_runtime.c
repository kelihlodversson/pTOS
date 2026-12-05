/* Production receipt + real CUIS ring paths; modeled PROCESS owner and device backing.
 * Explicitly not native THREAD-fault or generic PROCESS ownership evidence. */
#include "emutos.h"
#include "../../bdos/process_exec_internal.h"
#define RECEIPT_RUNTIME_FIXTURE 1
static BOOL receipt_fixture_active;
static LONG receipt_fixture_prepare(KPROC *,char *,char *,char *,char *,ULONG);
static LONG receipt_fixture_commit(KPROC *,ULONG);
static LONG receipt_fixture_close(KPROC *,ULONG);
static LONG receipt_fixture_import(KPROC *,ULONG,BOOL,PROCESS_OBSERVER **);
static UQUAD receipt_fixture_close_sequence(const KPROC *);
static BOOL receipt_fixture_ready(void *);
static BOOL receipt_fixture_snapshot(const PROCESS_OBSERVER *,PROCESS_COMPLETION *);
static void receipt_fixture_release(PROCESS_OBSERVER **);
#define main hosted_session_checks
#include "session.c"
#undef main
static struct {
    PROCESS_COMPLETION completion;
    ULONG leases;
    BOOL open,committed;
} receipt_children[512];
static BOOL receipt_close_error;
static ULONG receipt_next,receipt_import_count,receipt_release_count;
static UQUAD receipt_closes;
static CUIS_RECEIPT_TEST_RECORD *receipt_settling;
static BOOL close_on_import;
static ULONG receipt_release_fences;
static void receipt_wait_close(void);
static LONG receipt_fixture_prepare(KPROC *owner,char *path,char *tail,char *environment,char *directory,ULONG policy)
{
    ULONG i=receipt_next++;
    (void)path;(void)tail;(void)environment;(void)directory;
    if (owner!=(KPROC *)run || !input_irqs || !cleanup_depth || i>=512 || policy!=PROCESS_EXEC_ASYNC) __builtin_abort();
    receipt_children[i].open=TRUE;
    receipt_children[i].completion.state=PROCESS_UNSTARTED;
    receipt_children[i].completion.number_low=i+1;
    receipt_children[i].completion.pid=(LONG)i+1000;
    return (LONG)i+100;
}
static LONG receipt_fixture_commit(KPROC *owner,ULONG handle)
{
    ULONG i=handle-100,j;
    CUIS_CLIENT *client;
    BOOL bound=FALSE;
    if (owner!=(KPROC *)run || input_irqs || !cleanup_depth || i>=receipt_next ||
        !receipt_children[i].open || receipt_children[i].committed) __builtin_abort();
    for (client=clients;client;client=client->next) if (client->receipt_table)
        for (j=0;j<RECEIPT_SLOTS;j++) {
            CUIS_RECEIPT_SLOT *slot=&client->receipt_table->slots[j];
            if (slot->state==CUIS_RECEIPT_BOUND && slot->tag==handle) bound=TRUE;
        }
    if (!bound) __builtin_abort();
    receipt_children[i].committed=TRUE;receipt_children[i].completion.state=PROCESS_RUNNING;
    return receipt_children[i].completion.pid;
}
static LONG receipt_fixture_close(KPROC *owner,ULONG handle)
{
    ULONG i=handle-100;
    if (owner!=(KPROC *)run || !input_irqs || i>=receipt_next) __builtin_abort();
    if (!receipt_children[i].open) return EIHNDL;
    receipt_children[i].open=FALSE;
    receipt_closes++;
    return receipt_close_error ? EACCDN:E_OK;
}
static UQUAD receipt_fixture_close_sequence(const KPROC *owner)
{
    if (owner!=(KPROC *)&first) __builtin_abort();
    return receipt_closes;
}
static LONG receipt_fixture_import(KPROC *owner,ULONG handle,BOOL prepared,PROCESS_OBSERVER **out)
{
    ULONG i=handle-100;
    if (owner!=(KPROC *)run || !input_irqs || *out) __builtin_abort();
    if (close_on_import && receipt_settling && handle==receipt_settling->tag) {
        close_on_import=FALSE;
        receipt_wait_close();
    }
    if (i>=receipt_next || !receipt_children[i].open) return EIHNDL;
    if (prepared && receipt_children[i].committed) return EACCDN;
    *out=(PROCESS_OBSERVER *)&receipt_children[i]; receipt_children[i].leases++; receipt_import_count++;
    return E_OK;
}
static BOOL receipt_fixture_ready(void *observer)
{
    return observer && ((typeof(receipt_children[0]) *)observer)->completion.state>=PROCESS_COMPLETED;
}
static void receipt_fixture_release(PROCESS_OBSERVER **observer)
{
    typeof(receipt_children[0]) *child=(void *)*observer;
    if (!input_irqs || !child->leases) __builtin_abort();
    if (receipt_settling && child==&receipt_children[receipt_settling->tag-100]) {
        if (cuis_receipt_test_reclaim(receipt_settling)!=EAGAIN) __builtin_abort();
        receipt_release_fences++;
    }
    child->leases--;receipt_release_count++;*observer=NULL;
}
static BOOL receipt_fixture_snapshot(const PROCESS_OBSERVER *observer,PROCESS_COMPLETION *out)
{
    *out=((const typeof(receipt_children[0]) *)observer)->completion;return TRUE;
}
LONG kproc_copy_from_user_checked(void *data,VADDR address,ULONG bytes)
{
    return kproc_copy_from_user(data,address,bytes) ? E_OK:EIMBA;
}
LONG kproc_copy_to_user_checked(VADDR address,const void *data,ULONG bytes)
{
    return kproc_copy_to_user(address,data,bytes) ? E_OK:EIMBA;
}
static void complete_receipt_child(CUIS_RECEIPT_TEST_RECORD *record,ULONG order)
{
    PROCESS_COMPLETION *c=&receipt_children[record->tag-100].completion;
    c->state=PROCESS_COMPLETED;c->kind=PROCESS_COMPLETION_NORMAL;c->status=0xffff;c->order_low=order;
}
static void receipt_wait_close(void)
{
    if (!input_irqs || !receipt_settling || !find_handle(receipt_settling->source)->receipt_observations ||
        receipt_fixture_close((KPROC *)run,receipt_settling->tag)!=E_OK ||
        cuis_receipt_test_reclaim(receipt_settling)!=EAGAIN) __builtin_abort();
}
static CUIS_RECEIPT_TEST_RECORD query_identity(CUIS_RECEIPT_TEST_RECORD receipt)
{
    CUIS_RECEIPT_TEST_RECORD query={0};
    query.source=receipt.source;query.source_low=receipt.source_low;query.source_high=receipt.source_high;
    query.slot=receipt.slot;query.attempt_low=receipt.attempt_low;query.attempt_high=receipt.attempt_high;
    return query;
}
static int receipt_runtime_checks(void)
{
    CUIS_RECEIPT_TEST_RECORD a,b,old,query,c,quota[256];
    LONG quota_sources[16],extra;
    LONG source,destination,replacement;
    ULONG before,refs=process_references,i,j;
    char tail[]={0,0},environment[]={0,0};
#ifdef RECEIPT_FIXTURE_FAIL_AT_256
#line 256 "forced-receipt-check"
    CHECK(FALSE);
#endif
    stream_heap_mode=TRUE;
    run=&first; source=cuis_service(CUIS_SESSION_START,CUIS_SESSION_NEW);CHECK(source>=0);
    run=&second;destination=cuis_service(CUIS_SESSION_START,CUIS_SESSION_NEW);CHECK(destination>=0);
    run=&first;receipt_fixture_active=TRUE;
    CHECK(cuis_receipt_test_launch(source,destination,0,"child",tail,environment,&a)>0);
    /* With an existing destination ring, allocator failure cannot turn an
     * otherwise admissible launch into ENSMEM or consume its prepared right. */
    fail_allocation=TRUE;
    CHECK(cuis_receipt_test_launch(source,destination,1,"child",tail,environment,&b)>0);
    fail_allocation=FALSE;
    CHECK(a.state==CUIS_RECEIPT_BOUND && a.tag!=b.tag && receipt_active==2);
    query=query_identity(a);query.source_high=1;
    CHECK(cuis_receipt_test_query(&query)==EACCDN);
    query=query_identity(a);query.source=query.source_low=destination;
    CHECK(cuis_receipt_test_query(&query)==EACCDN);
    query=query_identity(a);query.slot=16;
    CHECK(cuis_receipt_test_query(&query)==EINVAL);
    query=query_identity(a);query.attempt_low=query.attempt_high=0;query.slot=15;
    CHECK(cuis_receipt_test_query(&query)==E_OK && !query.state && !query.attempt_low && !query.tag);
    {
        LONG empty=cuis_service(CUIS_SESSION_START,CUIS_SESSION_NEW);
        CHECK(empty>=0);memset(&query,0,sizeof(query));query.source=query.source_low=empty;
        CHECK(cuis_receipt_test_query(&query)==E_OK && !query.state && !query.tag);
        CHECK(cuis_service(CUIS_SESSION_END,empty)==E_OK);
    }
    memset(stream_input,0x41,16);a.packet=0x10000;a.bytes=16;
    CHECK(cuis_receipt_test_prepare(&a)==E_OK);
    memset(stream_input,0x42,16);b.packet=0x10000;b.bytes=16;
    CHECK(cuis_receipt_test_prepare(&b)==E_OK);
    query=query_identity(a);query.packet=0x20000;query.bytes=8;
    CHECK(cuis_receipt_test_query(&query)==ERANGE && query.bytes==8 && query.packet==0x20000);
    query=query_identity(a);query.packet=0x20000;query.bytes=32;
    CHECK(cuis_receipt_test_query(&query)==E_OK && query.packet==0x20000 && query.bytes==16 && stream_output[0]==0x41);
    query=query_identity(a);query.attempt_low++;
    CHECK(cuis_receipt_test_query(&query)==EIHNDL);
    complete_receipt_child(&a,10);complete_receipt_child(&b,11);
    /* Publisher A stalled. Publisher B must not pass its canonical ordinal. */
    CHECK(cuis_receipt_test_commit(&b)==EAGAIN && !find_handle(destination)->stream_bytes);
    CHECK(cuis_receipt_test_commit(&a)==16);
    run=&second;
    CHECK(cuis_stream_service(CUIS_STREAM_READ,destination,0x20000,16,CUIS_STREAM_READ_ORIGIN,0x1000)==16);
    CHECK(stream_output[0]==0x41 && !copied[0]);
    run=&first;
    /* THREAD loss is modeled by discarding local success, then sibling QUERY.
     * Receiver has drained; the endpoint-owned receipt remains authoritative. */
    query=query_identity(a);query.packet=0;query.bytes=0;
    CHECK(cuis_receipt_test_query(&query)==E_OK && query.state==CUIS_RECEIPT_COMMITTED);
    before=find_handle(destination)->stream_bytes;
    CHECK(cuis_receipt_test_commit(&a)==16 && find_handle(destination)->stream_bytes==before);
    CHECK(cuis_receipt_test_commit(&b)==16);
    run=&second;CHECK(cuis_stream_service(CUIS_STREAM_READ,destination,0x20000,16,0,0)==16);
    CHECK(stream_output[0]==0x42);run=&first;
    CHECK(cuis_receipt_test_reclaim(&a)==EACCDN);
    CHECK(cuis_receipt_test_ack(&a)==E_OK && cuis_receipt_test_ack(&a)==E_OK);
    CHECK(cuis_receipt_test_reclaim(&a)==EACCDN); /* ACK never consumes the right. */
    CHECK(receipt_fixture_close((KPROC *)run,a.tag)==E_OK);
    CHECK(cuis_receipt_test_commit(&a)==16 && !find_handle(destination)->stream_bytes);
    CHECK(cuis_receipt_test_reclaim(&a)==E_OK && cuis_receipt_test_reclaim(&a)==E_OK);
    query=query_identity(a);query.packet=0;
    CHECK(cuis_receipt_test_query(&query)==E_OK &&
          query.state==(CUIS_RECEIPT_RECLAIMED|CUIS_RECEIPT_COMMITTED_OUTCOME));
    old=a;
    CHECK(cuis_receipt_test_launch(source,destination,0,"child",tail,environment,&a)>0 && a.attempt_low>old.attempt_low);
    CHECK(cuis_receipt_test_commit(&old)==EIHNDL && cuis_receipt_test_ack(&old)==EIHNDL);
    CHECK(cuis_receipt_test_ack(&b)==E_OK && receipt_fixture_close((KPROC *)run,b.tag)==E_OK &&
          cuis_receipt_test_reclaim(&b)==E_OK);
    /* CLOSE preserves the armed observer lease through record delivery. */
    CHECK(cuis_receipt_test_launch(source,destination,2,"child",tail,environment,&c)>0);
    {
        CUIS_POLL_REQUEST request = {0};
        CUIS_POLL_RESULT record;
        LONG fd = cuis_endpoint_fd(source,CUIS_FD_ACQUIRE);

        request.events = CUIS_READY_CHILD;
        request.observer_count = 1;
        request.observers[0] = c.tag;
        CHECK(fd >= 0 && arm_endpoint(&request) == E_OK && !request.initial_events);
        receipt_settling = &c;
        receipt_wait_close();
        complete_receipt_child(&c,12);
        CHECK(read_endpoint(&record) == CUIS_READY_CHILD && record.generation == request.generation);
        receipt_settling = NULL;
        CHECK(cuis_endpoint_fd(source,CUIS_FD_RELEASE) == E_OK);
    }
    CHECK(receipt_release_fences==1 && !find_handle(source)->receipt_observations &&
          !receipt_children[c.tag-100].leases);
    CHECK(cuis_receipt_test_reclaim(&c)==E_OK);
    /* Full destination cannot create a false COMMITTED outcome. */
    a.packet=0x10000;a.bytes=16;CHECK(cuis_receipt_test_prepare(&a)==E_OK);complete_receipt_child(&a,13);
    find_handle(destination)->stream_bytes=CUIS_STREAM_BYTES;
    CHECK(cuis_receipt_test_commit(&a)==EAGAIN);query=query_identity(a);query.packet=0;
    CHECK(cuis_receipt_test_query(&query)==E_OK && query.state==CUIS_RECEIPT_PREPARED);
    find_handle(destination)->stream_bytes=0;
    run=&second;CHECK(cuis_service(CUIS_SESSION_END,destination)==E_OK);
    replacement=cuis_service(CUIS_SESSION_START,CUIS_SESSION_NEW);CHECK(replacement>destination);run=&first;
    CHECK(cuis_receipt_test_commit(&a)==EACCDN && !find_handle(replacement)->stream_bytes);
    CHECK(receipt_fixture_close((KPROC *)run,a.tag)==E_OK && cuis_receipt_test_reclaim(&a)==E_OK);
    /* Fixed slot admission, immutable staged bytes, copy failure and pending
     * cancellation cannot fabricate COMMITTED or silently evict an attempt. */
    CHECK(cuis_receipt_test_launch(source,replacement,0,"child",tail,environment,&a)>0);
    CHECK(cuis_receipt_test_launch(source,replacement,0,"child",tail,environment,&query)==EAGAIN);
    a.packet=0x10000;a.bytes=16;memset(stream_input,0x43,16);
    fail_copy=TRUE;CHECK(cuis_receipt_test_prepare(&a)==EIMBA);fail_copy=FALSE;
    query=query_identity(a);query.packet=0;
    CHECK(cuis_receipt_test_query(&query)==E_OK && query.state==CUIS_RECEIPT_BOUND);
    CHECK(cuis_receipt_test_prepare(&a)==E_OK);
    memset(stream_input,0x44,16);CHECK(cuis_receipt_test_prepare(&a)==EACCDN);
    complete_receipt_child(&a,14);cancel_pending=TRUE;
    CHECK(cuis_receipt_test_commit(&a)==EACCDN && !find_handle(replacement)->stream_bytes);
    cancel_pending=FALSE;CHECK(cuis_receipt_test_ack(&a)==EIHNDL);
    CHECK(cuis_receipt_test_commit(&a)==16);
    query=query_identity(a);query.packet=0x20000;query.bytes=16;fail_copy=TRUE;
    CHECK(cuis_receipt_test_query(&query)==EIMBA);fail_copy=FALSE;
    query=query_identity(a);query.packet=0;CHECK(cuis_receipt_test_query(&query)==E_OK && query.state==CUIS_RECEIPT_COMMITTED);
    CHECK(cuis_receipt_test_ack(&a)==E_OK);receipt_close_error=TRUE;
    CHECK(receipt_fixture_close((KPROC *)run,a.tag)==EACCDN);receipt_close_error=FALSE;
    before=find_handle(replacement)->stream_bytes;
    CHECK(cuis_receipt_test_commit(&a)==16 && find_handle(replacement)->stream_bytes==before &&
          receipt_fixture_close((KPROC *)run,a.tag)==EIHNDL && cuis_receipt_test_reclaim(&a)==E_OK);

    /* A closed right may remain in an earlier receipt slot until RECLAIM.
     * The implicit wait must still observe and release the later right. */
    CHECK(cuis_receipt_test_launch(source,replacement,0,"child",tail,environment,&a)>0);
    CHECK(cuis_receipt_test_launch(source,replacement,1,"child",tail,environment,&b)>0);
    CHECK(receipt_fixture_close((KPROC *)run,a.tag)==E_OK);
    complete_receipt_child(&b,15);
    before=receipt_import_count;
    CHECK(read_ready_events(source,CUIS_READY_CHILD|CUIS_READY_TIMER,0)==
          (CUIS_READY_CHILD|CUIS_READY_TIMER));
    CHECK(receipt_import_count==before+1 && receipt_release_count==receipt_import_count &&
          !receipt_children[b.tag-100].leases && !find_handle(source)->receipt_observations);
    CHECK(cuis_receipt_test_reclaim(&a)==E_OK);
    CHECK(receipt_fixture_close((KPROC *)run,b.tag)==E_OK && cuis_receipt_test_reclaim(&b)==E_OK);

    /* CLOSE during ARM import, after ARM, and before ARM snapshots an
     * already-closed receipt must all release the fence without child exit. */
    for (j=0;j<3;j++) {
        CUIS_POLL_REQUEST request = {0};
        CUIS_POLL_RESULT record;
        LONG fd;

        CHECK(cuis_receipt_test_launch(source,replacement,0,"child",tail,environment,&c)>0);
        fd = cuis_endpoint_fd(source,CUIS_FD_ACQUIRE);
        CHECK(fd >= 0);
        receipt_settling = &c;
        if (j==0) close_on_import = TRUE;
        if (j==2) CHECK(receipt_fixture_close((KPROC *)run,c.tag) == E_OK);
        request.events = CUIS_READY_CHILD;
        CHECK(arm_endpoint(&request) == E_OK);
        if (j==1) {
            CHECK(!request.initial_events);
            receipt_wait_close();
        }
        CHECK(read_endpoint(&record) == CUIS_READY_CHILD && record.generation == request.generation);
        receipt_settling = NULL;
        CHECK(cuis_endpoint_fd(source,CUIS_FD_RELEASE) == E_OK);
        CHECK(!close_on_import && !find_handle(source)->receipt_observations &&
              receipt_children[c.tag-100].completion.state==PROCESS_RUNNING && !receipt_children[c.tag-100].leases);
        CHECK(cuis_receipt_test_reclaim(&c)==E_OK);
    }
    CHECK(!receipt_active && receipt_import_count==receipt_release_count);

    /* A consuming read authenticates the full self-publication even after
     * its receipt is reclaimed. Wrap the origin ring with the bytes. */
    CHECK(!find_handle(source)->stream_bytes);
    find_handle(source)->stream_head=CUIS_STREAM_BYTES-5;
    for (j=0;j<2;j++) {
        CUIS_STREAM_STATE head;
        CHECK(cuis_receipt_test_launch(source,source,0,"child",tail,environment,&c)>0);
        memset(stream_input,0x52+j,16);c.packet=0x10000;c.bytes=16;
        CHECK(cuis_receipt_test_prepare(&c)==E_OK);
        complete_receipt_child(&c,30+j);
        CHECK(cuis_receipt_test_commit(&c)==16 && cuis_receipt_test_ack(&c)==E_OK);
        CHECK(receipt_fixture_close((KPROC *)run,c.tag)==E_OK && cuis_receipt_test_reclaim(&c)==E_OK);
        CHECK(snapshot_stream(source,16,&head)==16 && head.sender==find_handle(source)->aes_id &&
              (head.flags & CUIS_STREAM_OWN_RECEIPT));
        if (!j) {
            fail_copy_address=0x1000;
            CHECK(cuis_stream_service(CUIS_STREAM_READ,source,0x20000,16,CUIS_STREAM_READ_ORIGIN,0x1000)==EIMBA);
            fail_copy_address=0;
            CHECK(cuis_stream_service(CUIS_STREAM_READ,source,0x20000,16,CUIS_STREAM_READ_ORIGIN,0x1000)==16 &&
                  copied[0]==TRUE && !memcmp(stream_output,stream_input,16));
        } else {
            CHECK(cuis_stream_service(CUIS_STREAM_READ,source,0x20000,8,CUIS_STREAM_READ_ORIGIN,0x1000)==8 && !copied[0]);
            CHECK(cuis_stream_service(CUIS_STREAM_READ,source,0x20000,8,CUIS_STREAM_READ_ORIGIN,0x1000)==8 && !copied[0]);
        }
        CHECK(!find_handle(source)->stream_bytes && !receipt_active);
    }

    /* Retirement closes each endpoint's generic right and preserves bytes
     * already committed to the unrelated receiver. */
    run=&second;CHECK(cuis_stream_service(CUIS_STREAM_READ,replacement,0x20000,16,0,0)==16);run=&first;
    for (j=0;j<5;j++) {
        CUIS_CLIENT *held;
        KSCHED_CLEANUP_SCOPE scope={0};
        extra=cuis_service(CUIS_SESSION_START,CUIS_SESSION_NEW);CHECK(extra>=0);
        CHECK(cuis_receipt_test_launch(extra,replacement,0,"child",tail,environment,&c)>0);
        if(j) {
            memset(stream_input,0x70+j,16);c.packet=0x10000;c.bytes=16;
            CHECK(cuis_receipt_test_prepare(&c)==E_OK);
        }
        if(j>=2) { complete_receipt_child(&c,20+j);CHECK(cuis_receipt_test_commit(&c)==16); }
        if(j>=3) CHECK(cuis_receipt_test_ack(&c)==E_OK);
        if(j==4) CHECK(receipt_fixture_close((KPROC *)run,c.tag)==E_OK && cuis_receipt_test_reclaim(&c)==E_OK);
        held=owned_client(extra);CHECK(client_get(held));
        CHECK(cuis_service(CUIS_SESSION_END,extra)==E_OK && held->retired && !held->receipt_table);
        query=query_identity(c);CHECK(cuis_receipt_test_query(&query)==EACCDN);
        CHECK(receipt_fixture_close((KPROC *)run,c.tag)==EIHNDL);
        if(j>=2) {
            run=&second;CHECK(cuis_stream_service(CUIS_STREAM_READ,replacement,0x20000,16,0,0)==16 && stream_output[0]==0x70+j);run=&first;
        }
        ksched_cleanup_begin(&scope);client_put(held);ksched_cleanup_end(&scope);
        CHECK(!receipt_active && !find_handle(replacement)->stream_bytes);
    }
    /* Exhaust the per-endpoint slots without limiting other endpoints. */
    quota_sources[0]=source;
    for(i=0;i<16;i++) {
        if(i) { quota_sources[i]=cuis_service(CUIS_SESSION_START,CUIS_SESSION_NEW);CHECK(quota_sources[i]>=0); }
        for(j=0;j<16;j++) CHECK(cuis_receipt_test_launch(quota_sources[i],replacement,j,"child",tail,environment,&quota[16*i+j])>0);
    }
    CHECK(receipt_active==256);
    extra=cuis_service(CUIS_SESSION_START,CUIS_SESSION_NEW);CHECK(extra>=0);
    CHECK(cuis_receipt_test_launch(source,replacement,0,"child",tail,environment,&query)==EAGAIN && receipt_active==256);
    CHECK(cuis_receipt_test_launch(extra,replacement,0,"child",tail,environment,&c)>0 && receipt_active==257);
    CHECK(receipt_fixture_close((KPROC *)run,c.tag)==E_OK && cuis_receipt_test_reclaim(&c)==E_OK);
    for(i=0;i<256;i++) CHECK(receipt_fixture_close((KPROC *)run,quota[i].tag)==E_OK && cuis_receipt_test_reclaim(&quota[i])==E_OK);
    query=query_identity(quota[0]);query.packet=0;
    CHECK(cuis_receipt_test_query(&query)==E_OK && query.state==CUIS_RECEIPT_RECLAIMED);
    CHECK(!receipt_active && cuis_receipt_test_launch(extra,replacement,0,"child",tail,environment,&query)>0);
    CHECK(cuis_service(CUIS_SESSION_END,extra)==E_OK);
    for(i=1;i<16;i++)CHECK(cuis_service(CUIS_SESSION_END,quota_sources[i])==E_OK);

    for(i=0;i<receipt_next;i++)CHECK(!receipt_children[i].open && !receipt_children[i].leases);
    CHECK(cuis_service(CUIS_SESSION_END,source)==E_OK);run=&second;
    CHECK(cuis_service(CUIS_SESSION_END,replacement)==E_OK);run=&first;
    CHECK(process_references==refs && !clients && !cleanup_depth && input_irqs && !stream_heap_bad && allocations==frees);
    stream_heap_mode=FALSE;
    return 0;
}
int main(void)
{
    int result=hosted_session_checks();
    if(!result) result=receipt_runtime_checks();
    /* CHECK retains its source line for diagnostics. Host exit codes are only
     * eight bits: a failed assertion must never wrap to success. */
    return result ? 1:0;
}
