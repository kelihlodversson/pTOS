/* Standard GEM shutdown coordination. No GUI wire format crosses into the
 * native stream batch implementation as anything other than bounded opaque bytes.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "libaes.h"
#include "gemerror.h"
#include "application.h"
#include "app_context.h"
#include "cuis_poll.h"
#include "transport.h"
#include "lifecycle.h"
#include "string.h"

void aes_lifecycle_reset(BOOL acc, AESGLOBAL *global)
{
    AES_LIFECYCLE_STATE *state = &aes_app_context(global)->lifecycle;
    state->accessory = acc;
    state->coordinator = state->reset_wait_display = FALSE;
    state->stale_window_bytes = 0;
    state->stale_window_serial = 0;
    state->capabilities = 0;
    state->reset_token = state->request_token = state->owner_token = 0;
}
BOOL aes_lifecycle_wait_display(AESGLOBAL *global)
{
    AES_LIFECYCLE_STATE *state = &aes_app_context(global)->lifecycle;
    return state->reset_wait_display;
}
BOOL aes_lifecycle_listening(AESGLOBAL *global)
{
    AES_LIFECYCLE_STATE *state = &aes_app_context(global)->lifecycle;
    return state->accessory || state->coordinator || (state->capabilities & NM_APTERM);
}

static LONG reject(LONG session, LONG token)
{
    WORD failure[8] = { AP_TFAIL,1,0,0,0,0,0,0 };
    return aes_batch_call(CUIS_BATCH_SETTLE,session,token,(uintptr_t)failure,sizeof(failure),0,0);
}
static LONG batch_token(LONG session)
{
    CUIS_BATCH_STATUS status;
    LONG result = aes_batch_status(session,&status);

    return result == E_OK ? (LONG)status.token : result;
}

LONG aes_lifecycle_messages(AESGLOBAL *global)
{
    AES_LIFECYCLE_STATE *state = &aes_app_context(global)->lifecycle;
    WORD data[CUIS_BATCH_BYTES/2];
    CUIS_BATCH_STATUS status;
    LONG session, token, work, bytes, result;
    ULONG i, entries = 0;
    BOOL term = FALSE;
    if (!aes_lifecycle_listening(global)) return E_OK;
    session = aes_application_session(global);
    if (session < 0) return session;
    result = aes_batch_status(session,&status);
    if (result != E_OK) return result;
    token = status.token;
    if (!token) { state->coordinator = state->reset_wait_display = FALSE; return E_OK; }
    if (state->reset_wait_display && token != state->request_token) state->reset_wait_display = FALSE;
    work = status.work;
    if (!work) return E_OK;
    if (work == CUIS_BATCH_ACCEPT)
        result = aes_batch_call(CUIS_BATCH_SETTLE,session,token,0,0,0,0);
    else if (work == CUIS_BATCH_DRAINED) {
        WORD completed[8]={SHUT_COMPLETED,0,0,0,0,0,0,0};
        result=aes_batch_call(CUIS_BATCH_PUBLISH,session,token,(uintptr_t)completed,sizeof(completed),0,work);
    } else {
        bytes = aes_batch_call(CUIS_BATCH_READ,session,token,(uintptr_t)data,sizeof(data),0,0);
        if (bytes < 0) return bytes == EACCDN || bytes == EAGAIN ? E_OK : bytes;
        if (work == CUIS_BATCH_REQUEST) {
            if (!bytes || bytes % 16) { (void)reject(session,token); return E_OK; }
            for (i = 0; i < (ULONG)bytes/2; i += 8) {
                /* Validate the whole request before publishing any of it.
                 * Native clients can supply arbitrary bytes and tags. */
                if (data[i+2] || term) { (void)reject(session,token); return E_OK; }
                if (data[i] == AC_CLOSE) {
                    WORD slot = data[i+3];
                    CUIS_ENTRY_STATE entry;
                    if (!state->accessory || slot < 0 || slot >= 6 || (entries & (1UL << slot)) ||
                        cuis_call6(CUIS_ENTRY_INFO,session,slot,0,(uintptr_t)&entry,0,0) != E_OK ||
                        entry.owner != (ULONG)session) {
                        (void)reject(session,token); return E_OK;
                    }
                    entries |= 1UL << slot;
                } else if (data[i] == AP_TERM) {
                    if (!(state->capabilities & NM_APTERM) || data[i+1] != -1 || data[i+5] != AP_TERM ||
                        (state->accessory && !entries)) { (void)reject(session,token); return E_OK; }
                    term = TRUE;
                } else { (void)reject(session,token); return E_OK; }
            }
        }
        if (work == CUIS_BATCH_REQUEST) {
            result = aes_window_messages_poll(session,global);
            if (result < 0) return result;
            if (aes_frames_wait_display(global) || aes_windows_pending(global)) return E_OK;
        }
        if (work == CUIS_BATCH_REPLY) {
            if (bytes!=16 || data[0]!=AP_TFAIL || data[2]) {
                memset(data,0,16);
                data[0]=AP_TFAIL;
                data[1]=1;
            }
            /* The reply policy releases registration atomically with publication. */
            result=aes_batch_call(CUIS_BATCH_PUBLISH,session,token,(uintptr_t)data,16,1,work);
        } else result=aes_batch_call(CUIS_BATCH_PUBLISH,session,token,0,0,0,0);
        if (result == E_OK && work == CUIS_BATCH_REQUEST) state->request_token = token;
    }
    return result == EAGAIN || result == EACCDN ? E_OK : result;
}

static BOOL request_message(const AES_LIFECYCLE_STATE *state, const CUIS_STREAM_STATE *head)
{
    return head->batch && head->batch == (ULONG)state->request_token && !(head->batch_offset % 16) &&
        !(head->flags & CUIS_STREAM_BATCH_RESULT);
}

BOOL aes_lifecycle_record_visible(AESGLOBAL *global, const PTOS_SOCKET_RECORD *record, ULONG name)
{
    AES_LIFECYCLE_STATE *state = &aes_app_context(global)->lifecycle;
    UQUAD serial = ((UQUAD)record->serial_high << 32) | record->serial_low;

    switch (record->provenance) {
    case PTOS_RECORD_BATCH_REQUEST:
        return record->tag == (ULONG)state->request_token && (name == AC_CLOSE || name == AP_TERM);
    case PTOS_RECORD_BATCH_REFUSAL:
        return record->tag == (ULONG)state->owner_token && !record->part &&
            (name == AP_TFAIL || name == SHUT_COMPLETED);
    case PTOS_RECORD_BATCH_COMPLETE:
        return record->tag == (ULONG)state->owner_token && !record->part && name == SHUT_COMPLETED;
    default:
        return serial > state->stale_window_serial || name < WM_REDRAW || name > WM_MOVED;
    }
}

LONG aes_lifecycle_record_prepare(AESGLOBAL *global, const PTOS_SOCKET_RECORD *record, ULONG name, BOOL polling)
{
    AES_LIFECYCLE_STATE *state = &aes_app_context(global)->lifecycle;
    LONG result;
    state->reset_wait_display = FALSE;
    if (!aes_lifecycle_record_visible(global,record,name)) return 0;
    if (record->provenance != PTOS_RECORD_BATCH_REQUEST || name != AC_CLOSE ||
        state->reset_token == (LONG)record->tag) return 1;
    result = aes_windows_reset_policy(global,polling,record->tag,
                                      ((UQUAD)record->serial_high << 32) | record->serial_low);
    if (result == EAGAIN) {
        state->reset_wait_display = TRUE;
        return result;
    }
    if (result != E_OK) {
        (void)reject(aes_app_context(global)->session,record->tag);
        return 0;
    }
    state->reset_token = record->tag;
    state->stale_window_serial = ((UQUAD)record->tail_high << 32) | record->tail_low;
    return 1;
}

void aes_lifecycle_record_finish(AESGLOBAL *global, const PTOS_SOCKET_RECORD *record, ULONG name)
{
    AES_LIFECYCLE_STATE *state = &aes_app_context(global)->lifecycle;
    if (record->provenance == PTOS_RECORD_BATCH_REFUSAL && name == AP_TFAIL) {
        state->coordinator = FALSE;
        state->owner_token = 0;
    }
}

/* Translate a complete AES header at the point where native code interprets
 * it. Byte-stream reads retain the byte order chosen by the destination. */
void aes_message_copy(void *destination, const void *source, BOOL classic_stream_be)
{
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (classic_stream_be) {
        UBYTE *out = destination;
        const UBYTE *in = source;
        unsigned int i;
        for (i = 0; i < 16; i += 2) {
            UBYTE high = in[i];
            out[i] = in[i+1];
            out[i+1] = high;
        }
        return;
    }
#else
    (void)classic_stream_be;
#endif
    if (destination != source) memcpy(destination,source,16);
}

/* Standard GEM messages use the origin of the successful dequeue. Arbitrary
 * byte transfers keep the appl_read stream contract. */
LONG aes_lifecycle_read(void *buffer, LONG bytes, AESGLOBAL *global, BOOL polling, BOOL payload)
{
    AES_APP_CONTEXT *context = aes_app_context(global);
    AES_LIFECYCLE_STATE *state = &context->lifecycle;
    CUIS_STREAM_REQUEST request = {0};
    CUIS_STREAM_STATE head;
    WORD message[8];
    LONG session = aes_application_session(global), result;
    BOOL reset = FALSE, discard_close = FALSE, obsolete;
    if (session < 0) return session;
    state->reset_wait_display = FALSE;
    request.buffer = (uintptr_t)buffer;
    request.output = (uintptr_t)&head;
    request.length = bytes;
    request.session = (ULONG)session + 1;
    if (bytes == 16 && !payload) {
        /* Preflight the caller's full buffer before applying close policy.
         * A close awaiting display ownership leaves the exact head queued. */
        request.flags = CUIS_STREAM_SNAPSHOT;
        result = (LONG)aes_gemdos_call(GEMDOS_FCNTL32,context->wait_fd,(uintptr_t)&request,CUIS_FD_STREAM);
        if (result != 16) return result;
        aes_message_copy(message,buffer,context->classic_stream_be);
        if (message[0] == AC_CLOSE && request_message(state,&head) && state->reset_token != (LONG)head.batch) {
            result = aes_windows_reset_policy(global,polling,head.batch,head.head);
            if (result == EAGAIN) { state->reset_wait_display = TRUE; return EAGAIN; }
            if (result != E_OK) {
                (void)reject(session,head.batch);
                discard_close = TRUE;
            } else {
                state->reset_token = head.batch;
                state->stale_window_bytes = head.queued;
                reset = TRUE;
            }
        }
        request.expected_head = head.head;
        request.flags = 0;
    }
    result = (LONG)aes_gemdos_call(GEMDOS_FCNTL32,context->wait_fd,(uintptr_t)&request,CUIS_FD_STREAM);
    if (result <= 0) return result;
    if (reset) state->stale_window_bytes = head.queued;
    obsolete = state->stale_window_bytes != 0;
    state->stale_window_bytes = (ULONG)result >= state->stale_window_bytes ?
        0 : state->stale_window_bytes - (ULONG)result;
    if (result == 16 && bytes == 16 && !payload) {
        aes_message_copy(message,buffer,context->classic_stream_be);
        if (message[0] == CH_EXIT)
            return (head.flags & CUIS_STREAM_OWN_RECEIPT) ? result : 0;
        if (obsolete && message[0] >= WM_REDRAW && message[0] <= WM_MOVED && message[3] > 0) return 0;
        if (message[0] == AC_CLOSE || message[0] == AP_TERM)
            return !discard_close && request_message(state,&head) ? result : 0;
        if (message[0] == AP_TFAIL || message[0] == SHUT_COMPLETED) {
            if (!(head.flags & CUIS_STREAM_BATCH_RESULT) || !head.batch ||
                head.batch != (ULONG)state->owner_token || head.batch_offset) return 0;
            if (message[0] == SHUT_COMPLETED && !(head.flags & CUIS_STREAM_BATCH_COMPLETE)) {
                /* An opaque native refusal cannot claim successful completion. */
                memset(message,0,sizeof(message));
                message[0] = AP_TFAIL; message[1] = 1;
            }
            if (message[0] == AP_TFAIL) { state->coordinator = FALSE; state->owner_token = 0; }
            aes_message_copy(buffer,message,context->classic_stream_be);
        }
    }
    return result;
}

WORD aes_lifecycle_write(WORD mode, WORD flags, WORD action, const void *command, AESGLOBAL *global)
{
    AES_LIFECYCLE_STATE *state;
    LONG session = aes_application_session(global), token, peer, after, tag, result;
    WORD data[CUIS_BATCH_BYTES/2];
    ULONG slot, used;
    CUIS_PEER_STATE target;
    BOOL acc;
    if (session < 0) return 0;
    state = &aes_app_context(global)->lifecycle;
    if (mode == SWM_REZCHANGE) return 0; /* x32 has no live mode-switch backend. */
    if (mode == SWM_NEWMSG) {
        CUIS_ENDPOINT_METADATA metadata = { .fields = CUIS_META_TAG };

        if ((UWORD)flags & ~NM_APTERM) return 0;
        metadata.tag = (state->accessory ? APP_ACCESSORY : APP_APPLICATION) | ((ULONG)flags << 8);
        if (cuis_call6(CUIS_ENDPOINT_PUBLISH,session,(uintptr_t)&metadata,0,0,0,0) != E_OK) return 0;
        state->capabilities = flags; return 1;
    }
    if (mode == SWM_AESMSG) {
        if (!command) return 0;
        memcpy(data,command,16);
        if (data[0] != AP_TFAIL) return 0;
        token = batch_token(session);
        return token > 0 && aes_batch_call(CUIS_BATCH_SETTLE,session,token,(uintptr_t)data,16,16,0) == E_OK;
    }
    if (mode != SWM_SHUTDOWN || action < SD_ABORT || action > SD_COMPLETE) return 0;
    if (action == SD_ABORT) {
        token = batch_token(session);
        if (token <= 0 || cuis_call6(CUIS_ENDPOINT_BARRIER,session,CUIS_BARRIER_RELEASE,token,0,0,0) != E_OK) return 0;
        state->coordinator = FALSE; state->owner_token = 0; return 1;
    }
    token = cuis_call6(CUIS_ENDPOINT_BARRIER,session,CUIS_BARRIER_ACQUIRE_WORDS,0,0,0,0);
    if (token <= 0) return 0;
    state->coordinator = TRUE; state->owner_token = token; after = -1;
    for (;;) {
        result = cuis_call6(CUIS_PEER_QUERY,session,(QUAD)after,CUIS_PEER_AFTER,(uintptr_t)&target,0,0);
        if (result == EFILNF) break;
        if (result != E_OK) goto failed;
        after = peer = (LONG)target.endpoint;
        if (peer == session) continue;
        tag = target.tag;
        if ((tag & 255) != APP_APPLICATION && (tag & 255) != APP_ACCESSORY) goto failed;
        acc = (tag & 255) == APP_ACCESSORY;
        if ((!acc || action == SD_COMPLETE) && !(tag & (NM_APTERM << 8))) goto failed;
        memset(data,0,sizeof(data)); used = 0;
        if (acc) {
            for (slot = 0; slot < 6; slot++) {
                CUIS_ENTRY_STATE entry;
                result = cuis_call6(CUIS_ENTRY_INFO,session,slot,0,(uintptr_t)&entry,0,0);
                if (result == EFILNF) continue;
                if (result != E_OK) goto failed;
                if (entry.owner == (ULONG)peer) { data[used] = AC_CLOSE; data[used+3] = slot; used += 8; }
            }
            if (!used) goto failed; /* The peer accessory has no Desk entry. */
        }
        if (!acc || action == SD_COMPLETE) {
            data[used] = AP_TERM; data[used+1] = -1; data[used+5] = AP_TERM; used += 8;
        }
        result = aes_batch_call(CUIS_BATCH_STAGE,session,token,peer,(uintptr_t)data,used*2,!acc || action == SD_COMPLETE);
        if (result != E_OK && result != EFILNF) goto failed;
    }
    if (aes_batch_call(CUIS_BATCH_SEAL,session,token,16,16,0,0) != E_OK) goto failed;
    return 1;
failed:
    (void)cuis_call6(CUIS_ENDPOINT_BARRIER,session,CUIS_BARRIER_RELEASE,token,0,0,0);
    state->coordinator = FALSE; state->owner_token = 0; return 0;
}
