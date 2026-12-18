/* GEM application lifetime through the caller's explicit private context. */
#include "libaes.h"
#include "aesopcodes.h"
#include "libaes_classic.h"
#include "native_bindings.h"
#include "gemerror.h"
#include "transport.h"
#include "application.h"
#include "fnts.h"
#include "app_context.h"
#include "menubar.h"
#include "graphics.h"
#include "desktop.h"
#include "lifecycle.h"
#include "string.h"
#include "intmath.h"
#include "process_identity.h"
#include "native_fd_abi.h"
#include "aes_message_abi.h"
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

static LONG application_basename(char name[33])
{
    static const char path[] = "V:/proc/self/status";
    static const char prefix[] = "Name:\t";
    char status[96];
    LONG fd, bytes;

    fd = aes_gemdos_call(GEMDOS_FOPEN32,(uintptr_t)path,0,0);
    if (fd >= 0) {
        const char *entry = status + sizeof(prefix) - 1;
        const char *end;

        bytes = aes_gemdos_call(GEMDOS_FREAD32,fd,sizeof(status),(uintptr_t)status);
        (void)aes_gemdos_call(GEMDOS_FCLOSE32,fd,0,0);
        if (bytes >= (LONG)sizeof(prefix) && bytes <= (LONG)sizeof(status) &&
            !memcmp(status,prefix,sizeof(prefix)-1)) {
            end = memchr(entry,'\n',bytes - (sizeof(prefix)-1));
            if (end && end - entry <= 32 && status + bytes - end >= 6 && !memcmp(end,"\nPid:\t",6)) {
                memcpy(name,entry,end-entry);
                name[end-entry] = 0;
                return end-entry;
            }
        }
    }
    return (LONG)aes_gemdos_call(0x154,0xfff9,(uintptr_t)name,33);
}

static LONG open_application(BOOL *accessory, const AES_PRG_LAUNCH *prg, ULONG mode, BOOL private)
{
    CUIS_ENDPOINT_METADATA metadata = { .fields = CUIS_META_LABEL | CUIS_META_TAG, .label_length = 8 };
    char name[33];
    const char *label, *p;

    if (private) {
        metadata.label_length = 0;
        return aes_session_open(&metadata,CUIS_SESSION_NEW | CUIS_SESSION_CONTEXT | CUIS_SESSION_EXCHANGE);
    }
    if (prg) {
        *accessory = prg->accessory != 0;
        label = prg->command;
        for (p = label; *p; p++)
            if (*p == '\\' || *p == '/' || *p == ':') label = p+1;
    } else {
        LONG result = application_basename(name);
        if (result < 0) return result;
        *accessory = __ptos_entry_type() == PTOS_ENTRY_ACCESSORY;
        label = name;
    }
    metadata.tag = *accessory ? APP_ACCESSORY : APP_APPLICATION;
    application_label(label,metadata.label);
    return aes_session_open(&metadata,mode | CUIS_SESSION_CONTEXT);
}

/* AES IDs route to client endpoints; PROCESS lookup is used only by the
 * explicit MiNT conversion selectors. Never key normal GUI routing by PID. */
static LONG client_query(LONG session, UQUAD key, ULONG selector, CUIS_PEER_STATE *state)
{
    LONG result = cuis_call6(CUIS_PEER_QUERY,session,key,selector,(uintptr_t)state,
                            selector == CUIS_PEER_BY_LABEL ? 8 : 0,0);
    if (result != E_OK) return result;
    if (state->endpoint > 0x7fffffffUL || !state->client_id || state->client_id > 32767 ||
        !(state->process_low || state->process_high) || state->label_length > sizeof(state->label)) return EINVAL;
    return E_OK;
}

static LONG client_by_id(LONG session, short id)
{
    CUIS_PEER_STATE state;
    LONG result;
    if (id <= 0) return EFILNF;
    result = client_query(session,id,CUIS_PEER_BY_ID,&state);
    return result == E_OK ? (LONG)state.endpoint : result;
}

static LONG process_identity(PROCESS_IDENTITY *identity)
{
    return (LONG)aes_gemdos_call(0x154,0xfff8,(uintptr_t)identity,sizeof(*identity));
}

static short client_from_pid(LONG session, short pid)
{
    PROCESS_IDENTITY process;
    CUIS_PEER_STATE identity;
    LONG result, after = -1;
    short selected = -1;
    memset(&process,0,sizeof(process));
    process.selector = PROCESS_IDENTITY_PID; process.pid = pid;
    if (process_identity(&process) != E_OK) return -1;
    for (;;) {
        result = client_query(session,(QUAD)after,CUIS_PEER_AFTER,&identity);
        if (result == EFILNF) return selected;
        if (result != E_OK) return -1;
        after = (LONG)identity.endpoint;
        if (identity.process_low == process.number_low && identity.process_high == process.number_high &&
            (selected < 0 || identity.client_id < (ULONG)selected)) selected = (short)identity.client_id;
    }
}

static UQUAD keyboard_gemdos(ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    (void)d;
    return aes_gemdos_call(fn,a,b,c);
}

static short appl_init(AESGLOBAL *global, const AES_PRG_LAUNCH *prg, BOOL classic_be_words, BOOL private)
{
    AES_APP_CONTEXT *context;
    CUIS_PEER_STATE identity;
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
        context->keyboard.fd = -1;
        context->prg_message_redraw = prg != NULL;
        context->classic_be_words = classic_be_words;
        if (prg) aes_shell_init_prg(context,prg);
        else if (!private) aes_shell_init(context);
        handle = open_application(&context->lifecycle.accessory,prg,
                                  classic_be_words ? CUIS_SESSION_BE_WORDS : 0,private);
        context->wait_fd = handle < 0 ? handle : cuis_call6(CUIS_ENDPOINT_FD,handle,CUIS_FD_ACQUIRE,0,0,0,0);
        context->message_fd = context->wait_fd < 0 ? context->wait_fd :
            cuis_call6(CUIS_ENDPOINT_FD,handle,CUIS_FD_MESSAGE,(uintptr_t)&context->message_binding,0,0,0);
        if (context->message_fd < 0 || !context->message_binding || client_query(handle,handle,CUIS_PEER_BY_ENDPOINT,&identity) != E_OK ||
            identity.process_low != process.number_low || identity.process_high != process.number_high) {
            if (handle >= 0) {
                (void)cuis_call6(CUIS_ENDPOINT_FD,handle,CUIS_FD_RELEASE,0,0,0,0);
                (void)aes_session_close(handle);
            }
            (void)aes_memory_call(0x49,(uintptr_t)context);
            return -1;
        }
        context->session = handle;
        (void)kbd_input_open(&context->keyboard,keyboard_gemdos,handle);
        global->ap_3resv = context;
    } else if (client_query(context->session,context->session,CUIS_PEER_BY_ENDPOINT,&identity) != E_OK ||
               identity.process_low != process.number_low || identity.process_high != process.number_high)
        return -1;
    global->ap_version = 0x0400; /* AES global-array ABI, not a claim of complete AES coverage. */
    global->ap_count = -1; /* GEM multitasking sentinel. */
    global->ap_id = (short)identity.client_id; /* the GUI client, never the PID */
    return global->ap_id;
}

short mt_appl_init(AESGLOBAL *global)
{
    return appl_init(global,NULL,FALSE,FALSE);
}

short aes_exchange_open(AESGLOBAL *exchange)
{
    return appl_init(exchange,NULL,FALSE,TRUE);
}

QUAD aes_exchange_clock(AESGLOBAL *exchange)
{
    UQUAD milliseconds;
    LONG status = (LONG)aes_gemdos_call(GEMDOS_FCNTL32,aes_app_context(exchange)->wait_fd,
                                      (uintptr_t)&milliseconds,CUIS_FD_CLOCK64);
    return status < 0 ? status : (QUAD)milliseconds;
}

int16_t mt_appl_init_68k(AESGLOBAL *host_global, const AES_PRG_LAUNCH *launch)
{
    if (!launch || !launch->command || !launch->tail || !launch->environment)
        return -1;
    const int16_t result = appl_init(host_global,launch,TRUE,FALSE);
    if (result > 0) host_global->ap_4resv = CLASSIC_CONTEXT_TAG;
    return result;
}

void mt_fnts_enable_68k(AESGLOBAL *global)
{
    if (global && global->ap_3resv && global->ap_4resv == CLASSIC_CONTEXT_TAG)
        aes_app_context(global)->classic_fnts = TRUE;
}

void mt_fslx_enable_68k(AESGLOBAL *global)
{
    if (global && global->ap_4resv == CLASSIC_CONTEXT_TAG && aes_app_context(global))
        aes_app_context(global)->classic_fslx = TRUE;
}

int16_t mt_evnt_prepare_68k(AESGLOBAL *global)
{
    return registered(global) && !aes_event_interrupted(global) && aes_end_legacy_redraw(global);
}

int32_t mt_appl_private_fd_68k(AESGLOBAL *global, int32_t after)
{
    AES_APP_CONTEXT *app;
    int32_t next = EIHNDL, fd;
    unsigned int i;
    if (!registered(global)) return EIHNDL;
    app = aes_app_context(global);
    if (app->wait_fd >= 0 && app->wait_fd > after) next = app->wait_fd;
    fd = app->keyboard.fd;
    if (fd >= 0 && fd > after && (next < 0 || fd < next)) next = fd;
    fd = app->message_fd;
    if (fd >= 0 && fd > after && (next < 0 || fd < next)) next = fd;
    fd = app->desktop.paint_fd;
    if (fd > 0 && fd > after && (next < 0 || fd < next)) next = fd;
    for (i = 0; i < GEM_WINDOW_LIMIT; i++) {
        const struct window_backing *backing = &app->windows.entries[i].backing;
        fd = backing->fd;
        if (backing->surface && fd > after && (next < 0 || fd < next)) next = fd;
    }
    return next;
}

AES_CLASSIC_TREES *aes_classic_trees(AESGLOBAL *global)
{
    return &aes_app_context(global)->classic_trees;
}

static void reset_adapters(AESGLOBAL *global)
{
    aes_fslx_reset(global);
    aes_fnts_reset(global);
    aes_menu_reset(global); aes_windows_reset(global); aes_desktop_reset(global); aes_graphics_reset(global);
    aes_classic_trees_reset(global);
}

int16_t mt_appl_abandon_68k(AESGLOBAL *global)
{
    AES_APP_CONTEXT *app;
    unsigned int i;
    if (!global || global->ap_id <= 0 || global->ap_4resv != CLASSIC_CONTEXT_TAG) return 0;
    app = aes_app_context(global);
    if (app->selector_busy) return 0;
    app->resources.close_pending = FALSE;
    if (app->session >= 0) {
        /* These descriptors belonged to the departed PROCESS. The same
         * numbers can now refer to open files in the caller's table. */
        app->session = app->wait_fd = app->keyboard.fd = -1;
        for (i = 0; i < GEM_WINDOW_LIMIT; i++)
            app->windows.entries[i].backing.fd = -1;
        reset_adapters(global);
    }
    return mt_appl_exit(global);
}

short mt_appl_exit(AESGLOBAL *global)
{
    AES_APP_CONTEXT *context;
    if (!global || global->ap_id <= 0) return 0;
    context = aes_app_context(global);
    if (context->selector_busy) return 0;
    if (context->session >= 0) {
        LONG close = cuis_call6(CUIS_ENDPOINT_FD,context->session,CUIS_FD_RELEASE,0,0,0,0);
        if (close < 0 && close != EIHNDL) return 0;
        context->wait_fd = -1;
        if (context->keyboard.fd >= 0) {
            (void)aes_gemdos_call(GEMDOS_FCLOSE32,context->keyboard.fd,0,0);
            context->keyboard.fd = -1;
        }
        if (aes_session_close(context->session) != E_OK) return 0;
        context->session = -1;
        reset_adapters(global);
    }
    /* Deferred resource cleanup also keeps the context alive for retry. */
    if (!aes_resources_reset(global)) return 0;
    if (context->legacy_messages) {
        if ((LONG)aes_memory_call(0x49,(uintptr_t)context->legacy_messages) != E_OK) return 0;
        context->legacy_messages = NULL;
    }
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
    LONG session = aes_application_session(global);

    if (session < 0 || interval > 0xffffffffUL || aes_event_interrupted(global)) return 0;
    if (!aes_menu_registered(global) && !aes_frames_registered(global) &&
        !aes_controls_listening(global) && !aes_frames_wait_display(global) && !aes_lifecycle_listening(global)) {
        CUIS_POLL_REQUEST request = {0};
        CUIS_POLL_RESULT record;
        /* A sibling may retire the session and free the context during
         * Syield. Revalidate the original session without using the context. */
        if (!interval)
            return aes_process_call(0xff) == E_OK && aes_session_query(session) == E_OK;
        request.events = CUIS_READY_TIMER;
        request.milliseconds = interval;
        return aes_poll_wait(aes_app_context(global)->wait_fd,session,&request,&record) == CUIS_READY_TIMER;
    }
    return mt_evnt_multi_16(MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,NULL,interval,
                         NULL,NULL,NULL,NULL,NULL,NULL,global) == MU_TIMER;
}


short mt_appl_getinfo(short type, short *a, short *b, short *c, short *d, AESGLOBAL *global)
{
    /* Advertise only implemented extensions, using the standard AES query. */
    if (a) *a = 0;
    if (b) *b = 0;
    if (c) *c = 0;
    if (d) *d = 0;
    if (type == AES_WDIALOG && registered(global)) {
        const AES_APP_CONTEXT *app = aes_app_context(global);
        BOOL native = global->ap_4resv != CLASSIC_CONTEXT_TAG;
        short extensions = ((native || app->classic_fnts) ? 4 : 0) |
                           ((native || app->classic_fslx) ? 8 : 0);
        if (a) *a = extensions;
        return extensions != 0;
    }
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
    uintptr_t selector = aes_appl_find_selector(name);
    short argument = (short)(uintptr_t)name;
    LONG session = aes_application_session(global);
    CUIS_PEER_STATE identity;
    PROCESS_IDENTITY process;
    char label[8];
    if (session < 0) return -1;
    if (selector == AES_FIND_SELF) return global->ap_id;
    if (selector == AES_FIND_PID_TO_ID) return client_from_pid(session,argument);
    if (selector == AES_FIND_ID_TO_PID) {
        if (argument <= 0 || client_query(session,argument,CUIS_PEER_BY_ID,&identity) != E_OK) return -1;
        memset(&process,0,sizeof(process)); process.selector = PROCESS_IDENTITY_NUMBER;
        process.number_low = identity.process_low; process.number_high = identity.process_high;
        if (process_identity(&process) != E_OK || process.pid <= 0 || process.pid > 32767) return -1;
        return (short)process.pid;
    }
    application_label(name, label);
    return client_query(session,(uintptr_t)label,CUIS_PEER_BY_LABEL,&identity) == E_OK ?
        (short)identity.client_id : -1;
}


int32_t mt_appl_peer_endpoint(int16_t id, AESGLOBAL *global)
{
    LONG session = aes_application_session(global);
    return session < 0 ? session : client_by_id(session,id);
}

short mt_appl_search(short mode, char *name, short *type, short *id, AESGLOBAL *global)
{
    LONG session = aes_application_session(global), after, result;
    CUIS_PEER_STATE state;
    if (session < 0 || !name || mode < APP_FIRST || mode > APP_DESK) return 0;
    if (mode == APP_FIRST) aes_app_context(global)->search_after = -1;
    after = aes_app_context(global)->search_after;
    for (;;) {
        result = mode == APP_DESK ? client_query(session,0,CUIS_PEER_BACKGROUND,&state) :
                                   client_query(session,(QUAD)after,CUIS_PEER_AFTER,&state);
        if (result != E_OK) return 0;
        after = (LONG)state.endpoint;
        if (state.label_length == 8 &&
            ((state.tag & 255) == APP_APPLICATION || (state.tag & 255) == APP_ACCESSORY)) {
            memcpy(name,state.label,8); name[8] = 0;
            if (type) *type = (short)(state.tag & 255) | (state.state & CUIS_PEER_BACKGROUND_FRONT ? APP_SHELL : 0);
            if (id) *id = (short)state.client_id;
            if (mode != APP_DESK) aes_app_context(global)->search_after = after;
            return 1;
        }
        if (mode == APP_DESK) return 0;
        aes_app_context(global)->search_after = after;
    }
}

short mt_appl_control(short id, short mode, void *output, AESGLOBAL *global)
{
    LONG session = aes_application_session(global);
    CUIS_PEER_STATE state;
    if (session < 0 || (mode != APC_TOP && mode != APC_INFO) || (mode == APC_INFO && !output)) return 0;
    if (id == -1 && mode == APC_INFO) {
        if (client_query(session,0,CUIS_PEER_ACTIVE,&state) != E_OK) return 0;
    } else if (id <= 0 || client_query(session,id,CUIS_PEER_BY_ID,&state) != E_OK) return 0;
    if (mode == APC_TOP) return cuis_call6(CUIS_PEER_RAISE,session,state.endpoint,0,0,0,0) == E_OK;
    *(short *)output = (state.state & CUIS_PEER_HAS_SURFACE ? APCI_HASMBAR : 0) |
                      (state.state & CUIS_PEER_HAS_BACKGROUND ? APCI_HASDESK : 0);
    return 1;
}


short mt_menu_register(short id, const char *text, AESGLOBAL *global)
{
    ULONG length;
    LONG result, session = aes_application_session(global);

    if (session < 0 || !text) return -1;
    if (id == REG_NEWNAME) {
        CUIS_ENDPOINT_METADATA metadata = { .fields = CUIS_META_LABEL, .label_length = 8 };

        application_label(text,metadata.label);
        return cuis_call6(CUIS_ENDPOINT_PUBLISH,session,(uintptr_t)&metadata,0,0,0,0) == E_OK ? 0 : -1;
    }
    /* An application may register several entries, but may never publish a
     * menu item as another application's identity. Native AES also records
     * the calling process as the recipient. Six is the classic Desk limit. */
    if (id != global->ap_id) return -1;
    for (length = 0; length < CUIS_ENTRY_BYTES && text[length]; length++) ;
    if (!length || length == CUIS_ENTRY_BYTES) return -1;
    result = cuis_call6(CUIS_ENTRY_PUBLISH,session,6,0,(uintptr_t)text,length+1,0);
    return result < 0 ? -1 : (short)result;
}


LONG aes_message_socket(LONG session)
{
    if (session < 0) return session;
    return cuis_call6(CUIS_ENDPOINT_FD,session,CUIS_FD_MESSAGE,0,0,0,0);
}

LONG aes_message_receiver(LONG session)
{
    if (session < 0) return session;
    return cuis_call6(CUIS_ENDPOINT_FD,session,CUIS_FD_RECEIVER,0,0,0,0);
}


int32_t mt_appl_write(int16_t id, uint32_t name, const uint8_t *data, size_t size, AESGLOBAL *global)
{
    UBYTE header[PTOS_AES_HEADER_SIZE];
    LONG session = aes_application_session(global), peer, fd;

    if (size > PTOS_AES_PACKET_MAX - PTOS_AES_HEADER_SIZE) return EMSGSIZE;
    if (size && !data) return EINVAL;
    if (session < 0) return session;
    peer = client_by_id(session,id);
    if (peer < 0) return peer;
    fd = aes_message_socket(session);
    if (fd < 0) return fd;
    ptos_aes_message_header(header,name);
    return aes_socket_send(fd,peer,header,data,size,PTOS_MSG_DONTWAIT);
}

static LONG send_classic(LONG fd, LONG endpoint, const UBYTE *data, size_t size, BOOL block)
{
    UBYTE header[PTOS_AES_HEADER_SIZE];

    if (!size) return E_OK;
    ptos_aes_message_header(header,AES_LEGACY_BYTES);
    header[1] = PTOS_AES_FRAME_LEGACY;
    return aes_socket_send(fd,endpoint,header,data,size,block ? 0 : PTOS_MSG_DONTWAIT);
}

LONG aes_post_words(LONG session, LONG endpoint, const WORD message[8], BOOL block)
{
    UBYTE frame[PTOS_AES_HEADER_SIZE + PTOS_AES_WORD_MESSAGE_SIZE];
    CUIS_PEER_STATE peer;
    LONG result = client_query(session,endpoint,CUIS_PEER_BY_ENDPOINT,&peer);
    if (result != E_OK) return result == EFILNF ? EACCDN : result;
    result = aes_message_socket(session);
    if (result < 0) return result;
    ptos_aes_words_frame(frame,message);
    result = aes_socket_send(result,endpoint,frame,frame+PTOS_AES_HEADER_SIZE,PTOS_AES_WORD_MESSAGE_SIZE,
                          block ? 0 : PTOS_MSG_DONTWAIT);
    if (result == ECONNREFUSED) return EACCDN;
    return result < 0 ? result : (LONG)PTOS_AES_WORD_MESSAGE_SIZE;
}

static LONG broadcast_message(uint32_t name, const UBYTE *data, size_t size, BOOL classic, AESGLOBAL *global)
{
    UBYTE header[PTOS_AES_HEADER_SIZE];
    CUIS_PEER_STATE peer;
    LONG session = aes_application_session(global), fd, after = -1, result, failed = E_OK, delivered = 0;
    ULONG last;

    if (size > PTOS_AES_PACKET_MAX - PTOS_AES_HEADER_SIZE) return EMSGSIZE;
    if (size && !data) return EINVAL;
    if (session < 0) return session;
    fd = aes_message_socket(session);
    if (fd < 0) return fd;
    result = client_query(session,0,CUIS_PEER_LATEST,&peer);
    if (result < 0) return result;
    last = peer.endpoint;
    ptos_aes_message_header(header,name);
    while ((result = client_query(session,(QUAD)after,CUIS_PEER_AFTER,&peer)) == E_OK && peer.endpoint <= last) {
        after = (LONG)peer.endpoint;
        if (after == session || !(peer.tag & (APP_APPLICATION | APP_ACCESSORY)) ||
            (classic && (peer.tag & APP_SYSTEM))) continue;
        result = classic ? send_classic(fd,peer.endpoint,data,size,FALSE) :
            aes_socket_send(fd,after,header,data,size,PTOS_MSG_DONTWAIT);
        if (result == E_OK) delivered++;
        else if (result != ECONNREFUSED && !failed) failed = result;
    }
    if (result < 0 && result != EFILNF && !failed) failed = result;
    return failed ? failed : delivered;
}

int32_t mt_appl_broadcast(uint32_t name, const uint8_t *data, size_t size, AESGLOBAL *global)
{
    return broadcast_message(name,data,size,FALSE,global);
}

short mt_appl_broadcast_16(const void *message, AESGLOBAL *global)
{
    return message && broadcast_message(0,message,16,TRUE,global) >= 0;
}

static LONG peek_message(const AES_APP_CONTEXT *app, struct AES_MESSAGE_INFO *message, PTOS_SOCKET_RECORD *record,
                         UQUAD expected, UBYTE *kind, BOOL *window_message)
{
    UBYTE header[PTOS_AES_HEADER_SIZE], prefix[8];
    LONG result;

    *record = (PTOS_SOCKET_RECORD){ .serial_low = (ULONG)expected, .serial_high = expected >> 32,
                                   .binding_low = (ULONG)app->message_binding,
                                   .binding_high = app->message_binding >> 32 };
    result = aes_socket_receive(app->message_fd,record,header,prefix,window_message ? sizeof(prefix) : 0,
                                PTOS_MSG_PEEK | PTOS_MSG_FULLLEN);
    if (result < 0) return result;
    if (!(record->result_flags & PTOS_MSG_EOR)) return EACCDN;
    if ((size_t)result < sizeof(header)) return EINVAL;
    message->name = ((ULONG)header[4] << 24) | ((ULONG)header[5] << 16) | ((ULONG)header[6] << 8) | header[7];
    message->sender = record->sender;
    message->size = result - sizeof(header);
    if (kind) *kind = header[1];
    if (window_message)
        *window_message = header[1] == PTOS_AES_FRAME_WORDS && message->size == 16 &&
            message->name >= WM_REDRAW && message->name <= WM_MOVED &&
            (WORD)(((UWORD)prefix[6] << 8) | prefix[7]) > 0;
    return E_OK;
}

static LONG receive_message(LONG fd, PTOS_SOCKET_RECORD *record, UBYTE *data, size_t size)
{
    UBYTE header[PTOS_AES_HEADER_SIZE];
    LONG result = aes_socket_receive(fd,record,header,data,size,0);
    return result < 0 ? result : (size_t)result >= sizeof(header) ? result - (LONG)sizeof(header) : EACCDN;
}

static LONG peek_visible_message(struct AES_MESSAGE_INFO *message,
                                 PTOS_SOCKET_RECORD *record, UQUAD expected, AESGLOBAL *global)
{
    const AES_APP_CONTEXT *app = aes_app_context(global);
    unsigned i;

    for (i = 0; i < 16; i++) {
        BOOL window_message;
        LONG result = peek_message(app,message,record,expected,NULL,&window_message);
        if (result < 0) return result;
        if (aes_lifecycle_record_visible(global,record,message->name,window_message)) return E_OK;
        result = receive_message(app->message_fd,record,NULL,0); /* Discard by exact serial. */
        if (result < 0) return result;
        if (expected) return EAGAIN;
    }
    return EAGAIN;
}

LONG aes_message_peek(struct AES_MESSAGE_INFO *message, AESGLOBAL *global)
{
    PTOS_SOCKET_RECORD record;
    LONG result = peek_visible_message(message,&record,0,global);
    if (result == E_OK) {
        aes_app_context(global)->announced_message = ((UQUAD)record.serial_high << 32) | record.serial_low;
        if (record.provenance == PTOS_RECORD_BATCH_REFUSAL && message->name == SHUT_COMPLETED)
            message->name = AP_TFAIL;
    }
    return result;
}

int32_t mt_appl_read(uint8_t *data, size_t capacity, AESGLOBAL *global)
{
    PTOS_SOCKET_RECORD record;
    struct AES_MESSAGE_INFO info;
    AES_APP_CONTEXT *app;
    LONG fd = aes_message_receiver(aes_application_session(global)), result;
    BOOL rewrite;

    if (fd < 0) return fd;
    app = aes_app_context(global);
    if (app->legacy_bytes) return EACCDN;
    result = peek_visible_message(&info,&record,app->announced_message,global);
    if (result == EAGAIN) app->announced_message = 0;
    if (result < 0) return result;
    if (info.size > capacity) return EMSGSIZE;
    if (info.size && !data) return EINVAL;
    rewrite = record.provenance == PTOS_RECORD_BATCH_REFUSAL && info.name == SHUT_COMPLETED;
    if ((rewrite || record.provenance == PTOS_RECORD_BATCH_REQUEST) &&
        (LONG)aes_gemdos_call(0x17d,(uintptr_t)data,info.size,0) != E_OK) return EIMBA;
    result = aes_lifecycle_record_prepare(global,&record,info.name,FALSE,TRUE);
    if (result < 0) return result;
    if (!result) {
        result = receive_message(fd,&record,NULL,0);
        if (result == EAGAIN || result >= 0) app->announced_message = 0;
        return result < 0 ? result : EAGAIN;
    }
    result = receive_message(fd,&record,data,info.size);
    if (result == EAGAIN || result >= 0) app->announced_message = 0;
    if (result < 0) return result;
    if (rewrite) {
        memset(data,0,info.size);
        data[1] = AP_TFAIL;
        data[3] = 1;
        info.name = AP_TFAIL;
    }
    aes_lifecycle_record_finish(global,&record,info.name);
    return result;
}

LONG aes_message_discard(AESGLOBAL *global)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    UQUAD serial = app->announced_message;
    PTOS_SOCKET_RECORD record = {
        .serial_low = (ULONG)serial, .serial_high = serial >> 32,
        .binding_low = (ULONG)app->message_binding, .binding_high = app->message_binding >> 32
    };
    LONG result;

    if (!serial) return EAGAIN;
    result = receive_message(app->message_fd,&record,NULL,0);
    if (result == EAGAIN || result >= 0) app->announced_message = 0;
    return result;
}
short mt_appl_write_16(short id, short length, void *buffer, AESGLOBAL *global)
{
    CUIS_PEER_STATE peer;
    LONG session = aes_application_session(global), fd;

    if (session < 0 || id <= 0 || length < 0 || (length && !buffer) ||
        client_query(session,id,CUIS_PEER_BY_ID,&peer) != E_OK) return 0;
    fd = aes_message_socket(session);
    return fd >= 0 && send_classic(fd,peer.endpoint,buffer,length,TRUE) == E_OK;
}

/* A staged read may include one whole record beyond the WORD-sized request.
 * Offsets fit in a WORD within the byte buffer. Protected headers occupy
 * disjoint 16-byte ranges and are staged only below the read target. */
#define AES_LEGACY_CAPACITY (2U * (INT16_MAX + 1U))
#define AES_LEGACY_CONTROL_LIMIT (INT16_MAX / PTOS_AES_WORD_MESSAGE_SIZE + 1U)

static void discard_classic(AES_APP_CONTEXT *app, const UWORD *controls, ULONG length)
{
    app->legacy_offset += length;
    while (app->legacy_controls && controls[app->legacy_control_first] < app->legacy_offset) {
        app->legacy_control_first = (app->legacy_control_first + 1) % AES_LEGACY_CONTROL_LIMIT;
        app->legacy_controls--;
    }
    app->legacy_stale_bytes -= min(app->legacy_stale_bytes,length);
    app->legacy_bytes -= length;
    if (!app->legacy_bytes) app->legacy_offset = 0;
}

static UBYTE *classic_tail(AES_APP_CONTEXT *app, UWORD *controls, ULONG size)
{
    ULONG i;

    if (app->legacy_offset + app->legacy_bytes + size > AES_LEGACY_CAPACITY) {
        memmove(app->legacy_messages,app->legacy_messages + app->legacy_offset,app->legacy_bytes);
        for (i = 0; i < app->legacy_controls; i++) {
            ULONG index = (app->legacy_control_first + i) % AES_LEGACY_CONTROL_LIMIT;
            controls[index] -= app->legacy_offset;
        }
        app->legacy_offset = 0;
    }
    return app->legacy_messages + app->legacy_offset + app->legacy_bytes;
}

/* Materialize only enough complete records to satisfy the classic stream
 * read. An incomplete read retains its bytes for the next classic call. */
static LONG read_classic(void *data, LONG length, AESGLOBAL *global, BOOL polling, BOOL payload)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    PTOS_SOCKET_RECORD record;
    struct AES_MESSAGE_INFO info;
    UBYTE kind, *tail;
    UWORD *controls;
    LONG result;
    unsigned i;

    for (i = 0; i <= 16; i++) {
        WORD classic[8];

        if (app->legacy_bytes >= (ULONG)length) {
            const UBYTE *head = app->legacy_messages + app->legacy_offset;
            if ((LONG)aes_gemdos_call(0x17d,(uintptr_t)data,length,0) != E_OK) return EIMBA;
            controls = (UWORD *)(app->legacy_messages + AES_LEGACY_CAPACITY);
            if (!payload && length == PTOS_AES_WORD_MESSAGE_SIZE) {
                BOOL stale_window, untrusted_control;

                aes_message_copy(classic,head,app->classic_be_words);
                stale_window = app->legacy_stale_bytes && classic[0] >= WM_REDRAW &&
                    classic[0] <= WM_MOVED && classic[3] > 0;
                untrusted_control = aes_lifecycle_control((UWORD)classic[0]) &&
                    (!app->legacy_controls || controls[app->legacy_control_first] != app->legacy_offset);
                if (stale_window || untrusted_control) {
                    discard_classic(app,controls,length);
                    continue;
                }
            }
            memcpy(data,head,length);
            discard_classic(app,controls,length);
            return length;
        }
        if (i == 16) break;
        result = peek_message(app,&info,&record,0,&kind,NULL);
        if (result < 0) return result;
        if ((LONG)aes_gemdos_call(0x17d,(uintptr_t)data,length,0) != E_OK) return EIMBA;
        result = aes_lifecycle_record_prepare(global,&record,info.name,FALSE,polling);
        if (result < 0) return result;
        if (!result || (kind == PTOS_AES_FRAME_NATIVE && (info.name > UINT16_MAX || info.size != 12))) {
            result = receive_message(app->message_fd,&record,NULL,0);
            if (result < 0) return result;
            continue;
        }
        if (!app->legacy_messages) {
            UQUAD address = aes_memory_call(0x48,AES_LEGACY_CAPACITY + AES_LEGACY_CONTROL_LIMIT * sizeof(*controls));
            if ((QUAD)address <= 0) return ENSMEM;
            app->legacy_messages = (UBYTE *)(uintptr_t)address;
        }
        controls = (UWORD *)(app->legacy_messages + AES_LEGACY_CAPACITY);
        tail = classic_tail(app,controls,kind == PTOS_AES_FRAME_NATIVE ? sizeof(classic) : info.size);
        result = receive_message(app->message_fd,&record,tail,info.size);
        if (result < 0) return result;
        if (kind == PTOS_AES_FRAME_NATIVE) {
            unsigned word;
            if (result != 12) continue;
            classic[0] = info.name;
            classic[1] = info.sender;
            for (word = 0; word < 6; word++)
                classic[word+2] = ((UWORD)tail[2*word] << 8) | tail[2*word+1];
            aes_message_copy(tail,classic,app->classic_be_words);
            result = sizeof(classic);
        } else if (kind == PTOS_AES_FRAME_WORDS) {
            unsigned word;
            if (result != 16) continue;
            for (word = 0; word < 8; word++)
                classic[word] = ((UWORD)tail[2*word] << 8) | tail[2*word+1];
            if (record.provenance == PTOS_RECORD_BATCH_REFUSAL && classic[0] == SHUT_COMPLETED) {
                memset(classic,0,sizeof(classic));
                classic[0] = AP_TFAIL;
                classic[1] = 1;
                info.name = AP_TFAIL;
            }
            aes_message_copy(tail,classic,app->classic_be_words);
        }
        if (result == PTOS_AES_WORD_MESSAGE_SIZE && record.provenance != PTOS_RECORD_APPLICATION) {
            ULONG index = (app->legacy_control_first + app->legacy_controls) % AES_LEGACY_CONTROL_LIMIT;
            controls[index] = app->legacy_offset + app->legacy_bytes;
            app->legacy_controls++;
        }
        aes_lifecycle_record_finish(global,&record,info.name);
        app->legacy_bytes += result;
        /* Records are staged in serial order. Those queued at window reset
         * occupy a prefix even when classic headers span several records. */
        if ((((UQUAD)record.serial_high << 32) | record.serial_low) <= app->lifecycle.stale_window_serial)
            app->legacy_stale_bytes = app->legacy_bytes;
    }
    return EAGAIN;
}

LONG aes_read_event_message(WORD message[8], AESGLOBAL *global, BOOL polling)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    WORD packet[8];
    LONG result;
    if (!app->prg_message_redraw) {
        result = read_classic(message,16,global,polling,FALSE);
#if CONF_WITH_AES_OPAQUE_MOVES
        if (result == 16) aes_note_window_redraw(message,global);
#endif
        return result;
    }
    result = read_classic(packet,sizeof(packet),global,polling,FALSE);
    if (result == sizeof(packet)) {
        aes_message_copy(packet,packet,app->classic_be_words);
        app->redraw_payload_native = -1;
        if (!aes_begin_message_redraw(packet,global)) return 0;
        memcpy(message,packet,sizeof(packet));
        app->redraw_payload_bytes = 0;
        if (packet[0] == WM_REDRAW && packet[2] > 0) {
            app->redraw_payload_bytes = packet[2];
            memcpy(app->redraw_payload_header,packet,sizeof(packet));
        }
    }
    if (result == EAGAIN && !aes_lifecycle_wait_display(global) &&
        aes_retry_message_redraw(message,global,TRUE)) {
        app->redraw_payload_bytes = 0;
        return 16;
    }
    return result;
}

static short read_application(short id, short length, void *buffer, AESGLOBAL *global, BOOL event)
{
    AES_APP_CONTEXT *app;
    BOOL payload, restore_redraw = FALSE;
    LONG result;

    if (!registered(global) || aes_event_interrupted(global) || (id != APR_NOWAIT && id != global->ap_id) ||
        length < 0 || (length && !buffer)) return 0;
    if (!length) return 1;
    app = aes_app_context(global);
    if (aes_message_receiver(app->session) < 0) return 0;
    payload = !event && app->redraw_payload_bytes > 0;
    if (payload && length <= app->redraw_payload_bytes) {
        /* Payload is opaque even when its size equals a GEM header. Try it
         * before running event services or releasing the selected surface. */
        result = read_classic(buffer,length,global,TRUE,TRUE);
        if (result == length) {
            app->redraw_payload_bytes = max(0,app->redraw_payload_bytes-length);
            return 1;
        }
        if (result != EAGAIN || id == APR_NOWAIT) return 0;
        restore_redraw = app->redraw_payload_native >= 0 && app->windows.legacy_redraw &&
                         app->windows.redraw_owner_tid == aes_redraw_tid();
    }
    if (id != APR_NOWAIT && !aes_end_legacy_redraw(global)) return 0;
    for (;;) {
        if (aes_lifecycle_messages(global) < 0) return 0;
        if (aes_child_messages(aes_app_context(global)->session) < 0) return 0;
        if ((id == APR_NOWAIT ? aes_menu_flush(global) : aes_menu_dispatch(global)) < 0) return 0;
        if (!aes_lifecycle_wait_display(global) && (id == APR_NOWAIT ? aes_window_messages_poll(aes_app_context(global)->session,global) :
             aes_window_messages(aes_app_context(global)->session,global)) < 0) return 0;
        if (aes_event_interrupted(global)) return 0;
        result = event ? aes_read_event_message(buffer,global,FALSE) :
                         read_classic(buffer,length,global,id == APR_NOWAIT,payload);
        if (result == length) {
#if CONF_WITH_AES_OPAQUE_MOVES
            if (!event && !payload && length == 16) {
                WORD message[8];
                aes_message_copy(message,buffer,app->classic_be_words);
                aes_note_window_redraw(message,global);
            }
#endif
            if (payload) {
                app->redraw_payload_bytes = max(0,app->redraw_payload_bytes-length);
                if (restore_redraw) aes_resume_message_redraw(global);
            }
            return 1;
        }
        if (!result) continue;
        if (result == EAGAIN && !event && !payload && length == 16 &&
            !aes_lifecycle_wait_display(global) && aes_retry_message_redraw(buffer,global,FALSE)) {
            aes_message_copy(buffer,buffer,app->classic_be_words);
            return 1;
        }
        if (result != EAGAIN || id == APR_NOWAIT) return 0;
        if (aes_event_interrupted(global)) return 0;
        /* Filtering may exhaust the per-pass budget with complete messages
         * still buffered locally. The socket cannot wake us for those bytes. */
        if (app->legacy_bytes >= (ULONG)length && !aes_lifecycle_wait_display(global)) continue;
        {
            ULONG mask = (aes_lifecycle_wait_display(global) ? CUIS_READY_DISPLAY : CUIS_READY_MESSAGE | CUIS_READY_CHILD) |
                (aes_frames_suspended(global) ? 0 : aes_frames_wait_display(global) ? CUIS_READY_DISPLAY : CUIS_READY_NOTICE) |
                (aes_menu_listening(global) ? CUIS_READY_SURFACE : 0) |
                (aes_controls_listening(global) ? CUIS_READY_CONTROL : 0) |
                (aes_controls_repeating(global) ? CUIS_READY_SERVICE : 0) |
                (aes_lifecycle_listening(global) && !aes_lifecycle_wait_display(global) && !aes_frames_wait_display(global) ? CUIS_READY_BATCH : 0);
            CUIS_POLL_REQUEST request = {0};
            CUIS_POLL_RESULT record;
            const AES_APP_CONTEXT *context = aes_app_context(global);
            if (event && aes_message_redraw_pending(global) && !aes_lifecycle_wait_display(global)) {
                mask |= CUIS_READY_DISPLAY;
                request.flags |= CUIS_POLL_REDRAW_DISPLAY;
            }
            request.events = mask; request.minimum = length;
            if (aes_poll_wait(context->wait_fd,context->session,&request,&record) <= 0) return 0;
        }
    }
}

short mt_appl_read_16(short id, short length, void *buffer, AESGLOBAL *global)
{
    return read_application(id,length,buffer,global,FALSE);
}

short mt_evnt_mesag_16(short message[8], AESGLOBAL *global)
{
    return global ? read_application(global->ap_id,16,message,global,TRUE) : 0;
}
