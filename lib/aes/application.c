/* GEM application lifetime through the caller's explicit private context. */
#include "libaes.h"
#include "native_bindings.h"
#include "gemerror.h"
#include "transport.h"
#include "application.h"
#include "app_context.h"
#include "menubar.h"
#include "graphics.h"
#include "desktop.h"
#include "lifecycle.h"
#include "string.h"
#include "process_identity.h"
#include "../entry_role.h"

static void clear_global(AESGLOBAL *global)
{
    global->ap_version = 0;
    global->ap_count = 0;
    global->ap_id = -1;
    global->ap_ptree = NULL;
    global->ap_rscmem = NULL;
    global->ap_rsclen = 0;
    global->ap_planes = 0;
    global->ap_3resv = NULL;
    global->ap_4resv = 0;
}

static BOOL registered(AESGLOBAL *global)
{
    return aes_application_session(global) >= 0;
}

LONG aes_application_session(AESGLOBAL *global)
{
    LONG session, result;
    if (!global || global->ap_id <= 0) return EACCDN;
    session = aes_app_context(global)->session;
    result = aes_session_query(session);
    return result == E_OK ? session : result;
}

static void application_label(const char *name, char label[8])
{
    WORD i;
    for (i = 0; i < 8; i++) label[i] = ' ';
    for (i = 0; i < 8 && name[i] && name[i] != '.'; i++)
        label[i] = name[i] >= 'a' && name[i] <= 'z' ? name[i] - ('a' - 'A') : name[i];
}

static BOOL publish_label(LONG handle, BOOL *accessory)
{
    char name[33], label[8];
    ULONG tag = __ptos_entry_type() == PTOS_ENTRY_ACCESSORY ?
                APP_ACCESSORY : APP_APPLICATION;
    LONG result = (LONG)aes_gemdos_call(0x154, 0xfff9, (uintptr_t)name, sizeof(name));
    if (result < 0) return FALSE;
    application_label(name, label);
    if (cuis_call6(CUIS_SESSION_LABEL,handle,(uintptr_t)label,sizeof(label),0,0,0) != E_OK) return FALSE;
    if (cuis_call6(CUIS_SESSION_TAG,handle,tag,0,0,0,0) != E_OK) return FALSE;
    *accessory = tag == APP_ACCESSORY;
    return TRUE;
}

/* AES IDs route to client endpoints; PROCESS lookup is used only by the
 * explicit MiNT conversion selectors. Never key normal GUI routing by PID. */
static LONG client_identity(LONG session, LONG peer, CUIS_PEER_IDENTITY_DATA *identity)
{
    LONG result = cuis_call6(CUIS_PEER_QUERY,session,peer,CUIS_PEER_IDENTITY,
                            (uintptr_t)identity,sizeof(*identity),0);
    if (result < 0) return result;
    if (result != sizeof(*identity) || !identity->client_id || identity->client_id > 32767 ||
        identity->reserved || !(identity->process_low || identity->process_high)) return EINVAL;
    return E_OK;
}

static LONG client_by_id(LONG session, short id)
{
    if (id<=0) return EFILNF;
    return cuis_call6(CUIS_PEER_QUERY,session,id,CUIS_PEER_HANDLE,0,0,0);
}

static LONG process_identity(PROCESS_IDENTITY *identity)
{
    return (LONG)aes_gemdos_call(0x154,0xfff8,(uintptr_t)identity,sizeof(*identity));
}

static short client_from_pid(LONG session, short pid)
{
    PROCESS_IDENTITY process;
    CUIS_PEER_IDENTITY_DATA identity;
    LONG peer, after = -1;
    short selected = -1;
    memset(&process,0,sizeof(process));
    process.selector = PROCESS_IDENTITY_PID; process.pid = pid;
    if (process_identity(&process) != E_OK) return -1;
    for (;;) {
        peer = cuis_call6(CUIS_PEER_NEXT,session,(QUAD)after,0,0,0,0);
        if (peer == EFILNF) return selected;
        if (peer < 0) return -1;
        after = peer;
        if (client_identity(session,peer,&identity) == E_OK &&
            identity.process_low == process.number_low && identity.process_high == process.number_high &&
            (selected < 0 || identity.client_id < (ULONG)selected)) selected = (short)identity.client_id;
    }
}

short mt_appl_init(AESGLOBAL *global)
{
    AES_APP_CONTEXT *context;
    CUIS_PEER_IDENTITY_DATA identity;
    PROCESS_IDENTITY process;
    UQUAD address;
    LONG handle;
    if (!global) return -1;
    context = aes_app_context(global);
    if (!context) clear_global(global);
    memset(&process,0,sizeof(process));
    if (process_identity(&process) != E_OK || process.pid <= 0 || process.pid > 32767 ||
        !(process.number_low || process.number_high)) return -1;
    if (!context) {
        address = aes_memory_call(0x48,sizeof(*context));
        if ((QUAD)address <= 0) return -1;
        context = (AES_APP_CONTEXT *)(uintptr_t)address;
        memset(context,0,sizeof(*context));
        context->search_after = -1;
        aes_shell_init(context);
        handle = aes_session_open();
        /* The new endpoint must belong to the calling PROCESS. */
        if (handle < 0 || client_identity(handle,handle,&identity) != E_OK ||
            identity.process_low != process.number_low || identity.process_high != process.number_high ||
            !publish_label(handle,&context->lifecycle.accessory)) {
            if (handle >= 0) (void)aes_session_close(handle);
            (void)aes_memory_call(0x49,(uintptr_t)context);
            return -1;
        }
#if CONF_WITH_CUIS_POLL
        context->wait_fd = cuis_call6(CUIS_ENDPOINT_FD,handle,CUIS_FD_ACQUIRE,0,0,0,0);
        if (context->wait_fd < 0) {
            (void)aes_session_close(handle);
            (void)aes_memory_call(0x49,(uintptr_t)context);
            return -1;
        }
#endif
        context->session = handle;
        global->ap_3resv = context;
    } else if (client_identity(context->session,context->session,&identity) != E_OK ||
               identity.process_low != process.number_low || identity.process_high != process.number_high)
        return -1;
    global->ap_version = 0x0400; /* AES global-array ABI, not a claim of complete AES coverage. */
    global->ap_count = -1; /* GEM multitasking sentinel. */
    global->ap_id = (short)identity.client_id; /* the GUI client, never the PID */
    return global->ap_id;
}


short mt_appl_exit(AESGLOBAL *global)
{
    AES_APP_CONTEXT *context;
    if (!global || global->ap_id <= 0) return 0;
    context = aes_app_context(global);
    if (context->session >= 0) {
#if CONF_WITH_CUIS_POLL
        LONG close = cuis_call6(CUIS_ENDPOINT_FD,context->session,CUIS_FD_RELEASE,0,0,0,0);
        if (close < 0 && close != EIHNDL) return 0;
#endif
        if (aes_session_close(context->session) != E_OK) return 0;
        context->session = -1;
        aes_menu_reset(global); aes_shell_reset(global); aes_windows_reset(global); aes_desktop_reset(global); aes_graphics_reset(global);
    }
    /* Deferred resource cleanup also keeps the context alive for retry. */
    if (!aes_resources_reset(global)) return 0;
    /* Retain ownership if Mfree fails, so exit can retry without closing the
     * session or resetting the adapters twice. Clear the supplied slot only. */
    if ((LONG)aes_memory_call(0x49,(uintptr_t)context) != E_OK) return 0;
    clear_global(global);
    return 1;
}


short mt_appl_yield(AESGLOBAL *global)
{
    return registered(global) && aes_process_call(0xff) == E_OK ? 1 : 0;
}


short mt_evnt_timer(unsigned long interval, AESGLOBAL *global)
{
    if (!registered(global) || interval > 0xffffffffUL) return 0;
    if (!aes_menu_registered(global) && !aes_frames_registered(global) &&
        !aes_controls_listening(global) && !aes_frames_wait_display(global) && !aes_lifecycle_listening(global)) {
#if CONF_WITH_CUIS_POLL
        CUIS_POLL_REQUEST request = {0};
        CUIS_POLL_RESULT record;
        if (!interval) return aes_process_call(0xff) == E_OK;
        request.events = CUIS_READY_TIMER;
        request.milliseconds = interval;
        return aes_poll_wait(aes_app_context(global)->wait_fd,&request,&record) == CUIS_READY_TIMER;
#else
        return cuis_call6(CUIS_SESSION_DELAY, (QUAD)aes_app_context(global)->session, interval, 0, 0, 0, 0) == E_OK ? 1 : 0;
#endif
    }
    return mt_evnt_multi(MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,NULL,interval,
                         NULL,NULL,NULL,NULL,NULL,NULL,global) == MU_TIMER;
}


short mt_appl_getinfo(short type, short *a, short *b, short *c, short *d, AESGLOBAL *global)
{
    /* Advertise only implemented extensions, using the standard AES query. */
    if (a) *a = 0;
    if (b) *b = 0;
    if (c) *c = 0;
    if (d) *d = 0;
    if (type == AES_PROCESS && registered(global)) {
        if (b) *b = 1; /* MiNT/AES ID conversion; scheduling remains cooperative. */
        if (c) *c = 1; /* Standard APP_FIRST/NEXT/DESK enumeration. */
        if (d) *d = 1; /* Standard caller-owned native rsrc_rcfix. */
        return 1;
    }
    if (type == AES_OBJECT && registered(global)) {
        if (a) *a = 1; /* Standard 3D object flags. */
        if (b) *b = 1; /* MultiTOS objc_sysvar, without extended selectors. */
        return 1;
    }
    if (type == AES_PCGEM && registered(global)) {
        if (d) *d = 1; /* Standard shel_rdef/shel_wdef. */
        return 1;
    }
    if (type == AES_MESSAGE && registered(global)) {
        if (a) *a = 0x28; /* AP_TERM and CH_EXIT; no live resolution backend. */
        return 1;
    }
    if (type == AES_INQUIRE && registered(global)) {
        if (a) *a = 1; /* APR_NOWAIT */
        if (b) *b = 1; /* SHEL_BUFSIZE and dynamic shell buffers. */
        return 1;
    }
    return 0;
}


short mt_appl_find(const char *name, AESGLOBAL *global)
{
    uintptr_t value = (uintptr_t)name;
    LONG handle, session = aes_application_session(global);
    CUIS_PEER_IDENTITY_DATA identity;
    PROCESS_IDENTITY process;
    char label[8];
    if (session < 0) return -1;
    if ((value >> 16) == 0) return global->ap_id;
    if ((value >> 16) == 0xffff) return client_from_pid(session,(short)(value & 0xffff));
    if ((value >> 16) == 0xfffe) {
        handle = client_by_id(session,(short)(value & 0xffff));
        if (handle < 0 || client_identity(session,handle,&identity) != E_OK) return -1;
        memset(&process,0,sizeof(process)); process.selector = PROCESS_IDENTITY_NUMBER;
        process.number_low = identity.process_low; process.number_high = identity.process_high;
        if (process_identity(&process) != E_OK || process.pid <= 0 || process.pid > 32767) return -1;
        return (short)process.pid;
    }
    application_label(name, label);
    handle = cuis_call6(CUIS_LABEL_FIND,(uintptr_t)label,sizeof(label),0,0,0,0);
    return handle >= 0 && client_identity(session,handle,&identity) == E_OK ?
        (short)identity.client_id : -1;
}


short mt_appl_search(short mode, char *name, short *type, short *id, AESGLOBAL *global)
{
    LONG session = aes_application_session(global), peer, after, bytes, tag, desktop, identity_result;
    CUIS_PEER_IDENTITY_DATA identity;
    char label[CUIS_LABEL_MAX];
    if (session < 0 || !name || mode < APP_FIRST || mode > APP_DESK) return 0;
    if (mode == APP_FIRST) aes_app_context(global)->search_after = -1;
    after = mode == APP_FIRST ? -1 : aes_app_context(global)->search_after;
    for (;;) {
        peer = mode == APP_DESK ? cuis_call6(CUIS_PEER_QUERY,session,0,CUIS_PEER_BACKGROUND,0,0,0) :
            cuis_call6(CUIS_PEER_NEXT,session,(QUAD)after,0,0,0,0);
        if (peer < 0) return 0;
        after = peer;
        bytes = cuis_call6(CUIS_PEER_QUERY,session,peer,CUIS_PEER_LABEL,(uintptr_t)label,sizeof(label),0);
        tag = cuis_call6(CUIS_PEER_QUERY,session,peer,CUIS_PEER_TAG,0,0,0);
        identity_result = client_identity(session,peer,&identity);
        if (bytes == 8 && ((tag & 255) == APP_APPLICATION || (tag & 255) == APP_ACCESSORY) && identity_result == E_OK) {
            desktop = cuis_call6(CUIS_PEER_QUERY,session,0,CUIS_PEER_BACKGROUND,0,0,0);
            memcpy(name,label,8); name[8] = 0;
            if (type) *type = (short)(tag & 255) | (peer == desktop ? APP_SHELL : 0);
            if (id) *id = (short)identity.client_id;
            if (mode != APP_DESK) aes_app_context(global)->search_after = after;
            return 1;
        }
        if (mode == APP_DESK) return 0;
        if (bytes < 0 && bytes != EFILNF) return 0;
        if ((tag < 0 && tag != EFILNF) || (identity_result < 0 && identity_result != EFILNF)) return 0;
        aes_app_context(global)->search_after = after;
    }
}


short mt_appl_control(short id, short mode, void *output, AESGLOBAL *global)
{
    LONG session = aes_application_session(global), peer, state;
    if (session < 0 || (mode != APC_TOP && mode != APC_INFO) || (mode == APC_INFO && !output)) return 0;
    if (id == -1 && mode == APC_INFO)
        peer = cuis_call6(CUIS_PEER_QUERY,session,0,CUIS_PEER_ACTIVE,0,0,0);
    else if (id > 0) peer = client_by_id(session,id);
    else return 0;
    if (peer < 0) return 0;
    if (mode == APC_TOP) return cuis_call6(CUIS_PEER_RAISE,session,peer,0,0,0,0) == E_OK;
    state = cuis_call6(CUIS_PEER_QUERY,session,peer,CUIS_PEER_STATE,0,0,0);
    if (state < 0) return 0;
    *(short *)output = (state & CUIS_PEER_HAS_SURFACE ? APCI_HASMBAR : 0) |
                      (state & CUIS_PEER_HAS_BACKGROUND ? APCI_HASDESK : 0);
    return 1;
}


short mt_menu_register(short id, const char *text, AESGLOBAL *global)
{
    ULONG length, slot;
    LONG result;
    char label[8];
    if (!registered(global) || !text) return -1;
    if (id == REG_NEWNAME) {
        application_label(text,label);
        return cuis_call6(CUIS_SESSION_LABEL,aes_app_context(global)->session,(uintptr_t)label,8,0,0,0) == E_OK ? 0 : -1;
    }
    /* An application may register several entries, but may never publish a
     * menu item as another application's identity. Native AES also records
     * the calling process as the recipient. Six is the classic Desk limit. */
    if (id != global->ap_id) return -1;
    for (length = 0; length < CUIS_ENTRY_BYTES && text[length]; length++) ;
    if (!length || length == CUIS_ENTRY_BYTES) return -1;
    for (slot = 0; slot < 6; slot++) {
        result = cuis_call6(CUIS_ENTRY_PUBLISH,aes_app_context(global)->session,slot,0,(uintptr_t)text,length+1,0);
        if (result >= 0) return (short)result;
        if (result != EAGAIN) return -1;
    }
    return -1;
}


short mt_appl_write(short id, short length, void *buffer, AESGLOBAL *global)
{
    LONG peer;
    if (!registered(global) || id <= 0 || length < 0 || (length && !buffer)) return 0;
    peer = client_by_id(aes_app_context(global)->session,id);
    if (peer < 0) return 0;
    return cuis_call6(CUIS_STREAM_WRITE, peer, (uintptr_t)buffer, length, 1,
                      (UQUAD)aes_app_context(global)->session+1, 0) == length ? 1 : 0;
}


short mt_appl_read(short id, short length, void *buffer, AESGLOBAL *global)
{
    if (!registered(global) || (id != APR_NOWAIT && id != global->ap_id) ||
        length < 0 || (length && !buffer)) return 0;
    if (!length) return 1;
    for (;;) {
        LONG result;
        if (aes_lifecycle_messages(global) < 0) return 0;
        if (aes_child_messages(aes_app_context(global)->session) < 0) return 0;
        if ((id == APR_NOWAIT ? aes_menu_flush(global) : aes_menu_dispatch(global)) < 0) return 0;
        if (!aes_lifecycle_wait_display(global) && (id == APR_NOWAIT ? aes_window_messages_poll(aes_app_context(global)->session,global) :
             aes_window_messages(aes_app_context(global)->session,global)) < 0) return 0;
        result = aes_lifecycle_read(buffer,length,global,id == APR_NOWAIT);
        if (result == length) return 1;
        if (!result) continue;
        if (result != EAGAIN || id == APR_NOWAIT) return 0;
        {
            ULONG mask = (aes_lifecycle_wait_display(global) ? CUIS_READY_DISPLAY : CUIS_READY_STREAM | CUIS_READY_CHILD) |
                (aes_frames_suspended(global) ? 0 : aes_frames_wait_display(global) ? CUIS_READY_DISPLAY : CUIS_READY_NOTICE) |
                (aes_menu_listening(global) ? CUIS_READY_SURFACE : 0) |
                (aes_controls_listening(global) ? CUIS_READY_CONTROL : 0) |
                (aes_controls_repeating(global) ? CUIS_READY_SERVICE : 0) |
                (aes_lifecycle_listening(global) && !aes_lifecycle_wait_display(global) && !aes_frames_wait_display(global) ? CUIS_READY_BATCH : 0);
#if CONF_WITH_CUIS_POLL
            CUIS_POLL_REQUEST request = {0};
            CUIS_POLL_RESULT record;
            request.events = mask; request.minimum = length;
            if (aes_poll_wait(aes_app_context(global)->wait_fd,&request,&record) <= 0) return 0;
#else
            if (cuis_call6(CUIS_SESSION_WAIT,aes_app_context(global)->session,length,mask,0,0,0) <= 0) return 0;
#endif
        }
    }
}

short mt_evnt_mesag(short message[8], AESGLOBAL *global)
{
    return global ? mt_appl_read(global->ap_id, 16, message, global) : 0;
}
