/* Standard GEM shutdown coordination. No GUI wire format crosses into the
 * native stream batch implementation as anything other than bounded opaque bytes.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "libaes.h"
#include "gemerror.h"
#include "application.h"
#include "app_context.h"
#include "transport.h"
#include "lifecycle.h"
#include "string.h"

#define DELIVERY_DEFERRED 1L
void aes_lifecycle_reset(BOOL acc, AESGLOBAL *global)
{
    AES_LIFECYCLE_STATE *state = &aes_app_context(global)->lifecycle;
    state->accessory = acc;
    state->coordinator = state->reset_wait_display = FALSE;
    state->stale_window_bytes = 0;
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
LONG aes_lifecycle_messages(AESGLOBAL *global)
{
    AES_LIFECYCLE_STATE *state = &aes_app_context(global)->lifecycle;
    WORD data[CUIS_BATCH_BYTES/2];
    LONG session, token, work, bytes, result;
    ULONG i, entries = 0;
    BOOL term = FALSE;
    if (!aes_lifecycle_listening(global)) return E_OK;
    session = aes_application_session(global);
    if (session < 0) return session;
    token = aes_batch_call(CUIS_BATCH_QUERY,session,CUIS_BATCH_ID,0,0,0,0);
    if (token == EFILNF) { state->coordinator = state->reset_wait_display = FALSE; return E_OK; }
    if (token < 0) return token;
    if (state->reset_wait_display && token != state->request_token) state->reset_wait_display = FALSE;
    work = aes_batch_call(CUIS_BATCH_QUERY,session,CUIS_BATCH_WORK,0,0,0,0);
    if (work < 0) return work == EACCDN ? E_OK : work;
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

/* Only standard 16-byte message reads interpret reserved system messages;
 * arbitrary byte transfers retain the ordinary appl_read stream contract. */
LONG aes_lifecycle_deliver(void *buffer, LONG bytes, AESGLOBAL *global, BOOL polling)
{
    AES_LIFECYCLE_STATE *state = &aes_app_context(global)->lifecycle;
    WORD message[8];
    LONG session, token, offset, length, result;
    if (bytes != 16) return E_OK;
    memcpy(message,buffer,16);
    if (message[0] != AP_TERM && message[0] != AC_CLOSE &&
        message[0] != AP_TFAIL && message[0] != SHUT_COMPLETED) return E_OK;
    session = aes_application_session(global);
    if (session < 0) return session;
    if (message[0] == AP_TFAIL || message[0] == SHUT_COMPLETED) {
        token = aes_batch_call(CUIS_BATCH_QUERY,session,CUIS_BATCH_RESULT_ID,0,0,0,0);
        offset = aes_batch_call(CUIS_BATCH_QUERY,session,CUIS_BATCH_RESULT_OFFSET,0,0,0,0);
        length = aes_batch_call(CUIS_BATCH_QUERY,session,CUIS_BATCH_RESULT_BYTES,0,0,0,0);
        if (token <= 0 || token != state->owner_token || offset != 0 || length != 16) return EAGAIN;
        if (message[0] == SHUT_COMPLETED && aes_batch_call(CUIS_BATCH_QUERY,session,
            CUIS_BATCH_STATE,0,0,0,0) != CUIS_BATCH_FINISHED) {
            /* A native rejection is opaque; its bytes cannot assert success. */
            memset(message,0,sizeof(message)); message[0] = AP_TFAIL; message[1] = 1;
            memcpy(buffer,message,sizeof(message));
        }
        if (message[0] == AP_TFAIL) { state->coordinator = FALSE; state->owner_token = 0; }
        return E_OK;
    }
    token = aes_batch_call(CUIS_BATCH_QUERY,session,CUIS_BATCH_ID,0,0,0,0);
    if (token <= 0 || token != state->request_token) return EAGAIN;
    offset = aes_batch_call(CUIS_BATCH_QUERY,session,CUIS_BATCH_READ_OFFSET,0,0,0,0);
    length = aes_batch_call(CUIS_BATCH_QUERY,session,CUIS_BATCH_READ_BYTES,0,0,0,0);
    if (offset < 0 || offset % 16 || length != 16) return EAGAIN;
    if (message[0] == AC_CLOSE && state->reset_token != token) {
        /* Earlier queued AC_OPEN and window messages have now been delivered.
         * Reset immediately before the first actual AC_CLOSE reaches the app. */
        result = aes_windows_reset_policy(global,polling,token);
        if (result == EAGAIN) { state->reset_wait_display = TRUE; return DELIVERY_DEFERRED; }
        state->reset_wait_display = FALSE;
        if (result != E_OK) { (void)reject(session,token); return EAGAIN; }
        state->reset_token = token;
        result = cuis_call6(CUIS_STREAM_PENDING,session,0,0,0,0,0);
        if (result < 0) return result;
        state->stale_window_bytes = (ULONG)result;
    }
    return E_OK;
}

/* Peek leaves a reset blocked by another client queued in the native stream.
 * Consume only after policy/cleanup succeeds, preserving byte order and the
 * trusted read metadata used by the desktop's lifecycle checks. */
LONG aes_lifecycle_read(void *buffer, LONG bytes, AESGLOBAL *global, BOOL polling)
{
    AES_LIFECYCLE_STATE *state = &aes_app_context(global)->lifecycle;
    WORD message[8], consumed[8];
    LONG session = aes_application_session(global), result, policy = E_OK, own_receipt = 0;
    if (session < 0) return session;
    state->reset_wait_display = FALSE;
    if (bytes == 16) {
        /* Preserve the native whole-buffer validation of appl_read: an
         * invalid destination must fail before cleanup or consumption. */
        result = cuis_call6(CUIS_STREAM_PEEK,session,(uintptr_t)buffer,16,0,0,0);
        if (result != 16) return result;
        memcpy(message,buffer,sizeof(message));
        if (state->stale_window_bytes && message[0] >= WM_REDRAW && message[0] <= WM_MOVED && message[3] > 0)
            policy = EAGAIN;
        else policy = aes_lifecycle_deliver(message,16,global,polling);
        if (policy == DELIVERY_DEFERRED) return EAGAIN; /* Deferred; do not consume the head. */
        if (policy != E_OK && policy != EAGAIN) return policy;
        result = cuis_call6(CUIS_STREAM_READ,session,(uintptr_t)consumed,16,
                            CUIS_STREAM_READ_ORIGIN,(uintptr_t)&own_receipt,0);
    } else result = cuis_call6(CUIS_STREAM_READ,session,(uintptr_t)buffer,bytes,0,0,0);
    if (result > 0) {
        state->stale_window_bytes = (ULONG)result >= state->stale_window_bytes ? 0 : state->stale_window_bytes-(ULONG)result;
        if (bytes == 16) {
            /* CH_EXIT can authorize a wait in the desktop. Use only the
             * bytes and origin from the same successful consuming read. */
            if (consumed[0] == CH_EXIT || message[0] == CH_EXIT) {
                if (consumed[0] != CH_EXIT || !own_receipt) return 0;
                memcpy(message,consumed,sizeof(message));
            } else if (policy == EAGAIN) return 0; /* Obsolete/internal packet consumed. */
            memcpy(buffer,message,sizeof(message));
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
        if ((UWORD)flags & ~NM_APTERM) return 0;
        if (cuis_call6(CUIS_PEER_QUERY,session,session,CUIS_PEER_BY_ENDPOINT,(uintptr_t)&target,0,0) != E_OK)
            return 0;
        tag = (target.tag & 255) | ((LONG)flags << 8);
        if (cuis_call6(CUIS_SESSION_TAG,session,tag,0,0,0,0) != E_OK) return 0;
        state->capabilities = flags; return 1;
    }
    if (mode == SWM_AESMSG) {
        if (!command) return 0;
        memcpy(data,command,16);
        if (data[0] != AP_TFAIL) return 0;
        token = aes_batch_call(CUIS_BATCH_QUERY,session,CUIS_BATCH_ID,0,0,0,0);
        return token > 0 && aes_batch_call(CUIS_BATCH_SETTLE,session,token,(uintptr_t)data,16,16,0) == E_OK;
    }
    if (mode != SWM_SHUTDOWN || action < SD_ABORT || action > SD_COMPLETE) return 0;
    if (action == SD_ABORT) {
        token = aes_batch_call(CUIS_BATCH_QUERY,session,CUIS_BATCH_ID,0,0,0,0);
        if (token <= 0 || cuis_call6(CUIS_ENDPOINT_BARRIER,session,CUIS_BARRIER_RELEASE,token,0,0,0) != E_OK) return 0;
        state->coordinator = FALSE; state->owner_token = 0; return 1;
    }
    token = cuis_call6(CUIS_ENDPOINT_BARRIER,session,CUIS_BARRIER_ACQUIRE,0,0,0,0);
    if (token <= 0) return 0;
    state->coordinator = TRUE; state->owner_token = token; after = -1;
    for (;;) {
        peer = cuis_call6(CUIS_PEER_NEXT,session,(QUAD)after,0,0,0,0);
        if (peer == EFILNF) break;
        if (peer < 0) goto failed;
        after = peer;
        if (peer == session) continue;
        result = cuis_call6(CUIS_PEER_QUERY,session,peer,CUIS_PEER_BY_ENDPOINT,(uintptr_t)&target,0,0);
        if (result == EFILNF) continue;
        if (result != E_OK) goto failed;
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
