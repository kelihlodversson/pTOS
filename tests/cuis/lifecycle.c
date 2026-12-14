/* Receiver policy and delivery ordering over an untrusted native request. */
#include <stdio.h>
#include "native_fd_abi.h"
#include "gem.h"
#include "gemerror.h"
#include "lifecycle.h"
#include "app_context.h"
#include "cuis_poll.h"
#include "application.h"
#include "transport.h"
#include "string.h"
#define VERIFY(c) do { if (!(c)) { fprintf(stderr,"lifecycle:%d\n",__LINE__); return 1; } } while (0)
static WORD packet[CUIS_BATCH_BYTES/2], stream[256];
static LONG token, work, tag;
static LONG result_id = EFILNF, result_offset, result_bytes;
static ULONG bytes, queued, consumed, request_start, published, rejected, resets, windows;
static BOOL reset_fails, reset_busy, reset_appends, last_poll, pending_notice, notice_blocked;
static LONG phase, published_token;
static BOOL published_result, late_refusal, self_receipt;
static BOOL override_head;
LONG aes_window_messages_poll(LONG session, AESGLOBAL *global)
{
    (void)session; (void)global;
    if (pending_notice && !notice_blocked) {
        memset((UBYTE *)stream+queued,0,16);
        stream[queued/2] = WM_REDRAW; stream[queued/2+3] = 7;
        queued += 16; pending_notice = FALSE;
    }
    return E_OK;
}
BOOL aes_frames_wait_display(AESGLOBAL *global) { (void)global; return notice_blocked; }
BOOL aes_windows_pending(AESGLOBAL *global) { (void)global; return FALSE; }
LONG aes_application_session(AESGLOBAL *global) { (void)global; return 42; }
LONG aes_windows_reset_policy(AESGLOBAL *global, BOOL polling, LONG token, UQUAD head)
{
    (void)global; (void)token; last_poll = polling;
    if (head != consumed + 1) return EAGAIN;
    if (reset_busy) return EAGAIN;
    resets++;
    if (reset_fails) return EACCDN;
    if (reset_appends) {
        memset((UBYTE *)stream + queued,0,16);
        stream[queued/2] = WM_REDRAW;
        stream[queued/2+3] = 7;
        queued += 16;
        reset_appends = FALSE;
    }
    windows = 0; return E_OK;
}
LONG cuis_call6(ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f)
{
    ULONG batch=~(ULONG)0;
    if (fn==CUIS_SHUTDOWN_BATCH) {
        batch=(ULONG)(b>>32);
        b=(ULONG)b;
    }
    (void)a; (void)e; (void)f;
    if (fn == CUIS_ENDPOINT_BARRIER && b==CUIS_BARRIER_ACQUIRE_WORDS) { work = 0; return ++token; }
    if (batch == CUIS_BATCH_SEAL) return c==16 && d==16 && !e && !f ? E_OK:EINVAL;
    if (fn == CUIS_ENDPOINT_BARRIER && b==CUIS_BARRIER_RELEASE) { token = 0; return E_OK; }
    if (fn == CUIS_PEER_QUERY) {
        CUIS_PEER_STATE *state = (CUIS_PEER_STATE *)(uintptr_t)d;
        if (c == CUIS_PEER_AFTER) return EFILNF;
        if (tag < 0) return tag;
        state->tag = tag;
        return E_OK;
    }
    if (fn == CUIS_ENDPOINT_PUBLISH) {
        const CUIS_ENDPOINT_METADATA *metadata = (const void *)(uintptr_t)b;

        if (tag < 0) return tag;
        tag = (LONG)metadata->tag;
        return E_OK;
    }
    if (fn == CUIS_ENTRY_INFO) {
        CUIS_ENTRY_STATE *entry = (CUIS_ENTRY_STATE *)(uintptr_t)d;
        if (b >= 2) return EFILNF;
        entry->owner = 42;
        return E_OK;
    }
    if (batch == CUIS_BATCH_QUERY) {
        CUIS_BATCH_STATUS *state = (CUIS_BATCH_STATUS *)(uintptr_t)c;
        *state = (CUIS_BATCH_STATUS){ .token = token, .work = work, .phase = phase };
        return E_OK;
    }
    if ((LONG)b != token) return EACCDN;
    if (batch == CUIS_BATCH_READ) { memcpy((void *)(uintptr_t)c,packet,bytes); return bytes; }
    if (batch == CUIS_BATCH_SETTLE) { rejected++; work = 0; return E_OK; }
    if (batch == CUIS_BATCH_PUBLISH) {
        if (late_refusal) {
            late_refusal=FALSE; work=CUIS_BATCH_REPLY; phase=3;
            memset(packet,0,16); packet[0]=AP_TFAIL; packet[1]=23; bytes=16;
        }
        if (f != (work==CUIS_BATCH_REPLY || work==CUIS_BATCH_DRAINED ? (UQUAD)work:0)) return EAGAIN;
        if (c || d) { bytes = d; memcpy(packet,(void *)(uintptr_t)c,bytes); }
        published_result = work==CUIS_BATCH_REPLY || work==CUIS_BATCH_DRAINED;
        published_token = token;
        request_start = queued; memcpy((UBYTE *)stream+queued,packet,bytes);
        queued += bytes; published++; work = 0;
        if (published_result && e) token=0;
        return E_OK;
    }
    (void)d; return EINVFN;
}
static void begin(BOOL acc, WORD consent, const WORD *request, ULONG size)
{
    aes_lifecycle_reset(acc,&aes_global);
    token++; work = CUIS_BATCH_REQUEST; tag = acc ? APP_ACCESSORY : APP_APPLICATION;
    bytes = size; memcpy(packet,request,size);
    queued = consumed = published = rejected = resets = 0;
    reset_fails = reset_busy = reset_appends = pending_notice = notice_blocked = published_result = FALSE;
    phase = 2; windows = 2;
    aes_lifecycle_write(SWM_NEWMSG,consent,0,NULL,&aes_global);
}
static LONG test_receive(WORD message[8], BOOL polling)
{
    PTOS_SOCKET_RECORD record = {0};
    LONG offset, result;
    WORD name;

    if (queued - consumed < 16) return EAGAIN;
    memcpy(message,(UBYTE *)stream + consumed,16);
    name = message[0];
    record.serial_low = consumed + 1;
    record.tail_low = queued;
    offset = consumed >= request_start && consumed + 16 <= request_start + bytes ?
        (LONG)(consumed - request_start) : EFILNF;
    if (override_head) {
        if (result_id > 0 && result_bytes == 16) {
            record.tag = result_id;
            record.part = result_offset;
            record.provenance = CUIS_BATCH_FINISHED == phase ? PTOS_RECORD_BATCH_COMPLETE : PTOS_RECORD_BATCH_REFUSAL;
        }
    } else if (offset >= 0) {
        record.tag = published_token;
        record.part = offset;
        record.provenance = published_result ? PTOS_RECORD_BATCH_REFUSAL : PTOS_RECORD_BATCH_REQUEST;
    }
    if (name == CH_EXIT && self_receipt) record.provenance = PTOS_RECORD_CHILD_EXIT;
    result = aes_lifecycle_record_prepare(&aes_global,&record,name,
                                          name >= WM_REDRAW && name <= WM_MOVED && message[3] > 0,polling);
    if (result < 0) return result;
    consumed += 16;
    record.tail_low = queued;
    if (!result) return 0;
    if (record.provenance == PTOS_RECORD_APPLICATION &&
        (name == CH_EXIT || name == AP_TERM || name == AC_CLOSE || name == AP_TFAIL || name == SHUT_COMPLETED))
        return 0;
    if (record.provenance == PTOS_RECORD_BATCH_REFUSAL && name == SHUT_COMPLETED) {
        memset(message,0,16);
        message[0] = AP_TFAIL;
        message[1] = 1;
    }
    aes_lifecycle_record_finish(&aes_global,&record,message[0]);
    return 16;
}

static LONG next(WORD message[8])
{
    LONG result = test_receive(message,FALSE);
    return result == 16 ? E_OK : result == 0 ? EAGAIN : result;
}
static LONG deliver(WORD message[8])
{
    LONG result;
    override_head = TRUE;
    queued = 16;
    consumed = 0;
    memcpy(stream,message,16);
    result = next(message);
    override_head = FALSE;
    return result;
}
int main(void)
{
    AES_APP_CONTEXT context = { 0 };
    WORD request[24] = { AC_CLOSE,0,0,0,0,0,0,0,
                         AC_CLOSE,0,0,1,0,0,0,0,
                         AP_TERM,-1,0,0,0,AP_TERM,0,0 };
    LONG old_token, new_token;
    unsigned i;
    static const ULONG malformed_lengths[] = { 1,15,16,17,32,128 };
    WORD refusal[8] = { AP_TFAIL,23,0,0,0,0,0,0 };
    WORD message[8], term[8] = { AP_TERM,-1,0,0,0,AP_TERM,0,0 };
    aes_global.ap_3resv = &context;
    context.session = 42;
    begin(FALSE,NM_APTERM,request,16); /* AC_CLOSE cannot reset an application. */
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && rejected == 1 && !published && !resets && windows == 2);
    request[8] = 1234;
    begin(TRUE,NM_APTERM,request,32); /* Validate the suffix before any effect. */
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && rejected == 1 && !published && !resets && windows == 2);
    request[8] = AC_CLOSE;
    begin(TRUE,0,request,48); /* Accessory did not consent to AP_TERM. */
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && rejected == 1 && !published && !resets);
    request[3] = 2;
    begin(TRUE,NM_APTERM,request,48); /* Only the receiver's registered IDs. */
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && rejected == 1 && !published && !resets);
    request[3] = 0;
    begin(TRUE,NM_APTERM,request,48);
    /* A queued AC_OPEN and window message must finish before the reset. */
    memset(stream,0,32); stream[0] = AC_OPEN; stream[8] = WM_REDRAW; queued = 32;
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && published == 1 && !rejected && !resets && windows == 2);
    VERIFY(next(message) == E_OK && message[0] == AC_OPEN); windows++;
    VERIFY(next(message) == E_OK && message[0] == WM_REDRAW && windows == 3 && !resets);
    VERIFY(next(message) == E_OK && message[0] == AC_CLOSE && resets == 1 && !windows);
    VERIFY(next(message) == E_OK && message[0] == AC_CLOSE && resets == 1);
    VERIFY(next(message) == E_OK && message[0] == AP_TERM && resets == 1);
    /* Identical payloads without authenticated stream provenance are ignored. */
    VERIFY(deliver(term) == EAGAIN);
    begin(FALSE,NM_APTERM,term,16);
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && published == 1 && next(message) == E_OK && !resets);
    begin(TRUE,NM_APTERM,request,48); reset_fails = TRUE;
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && next(message) == EAGAIN && rejected == 1);
    VERIFY(windows == 2);
    /* Pending native notices are flushed before the lifecycle append. */
    begin(TRUE,0,request,32); pending_notice = notice_blocked = TRUE;
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && !published && !resets);
    notice_blocked = FALSE;
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && published == 1);
    VERIFY(next(message) == E_OK && message[0] == WM_REDRAW && !resets);
    /* A late window notice is obsolete even if its ID is reused.
     * A desktop redraw behind the same request remains deliverable. */
    memset((UBYTE *)stream+queued,0,48);
    stream[queued/2] = WM_REDRAW; stream[queued/2+3] = 7;
    stream[queued/2+8] = WM_REDRAW;
    stream[queued/2+16] = 1234; queued += 48;
    reset_busy = TRUE;
    VERIFY(test_receive(message,TRUE) == EAGAIN && last_poll);
    VERIFY(consumed == 16 && !resets && aes_lifecycle_wait_display(&aes_global) && !rejected);
    VERIFY(test_receive(message,TRUE) == EAGAIN && consumed == 16);
    reset_busy = FALSE; reset_appends = TRUE;
    VERIFY(test_receive(message,FALSE) == 16 && message[0] == AC_CLOSE && resets == 1 && !last_poll);
    VERIFY(!aes_lifecycle_wait_display(&aes_global)); windows = 1; /* A new window reused ID 7. */
    VERIFY(test_receive(message,TRUE) == 16 && message[0] == AC_CLOSE);
    VERIFY(test_receive(message,TRUE) == 0 && windows == 1);
    VERIFY(test_receive(message,TRUE) == 16 && message[0] == WM_REDRAW && !message[3]);
    VERIFY(test_receive(message,TRUE) == 16 && message[0] == 1234);
    VERIFY(test_receive(message,TRUE) == 0 && consumed == queued);
    begin(TRUE,0,request,32);
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK);
    reset_busy = TRUE;
    VERIFY(test_receive(message,TRUE) == EAGAIN && aes_lifecycle_wait_display(&aes_global));
    token = 0;
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && !aes_lifecycle_wait_display(&aes_global));
    VERIFY(test_receive(message,TRUE) == 0 && !resets);
    begin(FALSE,NM_APTERM,term,16);
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && published == 1);
    token = 0;
    VERIFY(test_receive(message,TRUE) == 0 && consumed == queued);
    aes_lifecycle_reset(FALSE,&aes_global);
    VERIFY(aes_lifecycle_write(SWM_SHUTDOWN,0,SD_COMPLETE,NULL,&aes_global) == 1);
    old_token = token;
    /* Ordinary-write refusals cannot bypass native participant checks. */
    result_id = EFILNF; result_offset = 0; result_bytes = 16;
    VERIFY(deliver(refusal) == EAGAIN);
    VERIFY(aes_lifecycle_write(SWM_SHUTDOWN,0,SD_ABORT,NULL,&aes_global) == 1);
    token = old_token; /* The transport never recycles tokens. */
    VERIFY(aes_lifecycle_write(SWM_SHUTDOWN,0,SD_COMPLETE,NULL,&aes_global) == 1);
    new_token = token; VERIFY(new_token > old_token);
    result_id = old_token;
    VERIFY(deliver(refusal) == EAGAIN);
    result_id = new_token; result_bytes = 8;
    VERIFY(deliver(refusal) == EAGAIN);
    result_bytes = 16; result_offset = 8;
    VERIFY(deliver(refusal) == EAGAIN);
    result_offset = 0;
    /* The correct refusal survives global cohort teardown before delivery. */
    token = 0;
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK);
    VERIFY(deliver(refusal) == E_OK);
    VERIFY(deliver(refusal) == EAGAIN);
    /* Authenticated rejection bytes are not a successful completion. */
    token = new_token;
    VERIFY(aes_lifecycle_write(SWM_SHUTDOWN,0,SD_COMPLETE,NULL,&aes_global) == 1);
    result_id = token; phase = 3;
    message[0] = SHUT_COMPLETED;
    VERIFY(deliver(message) == E_OK && message[0] == AP_TFAIL);
    VERIFY(aes_lifecycle_write(SWM_SHUTDOWN,0,SD_COMPLETE,NULL,&aes_global) == 1);
    result_id = token; phase = CUIS_BATCH_FINISHED; message[0] = SHUT_COMPLETED;
    VERIFY(deliver(message) == E_OK && message[0] == SHUT_COMPLETED);
    for (i = 0; i < sizeof(malformed_lengths)/sizeof(malformed_lengths[0]); i++) {
        begin(FALSE,0,request,16);
        VERIFY(aes_lifecycle_write(SWM_SHUTDOWN,0,SD_COMPLETE,NULL,&aes_global) == 1);
        memset(packet,0,sizeof(packet)); packet[0] = 1234;
        bytes = malformed_lengths[i]; phase = 3; work = CUIS_BATCH_REPLY;
        VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && published == 1 && queued == 16 && !token);
        VERIFY(next(message) == E_OK && message[0] == AP_TFAIL && message[1] == 1);
        /* Normalization preserves the next message boundary for all lengths. */
        memset(stream+8,0,16); stream[8] = 4321; queued += 16;
        VERIFY(next(message) == E_OK && message[0] == 4321);
    }
    begin(FALSE,0,request,16);
    VERIFY(aes_lifecycle_write(SWM_SHUTDOWN,0,SD_COMPLETE,NULL,&aes_global) == 1);
    work=CUIS_BATCH_DRAINED; late_refusal=TRUE;
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && !published && token);
    VERIFY(aes_lifecycle_messages(&aes_global) == E_OK && published == 1 && !token);
    VERIFY(next(message) == E_OK && message[0] == AP_TFAIL && message[1] == 23);
    {
        /* The delivery policy depends on the consuming read's origin. */
        const WORD child_notice[8] = { CH_EXIT,0,0,11,37,0,0,0 };
        queued = consumed = 0;
        memcpy(stream,child_notice,16); queued = 16;
        VERIFY(next(message) == EAGAIN && consumed == 16);
        self_receipt = TRUE;
        memcpy(stream+8,child_notice,16); queued = 32;
        VERIFY(next(message) == E_OK && !memcmp(message,child_notice,16));
    }
    puts("Lifecycle receiver consent, complete preflight, provenance and ordered reset: PASS");
    return 0;
}
