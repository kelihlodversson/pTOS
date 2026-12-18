#define AES_LEGACY_API
#include "native_fd_abi.h"
#include "../../lib/aes/window_settings.h"
#include "runtime_files_fixture.h"
#include "cuis_process_receipt.h"
/* Exercise the public GEM bindings against a failing/private transport. */
#include "gem.h"
#include "libaes_classic.h"
#include "process_identity.h"
#include "../../lib/aes/native_bindings.h"
#include "gemerror.h"
#include "biosdefs.h"
#include "../../lib/kbd_input.h"
#include "fpoll_abi.h"
#include "cuis_poll.h"
#include "../../lib/aes/transport.h"
#include "../../lib/aes/application.h"
#include "../../lib/aes/app_context.h"
#include "fnts.h"
#include "../../lib/aes/classic_painter.h"
#include "../../lib/aes/frames.h"
#include "../../lib/aes/graphics.h"
#include "../../lib/aes/vdi_binding.h"
#include "cdis.h"
#include "../../lib/aes/desktop.h"
#include "../../lib/aes/lifecycle.h"
#include "gemmovegeom.h"
#include "gemsizegeom.h"
#include "gemframegeom.h"
#include "gemslidegeom.h"
#include "../../lib/aes/layout.h"
#include "../../lib/entry_role.h"
#undef CHECK
#define CHECK(c) do { if (!(c)) { __builtin_printf("GEM API failure: %d\n", __LINE__); return __LINE__; } } while (0)
extern void *malloc(__SIZE_TYPE__ bytes);
extern void free(void *memory);
static BOOL region_alloc_failure, fail_memory;
static ULONG region_allocations, region_releases;
UQUAD aes_memory_call(ULONG function, UQUAD argument)
{
    if (function == 0x48) return fail_memory ? 0 : (uintptr_t)malloc(argument);
    if (function == 0x49) { free((void *)(uintptr_t)argument); return E_OK; }
    return (QUAD)EINVFN;
}
void *aes_temporary_alloc(LONG bytes, AESGLOBAL *global)
{
    void *memory = region_alloc_failure ? NULL : malloc(bytes);
    (void)global;
    if (memory) region_allocations++;
    return memory;
}
WORD aes_resource_discard(void *memory) { if (memory) region_releases++; free(memory); return 0; }
static LONG pid = 7, handle = 2147483600L, failure, yield_result, close_result, label_result;
static ULONG published_tag;
static ULONG client_id = 7;
static BOOL shared_process_peer;
static LONG last_message_peer;
static ULONG peer_queries, peer_enumerations;
#define SIBLING_HANDLE 2147483601L
static char published_label[8];
static const char *executable_name = "GemTest.Prg";
static const char *proc_status_text;
static unsigned proc_status_closes;
static uint32_t entry_type;
uint32_t __ptos_entry_type(void) { return entry_type; }
static LONG active_peer = EFILNF;
static ULONG peer_state_flags;
static BOOL live;
static BOOL retire_on_yield;
static LONG child_status, child_on_wait, child_publish_error;
static ULONG starts, closes, yields, delays;
static ULONG graphics_resets;
void aes_graphics_reset(AESGLOBAL *global) { (void)global; graphics_resets++; }
void aes_graphics_wind_new(AESGLOBAL *global) { (void)global; }
static UQUAD interval;
#define MODEL_MESSAGE_BINDING 19ULL
#define MODEL_MESSAGE_FD 43
static UBYTE pipe_data[64];
static UBYTE pipe_record[sizeof(pipe_data)], pipe_receipt_start[sizeof(pipe_data)];
static ULONG pipe_count, pipe_block;
static UQUAD pipe_head = 1;
static BOOL lifecycle_test;
static ULONG lifecycle_unread;
static LONG wait_error, state_error, read_error;
static const WORD *redraw_payload_on_wait;
static ULONG redraw_display_on_wait;
static LONG state_values[4] = { 17, 23, 2, 5 };
static ULONG wait_calls, menu_ticks, menu_dispatch_ticks, menu_wakes;
/* Keep the fixture byte count visible to the event tests, while passing
 * each record and its authenticated metadata through the socket seam. */
LONG aes_socket_send(LONG fd, LONG peer, const UBYTE header[PTOS_AES_HEADER_SIZE],
                     const UBYTE *data, size_t size, ULONG flags)
{
    size_t i;
    if (failure) return failure;
    if (fd != MODEL_MESSAGE_FD) return EIHNDL;
    pipe_block = !(flags & PTOS_MSG_DONTWAIT);
    if (shared_process_peer && peer == SIBLING_HANDLE) {
        last_message_peer = peer;
        return E_OK;
    }
    if (peer != handle) return ECONNREFUSED;
    if (size > sizeof(pipe_data) - pipe_count) return EAGAIN;
    if (header[1] == PTOS_AES_FRAME_WORDS) {
        for (i = 0; i < size; i += 2) {
            UWORD word = ((UWORD)data[i] << 8) | data[i+1];
            __builtin_memcpy(pipe_data + pipe_count + i,&word,2);
        }
    } else if (size) __builtin_memcpy(pipe_data + pipe_count,data,size);
    __builtin_memset(pipe_record + pipe_count,0,size);
    __builtin_memset(pipe_receipt_start + pipe_count,0,size);
    if (size) pipe_record[pipe_count] = size;
    pipe_count += size;
    return E_OK;
}

static ULONG fixture_record_size(ULONG offset)
{
    ULONG remaining = pipe_count - offset;

    return pipe_record[offset] ? pipe_record[offset] : remaining < 16 ? remaining : 16;
}

LONG aes_socket_receive(LONG fd, PTOS_SOCKET_RECORD *record, UBYTE header[PTOS_AES_HEADER_SIZE],
                        UBYTE *data, size_t size, ULONG flags)
{
    ULONG length = fixture_record_size(0);
    ULONG at, copy;
    WORD words[8];
    UBYTE frame[PTOS_AES_HEADER_SIZE + 16];
    BOOL trusted = length == 16 && ((lifecycle_test && lifecycle_unread >= 16) || pipe_receipt_start[0]);
    if (fd != MODEL_MESSAGE_FD || record->binding_high || record->binding_low != MODEL_MESSAGE_BINDING)
        return EIHNDL;
    pipe_block = 0;
    if (failure || read_error) return failure ? failure : read_error;
    if (!pipe_count || (record->serial_low && record->serial_low != pipe_head)) return EAGAIN;
    record->serial_low = pipe_head;
    record->tail_low = pipe_head;
    for (at = length; at < pipe_count; at += fixture_record_size(at)) record->tail_low++;
    record->result_flags = PTOS_MSG_EOR;
    record->sender = client_id;
    record->provenance = PTOS_RECORD_APPLICATION;
    ptos_aes_message_header(header,0x10000UL);
    header[1] = PTOS_AES_FRAME_LEGACY;
    if (trusted && length == 16) {
        __builtin_memcpy(words,pipe_data,16);
        ptos_aes_words_frame(frame,words);
        __builtin_memcpy(header,frame,PTOS_AES_HEADER_SIZE);
        if (pipe_receipt_start[0]) record->provenance = PTOS_RECORD_CHILD_EXIT;
        else {
            record->provenance = PTOS_RECORD_BATCH_REQUEST;
            record->tag = 900;
            record->part = 32 - lifecycle_unread;
        }
    }
    copy = size < length ? size : length;
    if (copy) __builtin_memcpy(data,trusted ? frame + PTOS_AES_HEADER_SIZE : pipe_data,copy);
    if (!(flags & PTOS_MSG_PEEK)) {
        if (lifecycle_test) lifecycle_unread = length >= lifecycle_unread ? 0 : lifecycle_unread - length;
        pipe_count -= length;
        pipe_head++;
        __builtin_memmove(pipe_data,pipe_data + length,pipe_count);
        __builtin_memmove(pipe_record,pipe_record + length,pipe_count);
        __builtin_memmove(pipe_receipt_start,pipe_receipt_start + length,pipe_count);
        __builtin_memset(pipe_record + pipe_count,0,length);
        __builtin_memset(pipe_receipt_start + pipe_count,0,length);
    }
    return PTOS_AES_HEADER_SIZE + (flags & PTOS_MSG_FULLLEN ? length : copy);
}
static BOOL menu_test;
static LONG input_ready, input_count = 2;
#define MODEL_KBD_FD 89
static KBD_STATE keyboard_records[16];
static BOOL keyboard_overflow;
static BOOL keyboard_dual_layout;
static ULONG keyboard_caps;
static UWORD keyboard_repeat_setting;
static unsigned keyboard_head, keyboard_count;
static void queue_key(unsigned scan)
{
    keyboard_head = 0;
    keyboard_count = 2;
    keyboard_records[0] = keyboard_records[1] = (KBD_STATE){0};
    kbd_set(&keyboard_records[0],scan,TRUE);
}
static UQUAD input_arguments[5];
static ULONG input_configuration, click_interval = 450;
static CUIS_POLL_REQUEST pending_wait;
static UQUAD extended_interval;
static LONG pending_events;
static BOOL lose_ready_commit;
static QUAD last_poll_timeout;
enum { REUSE_NONE, REUSE_UNREADY, REUSE_READABLE };
static int reuse_on_yield, reused_descriptor;
static BOOL reuse_before_poll, reuse_after_poll;
static ULONG reused_polls, reused_blocking_polls, reused_reads, rejected_commits;
#define MODEL_WAIT_FD 42
#define MODEL_BINDING 17ULL
static BOOL model_application_fd, model_native_mailbox;
static LONG poll_ready(ULONG minimum, ULONG events, ULONG milliseconds);

static UQUAD waited_interval, waited_mask;
static ULONG stream_only_wakes;
static LONG native_windows[64], next_native = 2147483000L;
static ULONG window_error_fn;
static LONG window_error;
static ULONG window_calls, display_nesting;
static ULONG current_tid = 1;
static ULONG model_reader_tid;
static BOOL model_reader_admission;
static LONG display_error, region_error, mouse_error;
static ULONG display_block_requests;
static BOOL release_display_on_block;
static BOOL release_display_on_wait;
static ULONG display_release_ticks;
static ULONG mouse_nesting, mouse_block;
static LONG region_values[3][4];
static ULONG region_count;
static LONG stack_values[4];
static BOOL colour_peer_pending;
static BOOL colour_read_only, colour_lock_exists, colour_lock_open, colour_classic_open;
static LONG colour_read_error = -1, colour_short_write, colour_sync_error;
static ULONG colour_writes;
static struct {
    UBYTE data[128];
    LONG size;
} colour_file[2];
#define COLOUR_LOCK_FD 80
#define COLOUR_SLOT_FD 81

static void publish_peer_colours(void)
{
    colour_peer_pending = FALSE;
    if (aes_window_defaults_set(W_NAME,0x1172,0x1174) != E_OK) __builtin_abort();
}

static LONG colour_file_call(ULONG fn, UQUAD a, UQUAD b, UQUAD c)
{
    LONG slot, runtime = runtime_file_call(fn,a,b,c);
    if (runtime != EINVFN) return runtime;
    if (fn == 0x154 && a == 11 && b == 0x446 && !c) return 2;
    if (fn == GEMDOS_FCREATE32 || fn == GEMDOS_FOPEN32 || fn == 0x41) {
        const char *path;
        if (a < 0x10000) return EIMBA;
        path = (const char *)(uintptr_t)a;
        if (!__builtin_strcmp(path,"C:\\AESET.LCK")) {
            if (fn != GEMDOS_FOPEN32 || (b != 0x2080 + 0x20 && b != 0x2080 + 0x12 + 0x200)) return EINVFN;
            if (colour_lock_open) return EACCDN;
            if (!colour_lock_exists && !(b & 0x200)) return EFILNF;
            if (!colour_lock_exists && colour_read_only) return EWRPRO;
            colour_lock_exists = colour_lock_open = TRUE;
            return COLOUR_LOCK_FD;
        }
        if (!__builtin_strcmp(path,"C:\\AESET0.DAT")) slot = 0;
        else if (!__builtin_strcmp(path,"C:\\AESET1.DAT")) slot = 1;
        else return EINVFN;
        if (fn == GEMDOS_FOPEN32) {
            if (b) return EINVFN;
            return colour_file[slot].size ? COLOUR_SLOT_FD + slot : EFILNF;
        }
        if (!colour_lock_open || colour_read_only) return colour_read_only ? EWRPRO : EACCDN;
        colour_file[slot].size = 0;
        return fn == GEMDOS_FCREATE32 ? COLOUR_SLOT_FD + slot : E_OK;
    }
    if (fn == GEMDOS_FCNTL32 && a == COLOUR_LOCK_FD && c == 1 && colour_lock_open)
        return colour_classic_open ? 0 : 3;
    if (fn == GEMDOS_FSYNC32 && a == COLOUR_LOCK_FD && colour_lock_open) return colour_sync_error;
    if (fn == GEMDOS_FCLOSE32 && a == COLOUR_LOCK_FD && colour_lock_open) {
        colour_lock_open = FALSE;
        return E_OK;
    }
    if (a < COLOUR_SLOT_FD || a > COLOUR_SLOT_FD + 1) return EINVFN;
    slot = (LONG)a - COLOUR_SLOT_FD;
    if (fn == GEMDOS_FCLOSE32) return E_OK;
    if (fn == GEMDOS_FREAD32) {
        LONG count = colour_file[slot].size;
        if (colour_read_error == slot) return EREADF;
        if ((UQUAD)count > b) count = (LONG)b;
        __builtin_memcpy((void *)(uintptr_t)c,colour_file[slot].data,count);
        return count;
    }
    if (fn == GEMDOS_FWRITE32 && colour_lock_open && b <= sizeof(colour_file[slot].data)) {
        LONG count = (LONG)b - colour_short_write;
        __builtin_memcpy(colour_file[slot].data,(void *)(uintptr_t)c,count);
        colour_file[slot].size = count;
        colour_writes++;
        return count;
    }
    return EINVFN;
}
static ULONG background_state;
static BOOL background_regions;
static ULONG background_on_wait, background_only_wakes;
static LONG background_error, reset_error;
static ULONG desktop_paints;
static LONG window_at_result;
static UQUAD window_at_x, window_at_y;
static ULONG window_at_calls;
static LONG notice_kind, notice_native, notice_id, publish_failure, notice_on_wait;
static ULONG notice_only_wakes;
static LONG control_events[32][4], control_target, control_read_error;
static ULONG control_count, control_at, control_only_wakes;
static BOOL control_selection;
static WORD control_object;
static ULONG move_calls, size_calls;
static void control_event(LONG x, LONG y, LONG buttons, LONG changed)
{
    control_events[control_count][0] = x; control_events[control_count][1] = y;
    control_events[control_count][2] = buttons; control_events[control_count++][3] = changed;
}
static UWORD window_override_identifier;
static LONG window_transport(ULONG fn, UQUAD a, UQUAD e)
{
    short i;
    window_calls++;
    if (fn == window_error_fn) return window_error;
    if (fn == CUIS_WINDOW_CREATE) {
        CUIS_WINDOW_FRAME *frame = (CUIS_WINDOW_FRAME *)(uintptr_t)e;
        for (i = 0; i < 64 && native_windows[i]; i++) ;
        if (i == 64) return ENSMEM;
        if (frame) frame->identifier = window_override_identifier ? window_override_identifier : i + 1;
        return native_windows[i] = next_native++;
    }
    for (i = 0; i < 64 && native_windows[i] != (LONG)a; i++) ;
    if (i == 64) return EACCDN;
    if (fn == CUIS_WINDOW_DESTROY) native_windows[i] = 0;
    return E_OK;
}
short mt_objc_draw(OBJECT *tree, short object, short depth, short x, short y,
                   short w, short h, AESGLOBAL *global)
{
    (void)depth; (void)x; (void)y; (void)global;
    return tree && object >= 0 && !w && !h;
}
WORD aes_objc_draw_surface(OBJECT *tree, WORD object, const GRECT *clip, AESGLOBAL *global,
                           VDI_SURFACE *target)
{
    (void)global;
    if (!tree || object < 0 || !target || !clip || clip->g_w <= 0 || clip->g_h <= 0) return 0;
    desktop_paints++;
    return 1;
}
static int resource_resets;
BOOL aes_resources_reset(AESGLOBAL *global) { (void)global; resource_resets++; return TRUE; }
BOOL aes_menu_registered(AESGLOBAL *global) { (void)global; return menu_test; }
BOOL aes_menu_listening(AESGLOBAL *global) { (void)global; return menu_test; }
LONG aes_menu_flush(AESGLOBAL *global) { (void)global; return E_OK; }
LONG aes_menu_dispatch(AESGLOBAL *global)
{
    (void)global;
    if (menu_test) { menu_ticks += menu_dispatch_ticks; menu_dispatch_ticks = 0; }
    return E_OK;
}
void aes_menu_reset(AESGLOBAL *global) { (void)global; }
void aes_shell_init(AES_APP_CONTEXT *context) { (void)context; }
void aes_shell_init_prg(AES_APP_CONTEXT *context, const AES_PRG_LAUNCH *prg)
{ (void)context; (void)prg; }
static LONG complete_poll(CUIS_POLL_RESULT *record)
{
    if (state_error) return state_error;
    __builtin_memset(record,0,sizeof(*record));
    record->generation = pending_wait.generation; record->events = pending_events;
    record->clicks = input_count;
    record->x = state_values[0]; record->y = state_values[1];
    record->buttons = state_values[2]; record->modifiers = state_values[3];
    pending_wait.generation = 0;
    return sizeof(*record);
}
UQUAD aes_gemdos_call(ULONG fn, UQUAD a, UQUAD b, UQUAD c)
{
    if (fn == GEMDOS_PINFO && a == PINFO_CURRENT_TID) return current_tid;
    if (fn == 0x17d) return a ? E_OK : (QUAD)EIMBA;
    if (a == MODEL_WAIT_FD && fn == GEMDOS_FCNTL32) {
        if (c == CUIS_FD_COMMIT) {
            const CUIS_POLL_COMMIT *commit = (const CUIS_POLL_COMMIT *)(uintptr_t)b;
            if (!pending_wait.generation || commit->generation != pending_wait.generation) {
                if (reused_descriptor) rejected_commits++;
                return (QUAD)EACCDN;
            }
            if (lose_ready_commit) {
                lose_ready_commit = FALSE;
                menu_ticks += 3;
                return (QUAD)EAGAIN;
            }
            return (QUAD)complete_poll((CUIS_POLL_RESULT *)(uintptr_t)commit->output);
        }
        if (reused_descriptor && c != CUIS_FD_DISARM) return (QUAD)EINVFN;
        if (c == CUIS_FD_ARM || c == CUIS_FD_ARM64) {
            CUIS_POLL_REQUEST *request = (CUIS_POLL_REQUEST *)(uintptr_t)b;
            const CUIS_POLL_REQUEST64 *extended = c == CUIS_FD_ARM64 ? (const void *)request : NULL;
            if (failure) return (UQUAD)(QUAD)failure;
            if (request->size != (extended ? sizeof(*extended) : sizeof(*request)) ||
                request->generation || pending_wait.generation)
                return (UQUAD)(QUAD)EINVAL;
            if (request->session != (ULONG)handle + 1) return (QUAD)EIHNDL;
            if (request->events & CUIS_READY_BUTTON) {
                input_configuration = CUIS_READY_BUTTON;
                input_arguments[0] = request->button_mask; input_arguments[1] = request->button_state;
                input_arguments[2] = request->clicks; input_arguments[3] = request->invert;
            }
            if (request->events & CUIS_READY_RECT1) {
                input_configuration = CUIS_READY_RECT1;
                input_arguments[0] = request->rect[0].leave;
                input_arguments[1] = (QUAD)request->rect[0].x;
                input_arguments[2] = (QUAD)request->rect[0].y;
            }
            request->generation = 1;
            request->binding = MODEL_BINDING;
            request->initial_events = input_ready & request->events;
            if ((request->events & CUIS_READY_MESSAGE) && pipe_count >= request->minimum)
                request->initial_events |= CUIS_READY_MESSAGE;
            pending_wait = *request;
            extended_interval = extended ? extended->milliseconds : 0;
            return E_OK;
        }
        if (c == CUIS_FD_CLOCK) {
            *(ULONG *)(uintptr_t)b = menu_ticks & 0x7fffffffUL;
            return E_OK;
        }
        if (c == CUIS_FD_CLOCK64) {
            *(UQUAD *)(uintptr_t)b = menu_ticks;
            return E_OK;
        }
        if (c == CUIS_FD_DISARM && *(UQUAD *)(uintptr_t)b == pending_wait.generation) {
            pending_wait.generation = 0;
            return E_OK;
        }
    }
    if (a == MODEL_WAIT_FD && fn == GEMDOS_FREAD32 && b == sizeof(CUIS_POLL_RESULT)) {
        if (reused_descriptor) { reused_reads++; return (QUAD)EACCDN; }
        return (QUAD)complete_poll((CUIS_POLL_RESULT *)(uintptr_t)c);
    }
    if (fn == GEMDOS_FOPEN32 && !__builtin_strcmp((const char *)(uintptr_t)a,KBD_PATH)) {
        keyboard_head = 0;
        keyboard_count = 1;
        keyboard_records[0] = (KBD_STATE){0};
        return MODEL_KBD_FD;
    }
    if (a == MODEL_KBD_FD && ((fn == GEMDOS_FCNTL32 && c == KBD_BIND_SESSION) || fn == GEMDOS_FCLOSE32))
        return E_OK;
    if (a == MODEL_KBD_FD && fn == GEMDOS_FCNTL32 && c == KBD_GET_CAPS) {
        *(ULONG *)(uintptr_t)b = keyboard_caps;
        return E_OK;
    }
    if (a == MODEL_KBD_FD && fn == GEMDOS_FREAD32) {
        if (keyboard_overflow) { keyboard_overflow = FALSE; return (QUAD)EOVERFLOW; }
        if (!keyboard_count) return (QUAD)EAGAIN;
        *(KBD_STATE *)(uintptr_t)c = keyboard_records[keyboard_head++];
        keyboard_count--;
        return sizeof(KBD_STATE);
    }
    if (fn == GEMDOS_FOPEN32 && !__builtin_strcmp((const char *)(uintptr_t)a,"V:/proc/self/status"))
        return proc_status_text ? 87 : (QUAD)EFILNF;
    if (fn == GEMDOS_FREAD32 && a == 87 && proc_status_text) {
        ULONG length = __builtin_strlen(proc_status_text);

        if (b < length) return (QUAD)ERANGE;
        __builtin_memcpy((void *)(uintptr_t)c,proc_status_text,length);
        return length;
    }
    if (fn == GEMDOS_FCLOSE32 && a == 87 && proc_status_text) {
        proc_status_closes++;
        return E_OK;
    }
    if (fn == 0x154 && a == 0xfff8) {
        PROCESS_IDENTITY *identity = (PROCESS_IDENTITY *)(uintptr_t)b;
        if (c != sizeof(*identity)) return EINVAL;
        if (identity->selector == PROCESS_IDENTITY_PID && identity->pid != pid) return (UQUAD)(QUAD)ESRCH;
        if (identity->selector == PROCESS_IDENTITY_NUMBER &&
            (identity->number_low != 123 || identity->number_high != 5)) return (UQUAD)(QUAD)ESRCH;
        identity->number_low = 123; identity->number_high = 5; identity->pid = pid; identity->selector = 0;
        return E_OK;
    }
    if (fn == 0x154 && a == 0xfff9) {
        ULONG length = __builtin_strlen(executable_name);
        if (c <= length) return (UQUAD)(QUAD)ERANGE;
        __builtin_memcpy((void *)(uintptr_t)b,executable_name,length+1);
        return length;
    }
    if (fn == 0x154 && a == 0x000a && b == 0x4ba && !c) return menu_ticks;
    return (UQUAD)(QUAD)colour_file_call(fn,a,b,c);
}
UQUAD aes_gemdos_call4(ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    PTOS_BOUND_POLLFD *descriptor = (PTOS_BOUND_POLLFD *)(uintptr_t)a;
    ULONG remaining = extended_interval ? 1 : pending_wait.milliseconds;
    ULONG timeout = (pending_wait.events & CUIS_READY_TIMER) && !remaining ? 0 : 0xffffffffUL;
    unsigned count = b & ~PTOS_POLL_BINDINGS, key_ready = 0;
    unsigned base = (model_application_fd || model_native_mailbox) ? 2 : 1;
    if (fn != GEMDOS_FPOLL_TIME64) return aes_gemdos_call(fn,a,b,c);
    last_poll_timeout = (QUAD)((c << 32) | (ULONG)d);
    if (count == base+1 && descriptor[count-1].pollfd.fd == MODEL_KBD_FD) {
        descriptor[count-1].pollfd.revents = keyboard_overflow ? PTOS_POLLERR : keyboard_count ? PTOS_POLLIN : 0;
        key_ready = descriptor[count-1].pollfd.revents != 0;
    } else if (count != base) return (QUAD)EINVAL;
    if (model_native_mailbox) {
        if (descriptor[1].pollfd.fd != MODEL_MESSAGE_FD || descriptor[1].binding != MODEL_MESSAGE_BINDING)
            return (QUAD)EINVAL;
        descriptor[1].pollfd.revents = pipe_count ? descriptor[1].pollfd.events & PTOS_POLLIN : 0;
    }
    if (model_application_fd) {
        if (descriptor[1].pollfd.fd != 123 || descriptor[1].pollfd.events != PTOS_POLLIN)
            return (QUAD)EINVAL;
        descriptor[1].pollfd.revents = PTOS_POLLIN;
        if (descriptor->pollfd.fd == -1) return 1 + key_ready;
    }
    if (descriptor->pollfd.fd == -1) return key_ready;
    if (descriptor->pollfd.fd != MODEL_WAIT_FD ||
        descriptor->pollfd.events != PTOS_POLLIN || descriptor->binding != MODEL_BINDING ||
        ((c != timeout || d != timeout) && !(count == base+1 && !c)))
        return (QUAD)EINVAL;
    if (reuse_before_poll) {
        reused_descriptor = REUSE_UNREADY;
        pending_wait.generation = 0;
    }
    if (reused_descriptor) {
        reused_polls++;
        if (c || d) reused_blocking_polls++;
        descriptor->pollfd.revents = PTOS_POLLNVAL;
        return 1;
    }
    if (!pending_wait.generation) return (QUAD)EINVAL;
    if (pending_wait.flags & CUIS_POLL_ABSOLUTE_TIMER) {
        ULONG elapsed = (menu_ticks-pending_wait.timer_start) & 0x7fffffffUL;
        ULONG duration = remaining / 5 + (remaining % 5 != 0) + (remaining != 0);
        if (elapsed) {
            ULONG ticks = elapsed < duration ? duration-elapsed : 0;
            remaining = ticks > 1 ? (ticks-1)*5 : ticks ? 1 : 0;
        }
    }
    pending_events = poll_ready(pending_wait.minimum,pending_wait.events,remaining);
    if (pending_events < 0) return (UQUAD)(QUAD)pending_events;
    if (!pending_events) return key_ready || model_application_fd ? key_ready + model_application_fd : (UQUAD)(QUAD)EACCDN;
    descriptor->pollfd.revents = PTOS_POLLIN;
    if (reuse_after_poll) {
        reused_descriptor = REUSE_READABLE;
        pending_wait.generation = 2;  /* A different live registration in the same slot. */
    }
    return 1 + model_application_fd + key_ready;
}
LONG aes_process_call(ULONG fn)
{
    if (fn == 0x10b) return pid;
    if (fn == 0xff) {
        yields++;
        if (retire_on_yield) live = FALSE;
        if (reuse_on_yield) {
            reused_descriptor = reuse_on_yield;
            pending_wait.generation = 0;
        }
        return yield_result;
    }
    return EINVFN;
}
LONG cuis_call(ULONG fn, LONG id)
{
    if (fn == CUIS_SESSION_START) {
        starts++;
        if (failure) return failure;
        if (label_result) return label_result;
        live = TRUE; return handle;
    }
    if (!live || id != handle) return EACCDN;
    if (fn == CUIS_SESSION_QUERY) return E_OK;
    if (fn == CUIS_SESSION_END) {
        if (close_result) return close_result;
        display_nesting = mouse_nesting = 0;
        __builtin_memset(native_windows, 0, sizeof(native_windows));
        live = FALSE; closes++; return E_OK;
    }
    return EINVFN;
}
static UWORD registered_items;
static char registered_text[CUIS_ENTRY_BYTES];
static LONG lifecycle_work;
static short lifecycle_packet[16] = { AC_CLOSE,0,0,0,0,0,0,0, AC_CLOSE,0,0,1,0,0,0,0 };
LONG cuis_call6(ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f)
{
    if (fn == CUIS_KEYMAP_LOOKUP) {
        if (b == 6) return keyboard_dual_layout;
        if (b == 0) {
            if (a == 0x1e) return 'a';
            if (a == 0x12) return 'e';
            if (a == 0x1a) return 1;
        }
        if (a == 0x1e && b == 2) return 'A';
        if (a == 0x1e && b == 3 && keyboard_dual_layout) return 'z';
        if (a == 'e' && b == 7) return 0x88;
        return 0;
    }
    if (fn == CUIS_KEY_REPEAT_CONFIG) return keyboard_repeat_setting;

    ULONG batch=~(ULONG)0;
    if (fn==CUIS_SHUTDOWN_BATCH) {
        batch=(ULONG)(b>>32);
        b=(ULONG)b;
    }
    if (batch == CUIS_BATCH_QUERY) {
        CUIS_BATCH_STATUS *state = (CUIS_BATCH_STATUS *)(uintptr_t)c;
        *state = (CUIS_BATCH_STATUS){ .token = lifecycle_test ? 900 : 0, .work = lifecycle_work };
        return E_OK;
    }
    if (lifecycle_test && batch == CUIS_BATCH_READ) {
        __builtin_memcpy((void *)(uintptr_t)c,lifecycle_packet,32); return 32;
    }
    if (lifecycle_test && batch == CUIS_BATCH_PUBLISH) {
        __builtin_memcpy(pipe_data+pipe_count,lifecycle_packet,32);
        __builtin_memset(pipe_record+pipe_count,0,32);
        __builtin_memset(pipe_receipt_start+pipe_count,0,32);
        pipe_count += 32; lifecycle_unread = pipe_count; lifecycle_work = 0; return E_OK;
    }
    if (fn == CUIS_ENTRY_INFO) {
        CUIS_ENTRY_STATE *entry = (CUIS_ENTRY_STATE *)(uintptr_t)d;
        if (b >= 6 || !(registered_items & (1U << b))) return EFILNF;
        entry->owner = handle;
        return E_OK;
    }
    if (fn == CUIS_PEER_RAISE) {
        if (a != (UQUAD)handle || (b != (UQUAD)handle && !(shared_process_peer && b == SIBLING_HANDLE))) return EACCDN;
        active_peer = (LONG)b; return E_OK;
    }
    if (fn == CUIS_SESSION_START || fn == CUIS_ENDPOINT_PUBLISH) {
        const CUIS_ENDPOINT_METADATA *metadata = (const void *)(uintptr_t)b;
        LONG result = fn == CUIS_SESSION_START ? cuis_call(fn,(LONG)a) :
            (metadata->fields & CUIS_META_LABEL) ? label_result : E_OK;

        if (result < 0) return result;
        if (metadata->fields & CUIS_META_LABEL)
            __builtin_memcpy(published_label,metadata->label,8);
        if (metadata->fields & CUIS_META_TAG) published_tag = metadata->tag;
        return result;
    }
    if (fn == CUIS_PEER_QUERY) {
        CUIS_PEER_STATE *state = (CUIS_PEER_STATE *)(uintptr_t)d;
        if (c == CUIS_PEER_AFTER) {
            peer_enumerations++;
            if (b == ~0ULL || b < (UQUAD)handle) b = handle;
            else if (shared_process_peer && b < SIBLING_HANDLE) b = SIBLING_HANDLE;
            else return EFILNF;
        } else peer_queries++;
        if (c == CUIS_PEER_BY_LABEL) {
            if (e != 8 || __builtin_memcmp((void *)(uintptr_t)b,published_label,8)) return EFILNF;
            b = handle;
        }
        if (c == CUIS_PEER_BY_ID) {
            if (b == client_id) b = handle;
            else if (shared_process_peer && b == 41) b = SIBLING_HANDLE;
            else return EFILNF;
        }
        if (c == CUIS_PEER_BACKGROUND) return EFILNF;
        if (c == CUIS_PEER_ACTIVE) b = active_peer;
        if (b != (UQUAD)handle && !(shared_process_peer && b == SIBLING_HANDLE)) return EFILNF;
        *state = (CUIS_PEER_STATE){ .endpoint = b, .client_id = b == SIBLING_HANDLE ? 41 : client_id,
            .process_low = 123, .process_high = 5, .tag = published_tag, .state = peer_state_flags, .label_length = 8 };
        __builtin_memcpy(state->label,b == SIBLING_HANDLE ? "SIBLING " : published_label,8);
        return E_OK;
    }
    if (fn == CUIS_ENTRY_PUBLISH) {
        ULONG slot;

        if (b != 6 || c || !e || e > CUIS_ENTRY_BYTES) return EINVAL;
        for (slot = 0; slot < b && (registered_items & (1U << slot)); slot++) ;
        if (slot == b) return EAGAIN;
        registered_items |= 1U << slot;
        __builtin_memcpy(registered_text,(void *)(uintptr_t)d,e);
        return (LONG)slot;
    }
    if (fn == CUIS_CHILD_RECEIPT && b == CUIS_RECEIPT_FLUSH) {
        WORD message[8] = { CH_EXIT,0,0,(ULONG)child_status >> 16,(WORD)child_status };
        if (c || d || e || f) return EINVAL;
        if (!child_status) return E_OK;
        if (child_publish_error) return child_publish_error;
        if (pipe_count + 16 > sizeof(pipe_data)) return E_OK;
        __builtin_memcpy(pipe_data + pipe_count,message,sizeof(message));
        __builtin_memset(pipe_record + pipe_count,0,16);
        __builtin_memset(pipe_receipt_start + pipe_count,0,16);
        pipe_receipt_start[pipe_count] = 16;
        pipe_count += 16;
        child_status = 0;
        return E_OK;
    }
    if (fn == CUIS_BACKGROUND) {
        if (background_error) return background_error;
        if (b == 2) return background_state;
        if (b == 1) background_state = 3;
        if (b == 3) background_state &= ~2;
        return E_OK;
    }
    if (fn == CUIS_REGION_INFO && a == CUIS_REGION_BACKGROUND) {
        if (background_regions) {
            if (b >= region_count) return 0;
            *(CUIS_RECT *)(uintptr_t)c = (CUIS_RECT){ region_values[b][0],region_values[b][1],region_values[b][2],region_values[b][3] };
            return 1;
        }
        if (b) return 0;
        *(CUIS_RECT *)(uintptr_t)c = (CUIS_RECT){ 0,0,640,400 };
        return 1;
    }
    if (fn == CUIS_DISPLAY_INFO) {
        CUIS_DISPLAY_STATE *state = (CUIS_DISPLAY_STATE *)(uintptr_t)a;
        *state = (CUIS_DISPLAY_STATE){ 640,400,0,0,stack_values[0],stack_values[1],stack_values[2],stack_values[0] };
        return E_OK;
    }
    if (fn == CUIS_WINDOWS_RESET) {
        if (reset_error) return reset_error;
        if (b && b != pipe_head) return EAGAIN;
        __builtin_memset(native_windows,0,sizeof(native_windows));
        display_nesting = mouse_nesting = 0; return E_OK;
    }
    if (fn == CUIS_WINDOW_AT) {
        window_at_calls++; window_at_x = a; window_at_y = b;
        return window_at_result;
    }
    if (fn == CUIS_ENDPOINT_FD && a == (UQUAD)handle) {
        if (b == CUIS_FD_MESSAGE && c) *(UQUAD *)(uintptr_t)c = MODEL_MESSAGE_BINDING;
        if (b == CUIS_FD_RECEIVER && model_reader_admission) {
            if (model_reader_tid && model_reader_tid != current_tid) return EACCDN;
            model_reader_tid = current_tid;
        }
        if (b == CUIS_FD_ACQUIRE) return MODEL_WAIT_FD;
        if (b == CUIS_FD_MESSAGE || b == CUIS_FD_RECEIVER) return MODEL_MESSAGE_FD;
        return E_OK;
    }
    if (fn == CUIS_INPUT_INTERVAL) {
        if (c) click_interval = (ULONG)b;
        return (LONG)click_interval;
    }
    if (fn == CUIS_WINDOW_SURFACE) return E_OK;
    if (fn == CUIS_WINDOW_INFO) {
        CUIS_WINDOW_STATE *state = (CUIS_WINDOW_STATE *)(uintptr_t)b;
        *state = (CUIS_WINDOW_STATE){ stack_values[0],stack_values[1],stack_values[2],stack_values[3] };
        return E_OK;
    }
    if (fn == CUIS_NOTICE_PEEK) {
        CUIS_NOTICE_STATE *state = (CUIS_NOTICE_STATE *)(uintptr_t)b;
        if (notice_kind) *state = (CUIS_NOTICE_STATE){ notice_native, notice_id, 1 };
        return notice_kind;
    }
    if (fn == CUIS_NOTICE_PUBLISH) {
        if (publish_failure) return publish_failure;
        if (b != (UQUAD)notice_native || c != (UQUAD)notice_kind || d != 1) return E_CHNG;
        if (f != 16) return EINVAL;
        if (pipe_count + f > sizeof(pipe_data)) return EAGAIN;
        __builtin_memcpy(pipe_data + pipe_count, (const void *)(uintptr_t)e, f);
        __builtin_memset(pipe_record+pipe_count,0,f);
        __builtin_memset(pipe_receipt_start+pipe_count,0,f);
        pipe_count += f; notice_kind = 0; return E_OK;
    }
    if (fn == CUIS_CONTROL_READ) {
        if ((LONG)a != control_target) return 0;
        if (control_read_error) { LONG result = control_read_error; control_read_error = 0; return result; }
        if (control_at == control_count) return 0;
        *(LONG *)(uintptr_t)b = control_events[control_at][0];
        *(LONG *)(uintptr_t)c = control_events[control_at][1];
        *(LONG *)(uintptr_t)d = control_events[control_at][2];
        *(LONG *)(uintptr_t)e = control_events[control_at++][3];
        return 1;
    }
    if (fn == CUIS_REGION_INFO) {
        if (region_error) return region_error;
        if (b >= region_count) return 0;
        *(CUIS_RECT *)(uintptr_t)c = (CUIS_RECT){ region_values[b][0],region_values[b][1],region_values[b][2],region_values[b][3] };
        return 1;
    }
    if (fn == CUIS_MOUSE_LOCK) {
        mouse_block = c;
        if (mouse_error) return mouse_error;
        if (a != (UQUAD)handle || !live) return EACCDN;
        if (b) mouse_nesting++;
        else if (!mouse_nesting) return EACCDN;
        else mouse_nesting--;
        return E_OK;
    }
    if (fn == CUIS_DISPLAY_LOCK) {
        if (b && c == 1) {
            display_block_requests++;
            if (release_display_on_block) {
                display_error = 0;
                release_display_on_block = FALSE;
            }
        }
        if (b && c == CUIS_DISPLAY_TRY_REDRAW && mouse_nesting && display_error == EAGAIN) return EACCDN;
        if (display_error) return display_error;
        if (a != (UQUAD)handle || !live) return EACCDN;
        if (b) display_nesting++;
        else if (!display_nesting) return EACCDN;
        else display_nesting--;
        if (!display_nesting && colour_peer_pending) publish_peer_colours();
        return E_OK;
    }
    if ((fn >= CUIS_WINDOW_CREATE && fn <= CUIS_WINDOW_LOWER) || fn == CUIS_FOCUS_QUERY)
        return window_transport(fn, a, e);
    if (fn == CUIS_INPUT_STATE) {
        if (state_error) return state_error;
        *(LONG *)(uintptr_t)b = state_values[0]; *(LONG *)(uintptr_t)c = state_values[1];
        *(LONG *)(uintptr_t)d = state_values[2]; *(LONG *)(uintptr_t)e = state_values[3];
        return E_OK;
    }
    return EINVFN;
}

static LONG poll_ready(ULONG minimum, ULONG events, ULONG milliseconds)
{
    LONG ready = input_ready & events;
    wait_calls++; waited_mask = events; waited_interval = milliseconds;
    if (events == CUIS_READY_TIMER) { delays++; interval = milliseconds; }
    if ((events & CUIS_READY_CHILD) && child_on_wait) {
        child_status = child_on_wait; child_on_wait = 0; ready |= CUIS_READY_CHILD;
    }
    if (background_on_wait && (events & CUIS_READY_NOTICE)) {
        background_on_wait--; background_state |= 2;
        ready |= CUIS_READY_NOTICE;
        if (background_only_wakes) { background_only_wakes--; menu_ticks += 3; return ready; }
    }
    if (menu_test && menu_wakes && (events & CUIS_READY_SURFACE)) {
        menu_wakes--; menu_ticks++; return CUIS_READY_SURFACE;
    }
    if (release_display_on_wait && (events & CUIS_READY_DISPLAY)) {
        release_display_on_wait = FALSE; display_error = 0;
        if (display_release_ticks) {
            menu_ticks += display_release_ticks; display_release_ticks = 0;
            return CUIS_READY_DISPLAY;
        }
    }
    if ((events & CUIS_READY_CONTROL) && control_only_wakes && milliseconds) {
        control_only_wakes--; menu_ticks += 3;
        control_event(25,35,0,1);
        return CUIS_READY_CONTROL;
    }
    if ((events & CUIS_READY_CONTROL) && (control_at < control_count || control_read_error)) ready |= CUIS_READY_CONTROL;
    if ((events & CUIS_READY_DISPLAY) && (!display_error ||
        ((pending_wait.flags & CUIS_POLL_REDRAW_DISPLAY) && mouse_nesting && display_error == EAGAIN)))
        ready |= CUIS_READY_DISPLAY;
    if (notice_on_wait) { notice_kind = notice_on_wait; notice_on_wait = 0; }
    if ((events & CUIS_READY_NOTICE) && notice_kind) {
        ready |= CUIS_READY_NOTICE;
        if (notice_only_wakes) { notice_only_wakes--; menu_ticks += 3; return ready; }
    }
    if (redraw_payload_on_wait && (events & CUIS_READY_MESSAGE)) {
        redraw_display_on_wait = display_nesting;
        __builtin_memcpy(pipe_data+pipe_count,redraw_payload_on_wait,16);
        pipe_count += 16;
        redraw_payload_on_wait = NULL;
    }
    if (wait_error) return wait_error;
    if ((events & CUIS_READY_MESSAGE) && pipe_count >= minimum) ready |= CUIS_READY_MESSAGE;
    if ((ready & CUIS_READY_MESSAGE) && stream_only_wakes) {
        stream_only_wakes--; menu_ticks += 3; return ready;
    }
    if ((events & CUIS_READY_SERVICE) && !ready) {
        ULONG timer_ticks = milliseconds ? milliseconds/5+(milliseconds%5 != 0)+1 : 0;
        if ((events & CUIS_READY_TIMER) && !milliseconds) return CUIS_READY_TIMER;
        menu_ticks += 2; ready |= CUIS_READY_SERVICE;
        if ((events & CUIS_READY_TIMER) && timer_ticks <= 2) ready |= CUIS_READY_TIMER;
        return ready;
    }
    if (events & CUIS_READY_TIMER) {
        if (menu_test && milliseconds) menu_ticks += milliseconds/5 + (milliseconds%5 != 0) + 1;
        ready |= CUIS_READY_TIMER;
    }
    return ready;
}

#define MULTI(mask, time, msg) evnt_multi(mask, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, msg, time, &x, &y, &buttons, &mods, &key, &clicks)
static int child_message_checks(void)
{
    short message[8], expected[8] = { CH_EXIT,0,0,11,0x1234,0,0,0 };
    UBYTE full[64];
    int i;
    CHECK(!pipe_count);
    {
        short forged[8] = { AP_TERM,-1,0,0,0,AP_TERM,0,0 };
        short refusal[8] = { AP_TFAIL,23,0,0,0,0,0,0 };
        short ordinary[8] = { 1234,0,0,0,0,0,0,0 };
        CHECK(appl_write(7,16,refusal) == 1);
        CHECK(appl_read(APR_NOWAIT,16,message) == 0 && !pipe_count);
        CHECK(appl_write(7,16,forged) == 1);
        CHECK(appl_read(APR_NOWAIT,16,message) == 0 && !pipe_count);
        /* Classic header checks apply after fragments have been assembled. */
        CHECK(appl_write(7,8,forged) == 1 && appl_write(7,8,forged + 4) == 1);
        CHECK(appl_read(APR_NOWAIT,16,message) == 0 && !pipe_count);
        {
            short pair[16];
            __builtin_memcpy(pair,forged,16);
            __builtin_memcpy(pair + 8,ordinary,16);
            CHECK(appl_write(7,sizeof(pair),pair) == 1);
            CHECK(appl_read(APR_NOWAIT,16,message) == 1 && !__builtin_memcmp(message,ordinary,16));
        }
        CHECK(appl_write(7,16,forged) == 1 && appl_write(7,16,ordinary) == 1);
        CHECK(evnt_mesag(message) == 1 && !__builtin_memcmp(message,ordinary,16) && !pipe_count);
        CHECK(appl_write(7,16,forged) == 1 && appl_write(7,16,ordinary) == 1);
        CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,message,0,
                        NULL,NULL,NULL,NULL,NULL,NULL) == (MU_MESAG|MU_TIMER));
        CHECK(!__builtin_memcmp(message,ordinary,16) && !pipe_count);
        CHECK(appl_write(7,16,forged) == 1);
        stream_only_wakes = 1;
        /* Filtering an internal message must preserve the original timer. */
        CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,message,10,
                        NULL,NULL,NULL,NULL,NULL,NULL) == MU_TIMER && !pipe_count && waited_interval == 0);
        CHECK(appl_write(7,16,forged) == 1);
        CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,message,0,
                        NULL,NULL,NULL,NULL,NULL,NULL) == MU_TIMER && !pipe_count);
    }
    child_status = (11L << 16) | 0x1234;
    child_publish_error = EIMBA;
    for (i = 0; i < 8; i++) message[i] = 99;
    CHECK(appl_read(APR_NOWAIT,16,message) == 0 && child_status && message[0] == 99);
    child_publish_error = 0;
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && !child_status && !__builtin_memcmp(message,expected,16));
    __builtin_memset(full,0x55,sizeof(full));
    CHECK(appl_write(7,sizeof(full),full) == 1);
    child_status = (11L << 16) | 0x1234;
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == 0x5555);
    for (i = 0; i < 3; i++) CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == 0x5555);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && !__builtin_memcmp(message,expected,16) && !pipe_count);
    child_on_wait = (11L << 16) | 0x1234;
    CHECK(evnt_mesag(message) == 1 && !__builtin_memcmp(message,expected,16));
    child_on_wait = (11L << 16) | 0x1234;
    CHECK(evnt_multi(MU_MESAG,0,0,0,0,0,0,0,0,0,0,0,0,0,message,0,
                    NULL,NULL,NULL,NULL,NULL,NULL) == MU_MESAG && !__builtin_memcmp(message,expected,16));
    /* A publication allocation/copy failure after the wait must not consume
     * and then discard a simultaneous key, button or timer result. */
    child_on_wait = (11L << 16) | 0x1234;
    child_publish_error = ENSMEM;
    {
        KBD_STATE state;
        CHECK(mt_evnt_key_state(&state,&aes_global) == E_OK);
    }
    input_ready = CUIS_READY_BUTTON;
    queue_key(0x1e); input_count = 2;
    {
        short key = 0, clicks = 0, sentinel[8] = { 99 };
        CHECK(evnt_multi(MU_MESAG|MU_KEYBD|MU_BUTTON|MU_TIMER,2,1,1,0,0,0,0,0,0,0,0,0,0,
                         sentinel,100,NULL,NULL,NULL,NULL,&key,&clicks) == (MU_KEYBD|MU_BUTTON|MU_TIMER));
        CHECK(key == 0x1e61 && clicks == 2 && sentinel[0] == 99 && child_status);
    }
    /* A failure already present before entering the wait cannot mask a
     * zero timer or input that is queued independently of the completion. */
    input_ready = 0;
    CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,
                    message,0,NULL,NULL,NULL,NULL,NULL,NULL) == MU_TIMER && child_status);
    queue_key(0x1e);
    {
        short key = 0;
        CHECK(evnt_multi(MU_MESAG|MU_KEYBD,0,0,0,0,0,0,0,0,0,0,0,0,0,
                        message,0,NULL,NULL,NULL,NULL,&key,NULL) == MU_KEYBD && key == 0x1e61 && child_status);
    }
    child_publish_error = 0; input_ready = 0;
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && !__builtin_memcmp(message,expected,16));
    return 0;
}
static int event_checks(void)
{
    short x = 99, y = 99, buttons = 99, mods = 99, key = 99, clicks = 99;
    short message[8] = { 1, 7, 0, 4, 5, 6, 7, 8 }, output[8];
    AESGLOBAL global = { 0 };
    ULONG before;
    global.ap_3resv = aes_global.ap_3resv;
    CHECK(mt_appl_init(&global) == 7);
    CHECK(graf_mkstate(&x, &y, &buttons, &mods) == 1 && x == 17 && y == 23 && buttons == 2 && mods == 5);
    CHECK(mt_graf_mkstate(NULL, NULL, NULL, NULL, &global) == 1);
    state_values[0] = 40000; state_values[1] = -40000;
    CHECK(graf_mkstate(&x, &y, &buttons, &mods) == 1 && x == 32767 && y == -32768);
    state_values[0] = 17; state_values[1] = 23;
    CHECK(MULTI(MU_TIMER, 0, NULL) == MU_TIMER && waited_mask == CUIS_READY_TIMER && key == 0 && clicks == 0);
    CHECK(appl_write(7, 16, message) == 1);
    before = wait_calls;
    CHECK(MULTI(0x40 | MU_MESAG, 0, output) == 0 && wait_calls == before && pipe_count == 16);
    CHECK(MULTI(0, 0, output) == 0 && MULTI(MU_MESAG, 0, NULL) == 0 && pipe_count == 16);
    CHECK(MULTI(MU_TIMER, 0xffffffffUL, NULL) == MU_TIMER && waited_interval == 0xffffffffULL && pipe_count == 16);
    if (sizeof(unsigned long) > 4) CHECK(MULTI(MU_TIMER, (unsigned long)(1ULL << 32), NULL) == 0);
    wait_error = EACCDN; CHECK(MULTI(MU_MESAG | MU_TIMER, 0, output) == 0 && pipe_count == 16); wait_error = 0;
    state_error = EIMBA; x = 123;
    CHECK(MULTI(MU_MESAG | MU_TIMER, 0, output) == 0 && pipe_count == 16 && x == 123);
    state_error = 0; read_error = EIMBA;
    CHECK(MULTI(MU_MESAG | MU_TIMER, 0, output) == 0 && pipe_count == 16 && x == 123);
    read_error = 0;
    CHECK(MULTI(MU_MESAG | MU_TIMER, 0, output) == (MU_MESAG | MU_TIMER) && !pipe_count);
    CHECK(!__builtin_memcmp(message, output, 16) && x == 17 && y == 23 && buttons == 2 && mods == 5 && !key && !clicks);
    CHECK(appl_write(7, 16, message) == 1);
    CHECK(mt_evnt_multi(MU_MESAG, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                        output, ~0UL, NULL, NULL, NULL, NULL, NULL, NULL, &global) == MU_MESAG);
    CHECK(!pipe_count && waited_mask == (CUIS_READY_MESSAGE | CUIS_READY_NOTICE | CUIS_READY_CHILD));
    {
        AES_WAIT_OPTIONS options = {0};
        AES_WAIT_OUTPUT ready;
        PTOS_BOUND_POLLFD fds[2] = {{{0,0,0},0},{{123,PTOS_POLLIN,0},0}};

        model_application_fd = TRUE;
        queue_key(0x1e);
        options.flags = AES_WAIT_IO | MU_KEYBD | MU_TIMER;
        before = wait_calls;
        CHECK(aes_wait_events(&options,&ready,NULL,&global,fds,2) == (LONG)options.flags);
        CHECK(wait_calls == before + 1 && ready.key == 0x1e61 && fds[1].pollfd.revents == PTOS_POLLIN);
        options.interval = 0x100000005LL;
        queue_key(0x1e);
        CHECK(aes_wait_events(&options,&ready,NULL,&global,fds,2) == (LONG)options.flags);
        CHECK(wait_calls == before + 2 && extended_interval == (UQUAD)options.interval);
        options.flags = AES_WAIT_IO | MU_TIMER;
        options.interval = -1;
        CHECK(aes_wait_events(&options,&ready,NULL,&global,fds,2) == AES_WAIT_IO);
        CHECK(wait_calls == before + 2 && fds[1].pollfd.revents == PTOS_POLLIN);
        input_ready = 0;
        model_application_fd = FALSE;
    }
    return 0;
}
extern int32_t native_key_wait(uint32_t, const struct EVNT_MULTI_OPTS *,
                               struct EVNT_MULTI_OUTPUT *, AESGLOBAL *) __asm__("mt_evnt_multi");

static int keyboard_retry_checks(void)
{
    struct EVNT_MULTI_OPTS opts = {.milliseconds = 250};
    struct EVNT_MULTI_OUTPUT out;
    KBD_STATE visible;
    ULONG start = (ULONG)menu_ticks & 0x7fffffffUL;

    keyboard_repeat_setting = 0x0203;
    queue_key(0x1e);
    keyboard_count = 1; /* A stays held and schedules a finite repeat wait. */
    CHECK(native_key_wait(MU_KEYBD,NULL,&out,&aes_global) == MU_KEYBD);
    CHECK(out.key == 0x1e61);
    lose_ready_commit = TRUE;
    CHECK(native_key_wait(MU_KEYBD | MU_TIMER,&opts,&out,&aes_global) == MU_TIMER);
    CHECK(!lose_ready_commit && pending_wait.timer_start == start && last_poll_timeout == 25);

    keyboard_repeat_setting = 0;
    keyboard_head = 0;
    keyboard_count = 1;
    keyboard_records[0] = (KBD_STATE){0};
    CHECK(mt_evnt_key_state(&visible,&aes_global) == E_OK && !kbd_has_keys(&visible));
    return 0;
}

static int extended_keyboard_checks(void)
{
    struct EVNT_MULTI_OUTPUT out;
    struct EVNT_MULTI_OPTS opts = {0};
    KBD_STATE visible, chord = {{KBD_GLOBAL}};
    unsigned i;

    /* Consume any final release left by the preceding legacy tests. */
    CHECK(native_key_wait(MU_KEYBD | MU_TIMER,&opts,&out,&aes_global) == MU_TIMER);
    keyboard_head = 0;
    for (i = 0; i < 6; i++) {
        keyboard_records[i] = (KBD_STATE){{(4u << i) | (i & 3)}};
        kbd_set(&keyboard_records[i],7,TRUE);
    }
    keyboard_records[6] = (KBD_STATE){{KBD_CANCEL}};
    kbd_set(&keyboard_records[6],7,TRUE); /* Malformed CANCEL must be ignored. */
    keyboard_records[7] = (KBD_STATE){0};
    kbd_set(&keyboard_records[7],0x1e,TRUE);
    keyboard_records[8] = (KBD_STATE){{KBD_CANCEL}};
    kbd_set(&chord,0x1d,TRUE);
    kbd_set(&chord,0x19,TRUE);
    keyboard_records[9] = chord;
    keyboard_count = 10;
    CHECK(native_key_wait(MU_KEYBD | MU_KEYBD_EXT,NULL,&out,&aes_global) == MU_KEYBD_EXT);
    CHECK(out.keyboard.flags == AES_KEY_DOWN && out.keyboard.physical == 0x1e &&
          out.keyboard.logical == 0x1e61 && !out.key);
    CHECK(native_key_wait(MU_KEYBD_EXT,NULL,&out,&aes_global) == MU_KEYBD_EXT);
    CHECK(out.keyboard.flags == AES_KEY_CANCEL && !out.keyboard.physical);
    CHECK(native_key_wait(MU_KEYBD_EXT,NULL,&out,&aes_global) == MU_KEYBD_EXT);
    CHECK(out.keyboard.flags == (AES_KEY_DOWN | AES_KEY_GLOBAL) && kbd_down(&out.keyboard.chord,0x19));

    keyboard_head = 0;
    keyboard_count = 5;
    keyboard_overflow = TRUE;
    keyboard_records[0] = (KBD_STATE){{KBD_CANCEL}};
    keyboard_records[1] = (KBD_STATE){{KBD_GLOBAL | KBD_CANCEL}};
    keyboard_records[2] = (KBD_STATE){0};
    kbd_set(&keyboard_records[2],0x1e,TRUE);
    keyboard_records[3] = chord;
    keyboard_records[4] = (KBD_STATE){{KBD_GLOBAL}};
    CHECK(native_key_wait(MU_KEYBD_EXT,NULL,&out,&aes_global) == MU_KEYBD_EXT);
    CHECK(out.keyboard.flags == AES_KEY_CANCEL);
    CHECK(mt_evnt_key_state(&visible,&aes_global) == E_OK && kbd_down(&visible,0x1e));
    CHECK(native_key_wait(MU_KEYBD_EXT,NULL,&out,&aes_global) == MU_KEYBD_EXT);
    CHECK(out.keyboard.flags == (AES_KEY_CANCEL | AES_KEY_GLOBAL) && kbd_down(&out.keyboard.chord,0x19));
    keyboard_records[0] = (KBD_STATE){0};
    keyboard_head = 0;
    keyboard_count = 1;
    CHECK(native_key_wait(MU_KEYBD_EXT | MU_TIMER,&opts,&out,&aes_global) == MU_TIMER);
    CHECK(mt_evnt_key_state(&visible,&aes_global) == E_OK && !kbd_has_keys(&visible));
    return 0;
}

static int classic_keyboard_checks(void)
{
    static KBD_INPUT input;
    AES_KEY_EVENT event;

    CHECK(kbd_input_open(&input,aes_gemdos_call4,0) == E_OK);
    keyboard_caps = 1;
    CHECK(kbd_input_read(&input,aes_gemdos_call4,0) == E_OK);
    CHECK(kbd_input_modifiers(&input) & MODE_CAPS);
    queue_key(0x1e);
    CHECK(kbd_input_read(&input,aes_gemdos_call4,0) == E_OK);
    CHECK(kbd_input_next(&input,FALSE,&event) && event.logical == 0x1e41);
    CHECK(!kbd_input_next(&input,FALSE,&event));
    keyboard_caps = 0;

    keyboard_head = 0;
    keyboard_count = 4;
    keyboard_records[0] = (KBD_STATE){0};
    kbd_set(&keyboard_records[0],0x38,TRUE);
    keyboard_records[1] = keyboard_records[2] = keyboard_records[0];
    kbd_set(&keyboard_records[1],0x70,TRUE);
    keyboard_records[3] = (KBD_STATE){0};
    CHECK(kbd_input_read(&input,aes_gemdos_call4,0) == E_OK);
    CHECK(kbd_input_next(&input,FALSE,&event) && event.logical == 0xb800);
    CHECK(!kbd_input_next(&input,FALSE,&event));

    keyboard_repeat_setting = 0x0101;
    keyboard_head = 0;
    keyboard_count = 3;
    keyboard_records[0] = keyboard_records[1] = keyboard_records[2] = (KBD_STATE){0};
    kbd_set(&keyboard_records[0],0x1a,TRUE);
    kbd_set(&keyboard_records[2],0x12,TRUE);
    CHECK(kbd_input_read(&input,aes_gemdos_call4,0) == E_OK);
    CHECK(kbd_input_next(&input,FALSE,&event) && event.logical == 0x1288);
    CHECK(!kbd_input_next(&input,FALSE,&event));
    kbd_input_repeat(&input,4);
    CHECK(kbd_input_next(&input,FALSE,&event) && event.logical == 0x1288 &&
          (event.flags & AES_KEY_REPEAT));
    keyboard_repeat_setting = 0;
    return 0;
}

static int keyboard_layout_checks(void)
{
    static KBD_INPUT input;
    KBD_STATE left_shift = {0}, chord;
    AES_KEY_EVENT event;

    keyboard_dual_layout = TRUE;
    CHECK(kbd_input_open(&input,aes_gemdos_call4,0) == E_OK);
    CHECK(kbd_input_read(&input,aes_gemdos_call4,0) == E_OK);
    kbd_set(&left_shift,0x2a,TRUE);
    chord = left_shift;
    kbd_set(&chord,0x38,TRUE);

    keyboard_head = 0;
    keyboard_count = 5;
    keyboard_records[0] = keyboard_records[1] = chord;
    kbd_set(&keyboard_records[0],0x1d,TRUE);
    keyboard_records[2] = keyboard_records[3] = keyboard_records[4] = (KBD_STATE){0};
    kbd_set(&keyboard_records[3],0x1e,TRUE);
    CHECK(kbd_input_read(&input,aes_gemdos_call4,0) == E_OK);
    CHECK(kbd_input_next(&input,FALSE,&event) && event.logical == 0x1e61);
    CHECK(!kbd_input_next(&input,FALSE,&event));

    /* A shortcut cancel and restoration of both held modifiers do not
     * complete a new layout-switch chord. */
    keyboard_head = 0;
    keyboard_count = 5;
    keyboard_records[0] = (KBD_STATE){{KBD_CANCEL}};
    CHECK(kbd_input_read(&input,aes_gemdos_call4,0) == E_OK);
    CHECK(kbd_input_next(&input,FALSE,&event) && event.logical == 0x1e61);
    CHECK(!kbd_input_next(&input,FALSE,&event));

    keyboard_head = 0;
    keyboard_count = 5;
    keyboard_records[0] = left_shift;
    CHECK(kbd_input_read(&input,aes_gemdos_call4,0) == E_OK);
    CHECK(kbd_input_next(&input,FALSE,&event) && event.logical == 0x1e7a);
    CHECK(!kbd_input_next(&input,FALSE,&event));
    keyboard_dual_layout = FALSE;
    return 0;
}

static int input_api_checks(void)
{
    short x, y, buttons, mods, key, clicks, message[8] = { 0 };
    AESGLOBAL global = { 0 };
    ULONG before;
    global.ap_3resv = aes_global.ap_3resv;
    CHECK(mt_appl_init(&global) == 7);
    queue_key(0x1e);
    CHECK(evnt_keybd() == 0x1e61);
    queue_key(0x1e);
    CHECK(mt_evnt_keybd(&global) == 0x1e61);
    input_ready = CUIS_READY_BUTTON;
    CHECK(evnt_button(0x102, 3, 1, &x, &y, &buttons, &mods) == 2);
    CHECK(input_configuration == CUIS_READY_BUTTON && input_arguments[0] == 3 &&
          input_arguments[1] == 1 && input_arguments[2] == 2 && input_arguments[3] == 1);
    CHECK(mt_evnt_button(1, 1, 0, NULL, NULL, NULL, NULL, &global) == 2);
    input_ready = CUIS_READY_RECT1;
    CHECK(evnt_mouse(1, -3, -5, 7, 9, &x, &y, &buttons, &mods) == 1);
    CHECK(input_configuration == CUIS_READY_RECT1 && input_arguments[0] == 1 &&
          input_arguments[1] == (UQUAD)(QUAD)-3 && input_arguments[2] == (UQUAD)(QUAD)-5);
    CHECK(mt_evnt_mouse(0, 0, 0, 1, 1, NULL, NULL, NULL, NULL, &global) == 1);
    CHECK(evnt_dclick(4, 1) == 4 && mt_evnt_dclick(-1, 0, &global) == 4 && evnt_dclick(0, 1) == 0);
    input_ready = CUIS_READY_INPUT;
    queue_key(0x1e);
    CHECK(appl_write(7, 16, message) == 1);
    before = wait_calls;
    CHECK(MULTI(63, 9, message) == 63 && wait_calls == before + 1 && waited_mask == (CUIS_READY_ALL & ~(CUIS_READY_SURFACE|CUIS_READY_DISPLAY|CUIS_READY_CONTROL|CUIS_READY_SERVICE|CUIS_READY_BATCH)));
    /* Absolute deadlines are expressed in the native five-millisecond ticks. */
    CHECK(!pipe_count && pending_wait.milliseconds == 9 && waited_interval == 9 && key == 0x1e61 && clicks == 2);
    CHECK(x == 17 && y == 23 && buttons == 2 && mods == 5);
    state_error = EIMBA; x = 123;
    CHECK(MULTI(MU_KEYBD | MU_TIMER, 0, NULL) == 0 && x == 123); state_error = 0;
    before = wait_calls;
    CHECK(evnt_mouse(2,0,0,1,1,NULL,NULL,NULL,NULL) == 0 && wait_calls == before);
    CHECK(evnt_button(0x201,1,1,NULL,NULL,NULL,NULL) == 0 && wait_calls == before);
    failure = EACCDN;
    CHECK(evnt_button(1,1,1,NULL,NULL,NULL,NULL) == 0 && wait_calls == before);
    failure = 0; input_ready = 0;
    menu_test = TRUE; menu_ticks = 0; menu_dispatch_ticks = 1; menu_wakes = 1;
    before = wait_calls;
    CHECK(MULTI(MU_TIMER,10,NULL) == MU_TIMER && wait_calls == before+2);
    CHECK(menu_ticks >= 3 && waited_interval == 1 && waited_mask == (CUIS_READY_TIMER|CUIS_READY_SURFACE));
    menu_ticks = 0x7fffffffUL; menu_dispatch_ticks = 1; menu_wakes = 0;
    CHECK(MULTI(MU_TIMER,10,NULL) == MU_TIMER && waited_interval == 5);
    CHECK(((menu_ticks-0x7fffffffUL) & 0x7fffffffUL) >= 3);
    menu_test = FALSE;
    return 0;
}
#undef MULTI
/* Deterministic native system-font box metrics for the window binding. */
static BOOL frame_metrics_failure;
static WORD frame_screen_width = 640, frame_screen_height = 400;
BOOL aes_frame_metrics(WORD *wbox, WORD *hbox, WORD *width, WORD *height, AESGLOBAL *global)
{
    if (frame_metrics_failure || aes_application_session(global) < 0) return FALSE;
    *wbox = 19; *hbox = 19;
    if (width) *width = frame_screen_width;
    if (height) *height = frame_screen_height;
    return TRUE;
}
BOOL aes_layout_metrics(LAYOUT_METRICS *metrics, AESGLOBAL *global)
{
    (void)global;
    if (frame_metrics_failure) return FALSE;
    metrics->width = frame_screen_width; metrics->height = frame_screen_height;
    metrics->wchar = 8; metrics->hchar = 16; metrics->hbox = 19;
    return TRUE;
}
short mt_graf_surface_handle(AESGLOBAL *global)
{
    AES_GRAPHICS_STATE *graphics = &aes_app_context(global)->graphics;
    if (!aes_layout_metrics(&graphics->metrics,global)) return 0;
    graphics->surface_handle = 1;
    return 1;
}
int32_t aes_vdi_surface_create(int16_t width, int16_t height, uint32_t format,
                              int *fd, VDI_SURFACE **surface)
{
    static int sequence = 6;
    if (width <= 0 || height <= 0 || format != CDIS_XRGB8888_LE) return EINVAL;
    *surface = (VDI_SURFACE *)malloc(1);
    if (!*surface) return ENSMEM;
    *fd = sequence++;
    return E_OK;
}
void aes_vdi_surface_close(int fd) { if (fd < 6) __builtin_trap(); }
void aes_vdi_surface_unmap(VDI_SURFACE *surface) { free(surface); }
static short prefill_pen;
static BOOL prefill_failure;
static short retained_area[4];
int32_t aes_vdi_prefill(short parent, VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface,
                        short width, short height, short pen, const short keep[4])
{
    (void)context;
    if (!parent || !surface || width <= 0 || height <= 0) __builtin_trap();
    if (prefill_failure) return ENSMEM;
    prefill_pen = pen;
    __builtin_memcpy(retained_area,keep,sizeof(retained_area));
    return E_OK;
}
void vdi_surface_copy_overlap(VDI_SURFACE *dst, const VDI_SURFACE *src, int16_t dx, int16_t dy)
{
    (void)dst; (void)src; (void)dx; (void)dy;
}
/* Slot zero represents the unbound workstation. */
static struct {
    VDI_SURFACE *surface;
    WORD clip[4];
    int32_t token;
    ULONG owner;
} redraw_stack[17];
static unsigned int redraw_depth;
static int32_t next_token;
static BOOL redraw_begin_failure;
#define redraw_surface (redraw_stack[redraw_depth].surface)
#define redraw_clip (redraw_stack[redraw_depth].clip)

void vdi_context_reset(VDI_RENDER_CONTEXT *context)
{
    (void)context;
    redraw_depth = 0;
}
void vdi_context_revoke_surface(VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface)
{
    unsigned int i;
    (void)context;
    for (i = 1; i <= redraw_depth; i++)
        if (redraw_stack[i].surface == surface) redraw_stack[i].surface = NULL;
}
int32_t vdi_context_begin(VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface,
                          int16_t x, int16_t y, const int16_t clip[4])
{
    (void)context; (void)x; (void)y;
    if (!display_nesting) __builtin_trap();
    if (redraw_begin_failure || !surface || !clip || clip[0] > clip[2] || clip[1] > clip[3])
        return EINVAL;
    if (redraw_depth == 16) return ERANGE;
    redraw_depth++;
    redraw_surface = surface;
    __builtin_memcpy(redraw_clip,clip,sizeof(redraw_clip));
    redraw_stack[redraw_depth].owner = current_tid;
    return redraw_stack[redraw_depth].token = ++next_token;
}
int32_t vdi_context_end(VDI_RENDER_CONTEXT *context, int32_t token)
{
    (void)context;
    if (!redraw_depth || redraw_stack[redraw_depth].token != token ||
        redraw_stack[redraw_depth].owner != current_tid) return EINVAL;
    redraw_depth--;
    return E_OK;
}
BOOL aes_paint_end(AESGLOBAL *global, LONG token)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    if (!app->windows.redraw_scopes || vdi_context_end(app->graphics.render_context,token) != E_OK)
        return FALSE;
    app->windows.redraw_scopes--;
    return TRUE;
}
/* Window lifecycle tests isolate the private paint adapter; pixel and native
 * frame construction contracts run against production code in other suites. */
static BOOL frame_paint_failure;
static ULONG frame_paints;
static BOOL frame_damage_once;
static ULONG frame_paint_ticks;
static char *last_frame_name;
static WORD last_sliders[4];
BOOL aes_frame_prepare(WM_FRAME_STATE *state, UWORD kind, const GRECT *border,
                       char *name, char *info, AESGLOBAL *global)
{
    (void)kind; (void)global;
    if (border->g_w < 5 || border->g_h < 50) return FALSE;
    state->kind = kind; state->wbox = 19; state->hbox = 19;
    state->adjusted_width = 23-(frame_screen_width < 640 ? 1+(frame_screen_height >= 400) : 0);
    state->adjusted_height = 23; state->topped = FALSE; state->colours = NULL;
    state->hslide = state->vslide = 0; state->hslsiz = state->vslsiz = -1;
    state->border = *border; state->name = name; state->info = info;
    return TRUE;
}
BOOL aes_frame_paint(LONG native, const WM_FRAME_STATE *state, AESGLOBAL *global)
{
    (void)native; (void)global;
    if (!state->name || !state->info) return FALSE;
    frame_paints++; last_frame_name = state->name;
    last_sliders[0] = state->hslide; last_sliders[1] = state->vslide;
    last_sliders[2] = state->hslsiz; last_sliders[3] = state->vslsiz;
    menu_ticks += frame_paint_ticks; frame_paint_ticks = 0;
    if (frame_damage_once) { frame_damage_once = FALSE; notice_kind = CUIS_NOTICE_REDRAW; }
    return !frame_paint_failure;
}
BOOL aes_frame_paint_surface(LONG native, const WM_FRAME_STATE *state, WORD object, BOOL selected,
                            AESGLOBAL *global, VDI_SURFACE *surface, const GRECT *viewport)
{
    (void)viewport;
    if (!surface) __builtin_trap();
    control_object = object; control_selection = selected;
    return aes_frame_paint(native,state,global);
}
WORD aes_frame_control(const WM_FRAME_STATE *state, LONG x, LONG y)
{
    WM_SLIDER_GEOMETRY slider;
    WORD object;
    for (object = W_HELEV; object >= W_VELEV; object -= W_HELEV-W_VELEV) {
        if (!wm_slider_geometry(state,object,&slider)) continue;
        if (x >= slider.thumb.g_x && y >= slider.thumb.g_y && x < (LONG)slider.thumb.g_x+slider.thumb.g_w &&
            y < (LONG)slider.thumb.g_y+slider.thumb.g_h) return object;
        if (x >= slider.track.g_x && y >= slider.track.g_y && x < (LONG)slider.track.g_x+slider.track.g_w &&
            y < (LONG)slider.track.g_y+slider.track.g_h) return object-1;
    }

    if (state->kind & (UPARROW|DNARROW|LFARROW|RTARROW)) {
        if (x >= state->border.g_x+state->border.g_w-23) {
            if ((state->kind & UPARROW) && y < state->border.g_y+46) return W_UPARROW;
            if ((state->kind & DNARROW) && y >= state->border.g_y+state->border.g_h-46) return W_DNARROW;
        }
        if (y >= state->border.g_y+state->border.g_h-23) {
            if ((state->kind & LFARROW) && x < state->border.g_x+23) return W_LFARROW;
            if (state->kind & RTARROW) return W_RTARROW;
        }
        return 0;
    }
    if ((state->kind & SIZER) && x >= state->border.g_x+state->border.g_w-20 &&
        x < state->border.g_x+state->border.g_w && y >= state->border.g_y+state->border.g_h-20 &&
        y < state->border.g_y+state->border.g_h) return W_SIZER;
    if (y < state->border.g_y+2 || y >= state->border.g_y+18) return 0;
    if ((state->kind & CLOSER) && x >= state->border.g_x+2 && x < state->border.g_x+18) return W_CLOSER;
    if ((state->kind & FULLER) && x >= state->border.g_x+state->border.g_w-18 && x < state->border.g_x+state->border.g_w-2) return W_FULLER;
    return (state->kind & MOVER) ? W_NAME : 0;
}
BOOL aes_frame_move(LONG native, const WM_FRAME_STATE *state, LONG press_x, LONG press_y, GRECT *out, AESGLOBAL *global, BOOL backed)
{
    LONG event[4], result;
    (void)global; (void)backed; move_calls++;
    for (;;) {
        result = cuis_call6(CUIS_CONTROL_READ,native,(uintptr_t)&event[0],(uintptr_t)&event[1],
            (uintptr_t)&event[2],(uintptr_t)&event[3],0);
        if (result != 1 || (event[2] & ~1L)) return FALSE;
        if (!(event[2] & 1)) return (event[3] & 1) && wm_move_position(&state->border,state->kind,press_x,press_y,
            event[0],event[1],frame_screen_width,frame_screen_height,state->wbox,state->hbox,out);
    }
}
BOOL aes_frame_size(LONG native, const WM_FRAME_STATE *state, LONG press_x, LONG press_y, GRECT *out, AESGLOBAL *global)
{
    LONG event[4], result;
    (void)global; (void)press_x; (void)press_y; size_calls++;
    for (;;) {
        result = cuis_call6(CUIS_CONTROL_READ,native,(uintptr_t)&event[0],(uintptr_t)&event[1],
            (uintptr_t)&event[2],(uintptr_t)&event[3],0);
        if (result != 1 || (event[2] & ~1L)) return FALSE;
        if (!(event[2] & 1)) return (event[3] & 1) && wm_size_position(&state->border,state->kind,
            event[0],event[1],8,16,state->wbox,state->hbox,frame_screen_width,frame_screen_height,out);
    }
}
BOOL aes_frame_slide(LONG native, const WM_FRAME_STATE *state, WORD object, LONG press_x, LONG press_y, GRECT *out, AESGLOBAL *global)
{
    WM_SLIDER_GEOMETRY slider;
    GRECT outline;
    LONG event[4], result;
    WORD value;
    (void)global;
    if (!wm_slider_geometry(state,object,&slider)) return FALSE;
    for (;;) {
        result = cuis_call6(CUIS_CONTROL_READ,native,(uintptr_t)&event[0],(uintptr_t)&event[1],
            (uintptr_t)&event[2],(uintptr_t)&event[3],0);
        if (result != 1 || (event[2] & ~1L)) return FALSE;
        if (!(event[2] & 1)) {
            if (!(event[3] & 1) || !wm_slider_position(&slider,press_x,press_y,event[0],event[1],&value,&outline)) return FALSE;
            out->g_x = value; out->g_y = out->g_w = out->g_h = 0; return TRUE;
        }
    }
}
BOOL aes_frame_control_inside(const WM_FRAME_STATE *state, WORD object, LONG x, LONG y)
{
    /* Model the low-resolution overlap that loses initial tree priority. */
    if (object == W_CLOSER && x == state->border.g_x+22 && y == state->border.g_y+5) return TRUE;
    return aes_frame_control(state,x,y) == object;
}
#include "window_api.c"
static int window_failures(void)
{
    short id, x = 99, y = 99, w = 99, h = 99;
    frame_metrics_failure = TRUE;
    CHECK(wind_calc(WC_WORK,NAME,0,0,100,80,&x,&y,&w,&h) == 0);
    CHECK(x == 99 && y == 99 && w == 99 && h == 99);
    frame_metrics_failure = FALSE;
    CHECK(wind_calc(WC_WORK,NAME|INFO|SIZER,0,0,100,80,&x,&y,&w,&h) == 1);
    CHECK(x == 1 && y == 42 && w == 76 && h == 37);
    frame_screen_width = 320; frame_screen_height = 200;
    CHECK(wind_calc(WC_WORK,NAME|INFO|SIZER,0,0,100,80,&x,&y,&w,&h) == 1);
    CHECK(x == 1 && y == 42 && w == 77 && h == 37);
    CHECK(wind_calc(WC_BORDER,NAME|INFO|SIZER,x,y,w,h,&x,&y,&w,&h) == 1);
    CHECK(x == 0 && y == 0 && w == 100 && h == 80);
    frame_screen_height = 400;
    CHECK(wind_calc(WC_WORK,NAME|INFO|SIZER,0,0,100,80,&x,&y,&w,&h) == 1);
    CHECK(x == 1 && y == 42 && w == 78 && h == 37);
    frame_screen_width = 640;
    window_error_fn = CUIS_WINDOW_CREATE; window_error = ENSMEM;
    CHECK(wind_create(0, 0, 0, 10, 10) == -1);
    window_error = EIMBA;
    CHECK(wind_create(0, 0, 0, 10, 10) == -1 && native_windows[0] == 0);
    window_error_fn = 0;
    window_override_identifier = 32768;
    CHECK(wind_create(0, 0, 0, 10, 10) == -1 && native_windows[0] == 0);
    window_override_identifier = 0;
    id = wind_create(0, 0, 0, 10, 10); CHECK(id > 0);
    prefill_failure = TRUE;
    CHECK(!wind_open(id,1,2,10,20));
    prefill_failure = FALSE;
    window_error_fn = CUIS_WINDOW_SHOW; window_error = EAGAIN;
    CHECK(wind_open(id, 1, 2, 10, 20) == 0);
    CHECK(wind_get(id, WF_CURRXYWH, &x, &y, &w, &h) == 1 && !(x | y | w | h));
    window_error_fn = 0; CHECK(wind_open(id, 1, 2, 10, 20) == 1);
    CHECK(prefill_pen == WHITE && !retained_area[2] && !retained_area[3]);
    CHECK(wind_set(id,WF_COLOR,W_WORK,0x1172,0x1172,0));
    window_error_fn = CUIS_WINDOW_CONFIGURE; window_error = EAGAIN;
    CHECK(wind_set(id, WF_CURRXYWH, 5, 6, 30, 40) == 0);
    CHECK(prefill_pen == RED && retained_area[0] == 1 && retained_area[1] == 1 &&
          retained_area[2] == 9 && retained_area[3] == 19);
    CHECK(wind_get(id, WF_CURRXYWH, &x, &y, &w, &h) == 1 && x == 1 && y == 2 && w == 10 && h == 20);
    window_error_fn = CUIS_WINDOW_HIDE;
    CHECK(wind_close(id) == 0);
    window_error_fn = CUIS_WINDOW_DESTROY;
    CHECK(wind_delete(id) == 0);
    window_error_fn = 0;
    CHECK(wind_close(id) == 1 && wind_delete(id) == 1);
    return 0;
}
static int frame_failures(void)
{
    short id, x, y, w, h;
    id = wind_create(NAME|INFO,0,0,200,120);
    CHECK(id > 0 && wind_set_str(id,WF_NAME,"Original") == 1);
    frame_paint_failure = TRUE;
    CHECK(wind_open(id,10,20,100,80) == 0 && wind_close(id) == 0);
    CHECK(wind_get(id,WF_CURRXYWH,&x,&y,&w,&h) == 1 && !(x|y|w|h));
    frame_paint_failure = FALSE;
    CHECK(wind_open(id,10,20,100,80) == 1);
    frame_paint_failure = TRUE;
    CHECK(wind_set(id,WF_CURRXYWH,30,40,120,100) == 0);
    CHECK(wind_get(id,WF_CURRXYWH,&x,&y,&w,&h) == 1 && x == 10 && y == 20 && w == 100 && h == 80);
    CHECK(wind_set_str(id,WF_NAME,"Replacement") == 0 && last_frame_name[0] == 'O');
    frame_paint_failure = FALSE;
    CHECK(wind_close(id) == 1 && wind_delete(id) == 1);
    return 0;
}
#pragma push_macro("mt_evnt_multi")
#pragma push_macro("mt_appl_read")
#undef mt_evnt_multi
#undef mt_appl_read
static int native_wait_checks(void)
{
    struct EVNT_MULTI_OPTS options = {0};
    struct EVNT_MULTI_OUTPUT output;
    PTOS_POLLFD descriptor = {123,PTOS_POLLIN,0};
    short id, message[8];
    LONG result;

    options.fds = &descriptor;
    options.fd_count = 1;
    fail_memory = TRUE;
    result = mt_evnt_multi(MU_IO,&options,&output,&aes_global);
    fail_memory = FALSE;
    CHECK(result == ENSMEM);

    id = wind_create(NAME|INFO,0,0,200,120);
    CHECK(id > 0 && wind_open(id,10,20,100,80) == 1);
    notice_native = native_windows[id-1];
    notice_id = id;
    notice_on_wait = CUIS_NOTICE_REDRAW;
    model_native_mailbox = TRUE;
    result = mt_evnt_multi(MU_MESAG|MU_TIMER,&options,&output,&aes_global);
    model_native_mailbox = FALSE;
    CHECK(result == (MU_MESAG|MU_TIMER) && output.message.size == 16 && pipe_count == 16);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == WM_REDRAW && message[3] == id);
    CHECK(wind_close(id) == 1 && wind_delete(id) == 1);
    return 0;
}
static int native_lifecycle_display_wait(void)
{
    struct EVNT_MULTI_OPTS options = {0};
    struct EVNT_MULTI_OUTPUT output;
    UBYTE packet[16];

    entry_type = PTOS_ENTRY_ACCESSORY;
    registered_items = 0;
    CHECK(appl_init() == 7 && menu_register(7,"One") == 0 && menu_register(7,"Two") == 1);
    lifecycle_test = model_native_mailbox = TRUE;
    lifecycle_work = CUIS_BATCH_REQUEST;
    display_error = EAGAIN;
    CHECK(mt_evnt_multi(MU_MESAG|MU_TIMER,&options,&output,&aes_global) == (MU_MESAG|MU_TIMER) &&
          output.message.name == AC_CLOSE);
    CHECK(mt_appl_read(packet,sizeof(packet),&aes_global) == EAGAIN && pipe_count == 32);
    CHECK(mt_evnt_multi(MU_MESAG|MU_TIMER,&options,&output,&aes_global) == MU_TIMER && pipe_count == 32);
    release_display_on_wait = TRUE;
    CHECK(mt_evnt_multi(MU_MESAG|MU_TIMER,&options,&output,&aes_global) == (MU_MESAG|MU_TIMER) &&
          !release_display_on_wait && output.message.name == AC_CLOSE);
    CHECK(mt_appl_read(packet,sizeof(packet),&aes_global) == sizeof(packet) && pipe_count == 16);
    CHECK(mt_appl_read(packet,sizeof(packet),&aes_global) == sizeof(packet) && !pipe_count);
    lifecycle_test = model_native_mailbox = FALSE;
    CHECK(appl_exit());
    registered_items = 0;
    entry_type = PTOS_ENTRY_PROGRAM;
    return 0;
}
#pragma pop_macro("mt_appl_read")
#pragma pop_macro("mt_evnt_multi")

static int frame_event_checks(void)
{
    short id, message[8], clicks;
    ULONG before;
    id = wind_create(NAME|INFO,0,0,200,120);
    CHECK(id > 0 && wind_open(id,10,20,100,80) == 1);
    notice_native = native_windows[id-1]; notice_id = id;
    notice_only_wakes = 1; notice_on_wait = CUIS_NOTICE_REDRAW;
    menu_ticks = 0; before = wait_calls;
    CHECK(evnt_timer(20) == 1 && wait_calls == before+2 && waited_interval == 5);
    CHECK(!notice_kind && pipe_count == 16 && (waited_mask & CUIS_READY_NOTICE));
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == WM_REDRAW && message[3] == id);
    pipe_count = sizeof(pipe_data); notice_kind = CUIS_NOTICE_REDRAW;
    CHECK(evnt_timer(0) == 1 && !(waited_mask & CUIS_READY_NOTICE) && notice_kind);
    pipe_count = 0; notice_kind = 0;
    notice_on_wait = CUIS_NOTICE_REDRAW; input_ready = CUIS_READY_BUTTON; input_count = 2;
    CHECK(evnt_multi(MU_BUTTON,2,1,1,0,0,0,0,0,0,0,0,0,0,NULL,0,
                     NULL,NULL,NULL,NULL,NULL,&clicks) == MU_BUTTON && clicks == 2);
    CHECK(!(waited_mask & CUIS_READY_NOTICE) && !notice_kind && pipe_count == 16);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == WM_REDRAW);
    input_ready = 0;
    notice_kind = CUIS_NOTICE_REDRAW; display_error = EAGAIN;
    before = frame_paints;
    CHECK(appl_read(APR_NOWAIT,16,message) == 0 && frame_paints == before && notice_kind);
    display_error = 0;
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == WM_REDRAW);
    CHECK(!display_nesting && frame_paints == before+1);
    notice_kind = CUIS_NOTICE_REDRAW; frame_damage_once = TRUE;
    before = frame_paints;
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == WM_REDRAW);
    CHECK(!notice_kind && frame_paints == before+2 && pipe_count == 16);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && !pipe_count);
    pipe_count = sizeof(pipe_data); notice_kind = CUIS_NOTICE_REDRAW;
    frame_paint_failure = TRUE;
    CHECK(appl_read(pid,16,message) == 1 && pipe_count == 48 && notice_kind);
    pipe_count = sizeof(pipe_data);
    CHECK(evnt_mesag(message) == 1 && pipe_count == 48 && notice_kind);
    frame_paint_failure = FALSE; pipe_count = 0;

    /* A lock holder may be blocked writing our full stream. Repainting
     * cannot prevent reads from releasing its backpressure. */
    notice_kind = CUIS_NOTICE_REDRAW; display_error = EAGAIN;
    pipe_count = sizeof(pipe_data); before = display_block_requests;
    CHECK(appl_read(pid,16,message) == 1 && pipe_count == 48 && notice_kind);
    CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,message,0,
                     NULL,NULL,NULL,NULL,NULL,NULL) == (MU_MESAG|MU_TIMER));
    CHECK(pipe_count == 32 && notice_kind && display_block_requests == before);
    pipe_count = 0; release_display_on_wait = TRUE;
    CHECK(appl_read(pid,16,message) == 1 && message[0] == WM_REDRAW);
    CHECK(!notice_kind && !display_error && display_block_requests == before);
    /* Time spent servicing the pre-wait frame must consume the original
     * timer budget, including across the low-31-bit clock wrap. */
    notice_kind = CUIS_NOTICE_REDRAW; menu_ticks = 0; frame_paint_ticks = 10;
    CHECK(evnt_timer(20) == 1 && waited_interval == 0);
    pipe_count = 0; notice_kind = CUIS_NOTICE_REDRAW;
    menu_ticks = 0x7ffffffeUL; frame_paint_ticks = 10;
    CHECK(evnt_timer(20) == 1 && waited_interval == 0);
    pipe_count = 0;
    /* Nested overlays leave damage queued and suppress notice readiness
     * in both pre- and post-wait pumps until the outer scope ends. */
    CHECK(aes_frames_suspend(&aes_global) && aes_frames_suspend(&aes_global));
    notice_kind = CUIS_NOTICE_REDRAW; before = frame_paints;
    CHECK(evnt_timer(0) == 1 && notice_kind && frame_paints == before);
    CHECK(!(waited_mask & (CUIS_READY_NOTICE|CUIS_READY_DISPLAY)));
    CHECK(appl_read(APR_NOWAIT,16,message) == 0 && notice_kind);
    aes_frames_resume(&aes_global);
    CHECK(evnt_timer(0) == 1 && notice_kind && frame_paints == before);
    aes_frames_resume(&aes_global);
    CHECK(evnt_timer(0) == 1 && !notice_kind && frame_paints == before+1);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == WM_REDRAW);
    CHECK(wind_close(id) == 1 && wind_delete(id) == 1);
    return 0;
}
static int control_api_checks(void)
{
    short id, other, message[8], x,y,w,h;
    ULONG before;
    id = wind_create(NAME|CLOSER|FULLER,0,0,200,140);
    CHECK(id > 0 && wind_open(id,20,30,200,140) == 1);
    control_target = native_windows[id-1]; control_at = control_count = 0;
    control_event(42,35,1,1); control_event(42,35,0,1);
    CHECK(evnt_timer(0) == 1 && !pipe_count && !control_selection);
    control_event(25,35,1,1); control_event(42,35,1,0);
    CHECK(evnt_timer(0) == 1 && control_selection);
    control_event(42,35,0,1);
    CHECK(evnt_mesag(message) == 1 && message[0] == WM_CLOSED);
    control_at = control_count = 0;
    control_event(25,35,1,1);
    CHECK(evnt_timer(0) == 1 && control_selection && control_object == W_CLOSER && !pipe_count);
    control_event(60,75,1,0);
    CHECK(evnt_timer(0) == 1 && !control_selection && !pipe_count);
    control_event(25,35,1,0);
    CHECK(evnt_timer(0) == 1 && control_selection);
    control_event(25,35,0,1);
    CHECK(evnt_mesag(message) == 1 && message[0] == WM_CLOSED && message[3] == id);
    CHECK(message[1] == 0 && message[2] == 0 && message[4] == 20 && message[5] == 30 &&
          message[6] == 200 && message[7] == 140 && !control_selection);
    CHECK(wind_get(id,WF_CURRXYWH,&x,&y,&w,&h) == 1 && x == 20 && y == 30 && w == 200 && h == 140);
    control_at = control_count = 0;
    control_event(210,35,1,1); control_event(210,35,0,1);
    CHECK(evnt_mesag(message) == 1 && message[0] == WM_FULLED && message[3] == id);
    CHECK(wind_get(id,WF_CURRXYWH,&x,&y,&w,&h) == 1 && w == 200 && h == 140);
    control_event(25,35,1,1); control_event(60,75,0,1);
    CHECK(evnt_timer(0) == 1 && !pipe_count && !control_selection);
    control_event(25,35,3,3); control_event(25,35,0,3);
    CHECK(evnt_timer(0) == 1 && !pipe_count);
    control_event(25,35,1,1);
    CHECK(evnt_timer(0) == 1 && control_selection);
    control_read_error = ERANGE;
    control_event(25,35,0,1);
    CHECK(evnt_timer(0) == 1 && !pipe_count && !control_selection);
    /* Full self-stream: retain the completed message while reads drain it. */
    control_at = control_count = 0;
    control_event(210,35,1,1); control_event(210,35,0,1);
    pipe_count = sizeof(pipe_data);
    CHECK(appl_read(pid,16,message) == 1 && pipe_count == 48);
    CHECK(wind_set(id,WF_CURRXYWH,30,40,210,150) == 1);
    CHECK(appl_read(pid,16,message) == 1 && pipe_count == 48);
    CHECK(evnt_mesag(message) == 1 && evnt_mesag(message) == 1 && evnt_mesag(message) == 1);
    CHECK(message[0] == WM_FULLED && !pipe_count && message[4] == 20 && message[5] == 30 &&
          message[6] == 200 && message[7] == 140);
    CHECK(wind_set(id,WF_CURRXYWH,20,30,200,140) == 1);
    /* A selector refresh queues a framed redraw even when its own pipe is full. */
    WORD redraw_backlog[16];
    pipe_count = sizeof(pipe_data);
    aes_request_window_redraw(id,&aes_global);
    CHECK(pipe_count == sizeof(pipe_data) && !pipe_block);
    CHECK(appl_read(pid,32,redraw_backlog) == 1 && appl_read(pid,32,redraw_backlog) == 1);
    CHECK(evnt_mesag(message) == 1 && message[0] == WM_REDRAW && message[1] == pid &&
          message[3] == id && message[6] > 0 && message[7] > 0 && !pipe_count);
    /* Queue scope includes title-only, kind-zero and hidden live handles. */
    other = wind_create(NAME,0,0,200,140);
    CHECK(other > 0 && wind_open(other,20,30,200,140) == 1);
    control_target = native_windows[other-1]; control_at = control_count = 0;
    control_event(25,35,1,1); control_event(25,35,0,1);
    CHECK(evnt_timer(0) == 1 && control_at == control_count && !pipe_count);
    CHECK(wind_close(other) == 1);
    control_read_error = ERANGE;
    CHECK(evnt_timer(0) == 1 && !control_read_error && !pipe_count);
    CHECK(wind_delete(other) == 1);
    other = wind_create(0,0,0,200,140);
    CHECK(other > 0 && wind_open(other,20,30,200,140) == 1);
    control_target = native_windows[other-1]; control_at = control_count = 0;
    control_event(20,30,1,1); control_event(20,30,0,1);
    CHECK(appl_read(APR_NOWAIT,16,message) == 0 && control_at == control_count);
    CHECK(wind_close(other) == 1 && wind_delete(other) == 1);
    control_target = native_windows[id-1];
    /* Busy display preserves stream progress; overlays postpone all controls. */
    control_at = control_count = 0;
    control_event(25,35,1,1); control_event(25,35,0,1);
    display_error = EAGAIN; pipe_count = 16; before = control_at;
    CHECK(evnt_mesag(message) == 1 && control_at == before);
    display_error = 0;
    CHECK(aes_frames_suspend(&aes_global));
    CHECK(evnt_timer(0) == 1 && control_at == before && !(waited_mask & CUIS_READY_CONTROL));
    aes_frames_resume(&aes_global);
    CHECK(evnt_mesag(message) == 1 && message[0] == WM_CLOSED);
    control_at = control_count = 0;
    control_event(25,35,1,1); control_event(25,35,0,1);
    frame_paint_failure = TRUE;
    CHECK(evnt_timer(0) == 1 && !pipe_count);
    frame_paint_failure = FALSE;
    control_at = control_count = 0; control_event(25,35,1,1);
    CHECK(evnt_timer(0) == 1 && control_selection);
    control_event(25,35,0,1); frame_paint_failure = TRUE;
    CHECK(evnt_mesag(message) == 1 && message[0] == WM_CLOSED);
    frame_paint_failure = FALSE;
    control_at = control_count = 0;
    control_event(25,35,1,1); control_event(25,35,0,1);
    pipe_count = sizeof(pipe_data);
    CHECK(appl_read(pid,16,message) == 1 && pipe_count == 48);
    CHECK(wind_close(id) == 1);
    CHECK(appl_read(pid,16,message) == 1 && pipe_count == 48);
    CHECK(evnt_mesag(message) == 1 && evnt_mesag(message) == 1 && evnt_mesag(message) == 1);
    CHECK(message[0] == WM_CLOSED && message[4] == 20 && message[5] == 30 && message[6] == 200 && message[7] == 140);
    CHECK(wind_delete(id) == 1);
    control_target = 0; control_at = control_count = 0;
    return 0;
}

static int move_api_checks(void)
{
    short id, message[8], x,y,w,h;
    ULONG before;
    id = wind_create(NAME|MOVER,0,0,200,140);
    CHECK(id > 0 && wind_open(id,20,30,200,140) == 1);
    control_target = native_windows[id-1]; control_at = control_count = 0;
    before = move_calls;
    control_event(80,35,1,1); pipe_count = 16;
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && !pipe_count && control_at == 1 && move_calls == before);
    CHECK(appl_read(APR_NOWAIT,16,message) == 0 && control_at == 1 && move_calls == before);
    CHECK(evnt_timer(0) == 1 && move_calls == before);
    control_event(180,85,0,1);
    CHECK(evnt_mesag(message) == 1 && message[0] == WM_MOVED && message[4] == 120 && message[5] == 80);
    control_at = control_count = 0;
    state_values[2] = 0;
    control_event(80,35,1,1); control_event(180,85,0,1);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == WM_MOVED && message[4] == 120 && message[5] == 80);
    CHECK(move_calls == before+1); /* Polling completion never calls the blocking tracker. */
    state_values[2] = 2; control_at = control_count = 0;
    control_event(80,35,1,1); control_event(140,65,1,0); control_event(180,85,0,1);
    CHECK(evnt_mesag(message) == 1 && message[0] == WM_MOVED && message[3] == id);
    CHECK(message[4] == 120 && message[5] == 80 && message[6] == 200 && message[7] == 140);
    CHECK(wind_get(id,WF_CURRXYWH,&x,&y,&w,&h) == 1 && x == 20 && y == 30 && w == 200 && h == 140);
    control_at = control_count = 0;
    control_event(80,35,1,1); control_event(-100,-100,0,1);
    CHECK(evnt_mesag(message) == 1 && message[0] == WM_MOVED && message[4] == 0 && message[5] == 19);
    control_event(80,35,1,1); control_event(32767,32767,0,1);
    CHECK(evnt_mesag(message) == 1 && message[4] == frame_screen_width-29 && message[5] == 9879);
    control_at = control_count = 0;
    control_event(80,35,3,3); control_event(180,85,0,3);
    CHECK(evnt_timer(0) == 1 && !pipe_count);
    /* A blocked move request retains the proposed, not current, geometry. */
    control_event(80,35,1,1); control_event(180,85,0,1);
    pipe_count = sizeof(pipe_data);
    CHECK(appl_read(pid,16,message) == 1 && pipe_count == 48);
    CHECK(wind_set(id,WF_CURRXYWH,30,40,220,150) == 1);
    CHECK(appl_read(pid,16,message) == 1 && evnt_mesag(message) == 1 && evnt_mesag(message) == 1 && evnt_mesag(message) == 1);
    CHECK(message[0] == WM_MOVED && message[4] == 120 && message[5] == 80 && message[6] == 200 && message[7] == 140);
    CHECK(wind_close(id) == 1 && wind_delete(id) == 1);
    id = wind_create(MOVER|SIZER,0,30,32758,140);
    CHECK(id > 0 && wind_open(id,0,30,32758,140) == 1);
    control_target = native_windows[id-1];
    for (before = 0; before < 2; before++) {
        control_at = control_count = 0; state_values[2] = before ? 0 : 2;
        control_event(80,35,1,1); control_event(130,35,0,1);
        CHECK((before ? appl_read(APR_NOWAIT,16,message) : evnt_mesag(message)) == 1);
        CHECK(message[0] == WM_MOVED && message[4] == 0 && message[5] == 30 && message[6] == 32758 && message[7] == 140);
        CHECK(wind_set(id,WF_CURRXYWH,message[4],message[5],message[6],message[7]) == 1);
    }
    CHECK(wind_close(id) == 1 && wind_delete(id) == 1);
    control_target = 0; control_at = control_count = 0;
    return 0;
}

static int arrow_api_checks(void)
{
    short id, message[8], batch[16], x,y,w,h;
    WORD actions[] = { WA_UPLINE,WA_DNLINE,WA_LFLINE,WA_RTLINE };
    WORD points[4][2] = { {210,60},{210,150},{30,180},{190,180} };
    ULONG i, before;
    id = wind_create(NAME|UPARROW|DNARROW|LFARROW|RTARROW,0,0,200,160);
    CHECK(id > 0 && wind_open(id,20,30,200,160) == 1);
    control_target = native_windows[id-1]; pipe_count = 0;
    for (i = 0; i < 4; i++) {
        control_at = control_count = 0;
        control_event(points[i][0],points[i][1],1,1);
        CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == WM_ARROWED && message[3] == id && message[4] == actions[i]);
        CHECK(!message[1] && !message[2] && !message[5] && !message[6] && !message[7]);
        CHECK(aes_controls_repeating(&aes_global) && control_selection);
        before = wait_calls;
        CHECK(appl_read(APR_NOWAIT,16,message) == 0 && wait_calls == before);
        /* Selection and original action persist when dragged outside. */
        control_event(300,250,1,0); menu_ticks += 2;
        CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[4] == actions[i] && control_selection);
        /* A due repeat must not overtake a queued release. */
        menu_ticks += 2; control_event(300,250,0,1);
        CHECK(appl_read(APR_NOWAIT,16,message) == 0 && !aes_controls_repeating(&aes_global) && !control_selection);
    }
    /* Blocking reads repeat without pointer motion and let cooperative
     * peers run. Internal wakes never masquerade as the caller's timer. */
    control_at = control_count = 0; control_event(210,60,1,1);
    CHECK(evnt_mesag(message) == 1 && message[4] == WA_UPLINE);
    menu_test = TRUE; before = menu_ticks;
    CHECK(evnt_mesag(message) == 1 && message[4] == WA_UPLINE && menu_ticks >= before+2);
    before = menu_ticks;
    CHECK(evnt_multi(MU_MESAG|MU_BUTTON,2,1,1,0,0,0,0,0,0,0,0,0,0,
        message,0,NULL,NULL,NULL,NULL,NULL,NULL) == MU_MESAG);
    CHECK(message[0] == WM_ARROWED && message[4] == WA_UPLINE && menu_ticks >= before+2);
    CHECK(waited_mask & CUIS_READY_SERVICE);
    before = menu_ticks;
    CHECK(appl_read(pid,32,batch) == 1 && menu_ticks >= before+4);
    CHECK(batch[0] == WM_ARROWED && batch[8] == WM_ARROWED && batch[4] == WA_UPLINE && batch[12] == WA_UPLINE);
    before = menu_ticks;
    CHECK(evnt_timer(40) == 1 && menu_ticks >= before+9);
    CHECK(pipe_count && pipe_count <= sizeof(pipe_data));
    control_event(210,60,0,1);
    while (appl_read(APR_NOWAIT,16,message) == 1) CHECK(message[0] == WM_ARROWED);
    CHECK(!aes_controls_repeating(&aes_global)); menu_test = FALSE;
    control_at = control_count = 0; menu_ticks = 0x7fffffffUL;
    control_event(210,60,1,1);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1);
    menu_ticks += 2;
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[4] == WA_UPLINE);
    control_event(210,60,0,1);
    CHECK(appl_read(APR_NOWAIT,16,message) == 0 && !aes_controls_repeating(&aes_global));
    menu_ticks = 0;
    /* Full streams retain a single pending action and preserve ordinary
     * progress. A later release stops future repeat, not that accepted press. */
    pipe_count = sizeof(pipe_data); control_at = control_count = 0;
    control_event(30,180,1,1);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && pipe_count == 48);
    control_event(30,180,0,1);
    for (i = 0; i < 3; i++) CHECK(appl_read(APR_NOWAIT,16,message) == 1);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == WM_ARROWED && message[4] == WA_LFLINE);
    CHECK(appl_read(APR_NOWAIT,16,message) == 0 && !aes_controls_repeating(&aes_global));
    control_at = control_count = 0; control_event(210,60,1,1);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1);
    control_read_error = ERANGE; menu_ticks += 2;
    CHECK(appl_read(APR_NOWAIT,16,message) == 0 && !aes_controls_repeating(&aes_global));
    control_read_error = 0;
    control_at = control_count = 0; control_event(210,60,1,1);
    frame_paint_failure = TRUE;
    CHECK(appl_read(APR_NOWAIT,16,message) == 0 && !aes_controls_repeating(&aes_global));
    frame_paint_failure = FALSE;
    CHECK(wind_get(id,WF_CURRXYWH,&x,&y,&w,&h) == 1 && x == 20 && y == 30 && w == 200 && h == 160);
    CHECK(wind_close(id) == 1 && wind_delete(id) == 1);
    control_target = 0; control_at = control_count = 0; pipe_count = 0;
    return 0;
}

static int slider_api_checks(void)
{
    short id, message[8], position, n;
    WORD points[4][2] = { {40,177},{180,177},{207,70},{207,150} };
    WORD actions[] = { WA_LFPAGE,WA_RTPAGE,WA_UPPAGE,WA_DNPAGE };
    id = wind_create(NAME|VSLIDE|HSLIDE,0,0,200,160);
    CHECK(id > 0 && wind_set(id,WF_HSLIDE,500,0,0,0) == 1 && wind_set(id,WF_VSLIDE,500,0,0,0) == 1);
    CHECK(wind_open(id,20,30,200,160) == 1 && last_sliders[0] == 500 && last_sliders[1] == 500);
    control_target = native_windows[id-1]; pipe_count = 0;
    for (n = 0; n < 4; n++) {
        control_at = control_count = 0; control_event(points[n][0],points[n][1],1,1);
        CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == WM_ARROWED && message[4] == actions[n] && !control_selection);
        control_event(300,250,1,0); menu_ticks += 2;
        CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[4] == actions[n]);
        control_event(300,250,0,1);
        CHECK(appl_read(APR_NOWAIT,16,message) == 0 && !aes_controls_repeating(&aes_global));
    }
    control_at = control_count = 0;
    control_event(106,177,1,1); control_event(1000,177,0,1);
    CHECK(evnt_mesag(message) == 1 && message[0] == WM_HSLID && message[3] == id && message[4] == 1000);
    CHECK(!message[5] && !message[6] && !message[7]);
    CHECK(wind_get(id,WF_HSLIDE,&position,NULL,NULL,NULL) == 1 && position == 500);
    control_at = control_count = 0;
    control_event(207,108,1,1); control_event(207,0,0,1); state_values[2] = 0;
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == WM_VSLID && message[4] == 0);
    CHECK(wind_get(id,WF_VSLIDE,&position,NULL,NULL,NULL) == 1 && position == 500);
    /* Held polls remain nonblocking; replacing thumb geometry cancels the
     * frozen drag without publishing an obsolete position on release. */
    control_at = control_count = 0; control_event(106,177,1,1); state_values[2] = 1;
    CHECK(appl_read(APR_NOWAIT,16,message) == 0 && control_at == 1);
    CHECK(wind_set(id,WF_HSLIDE,600,0,0,0) == 1);
    control_event(1000,177,0,1); state_values[2] = 0;
    CHECK(appl_read(APR_NOWAIT,16,message) == 0);
    /* Accepted proposals survive stream pressure and subsequent setters. */
    control_at = control_count = 0; control_event(123,177,1,1); control_event(1000,177,0,1);
    pipe_count = sizeof(pipe_data);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && pipe_count == 48);
    CHECK(wind_set(id,WF_HSLIDE,200,0,0,0) == 1);
    for (n = 0; n < 3; n++) CHECK(appl_read(APR_NOWAIT,16,message) == 1);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == WM_HSLID && message[4] == 1000);
    frame_paint_failure = TRUE;
    CHECK(wind_set(id,WF_HSLSIZE,250,0,0,0) == 0);
    frame_paint_failure = FALSE;
    CHECK(wind_get(id,WF_HSLSIZE,&position,NULL,NULL,NULL) == 1 && position == -1);
    CHECK(wind_close(id) == 1 && wind_delete(id) == 1);
    control_target = 0; control_at = control_count = 0; pipe_count = 0;
    return 0;
}

static int size_api_checks(void)
{
    short id, message[8], x,y,w,h;
    ULONG before;
    id = wind_create(NAME|CLOSER|FULLER|MOVER|SIZER,0,0,200,140);
    CHECK(id > 0 && wind_open(id,20,30,200,140) == 1);
    control_target = native_windows[id-1]; control_at = control_count = 0;
    control_event(210,160,1,1); control_event(240,185,1,0); control_event(260,200,0,1);
    CHECK(evnt_mesag(message) == 1 && message[0] == WM_SIZED && message[3] == id);
    CHECK(message[4] == 20 && message[5] == 30 && message[6] == 241 && message[7] == 171);
    CHECK(wind_get(id,WF_CURRXYWH,&x,&y,&w,&h) == 1 && x == 20 && y == 30 && w == 200 && h == 140);
    control_at = control_count = 0;
    control_event(210,160,1,1); control_event(-100,-100,0,1);
    CHECK(evnt_mesag(message) == 1 && message[6] == 76 && message[7] == 46);
    control_at = control_count = 0; before = size_calls;
    control_event(210,160,1,1); pipe_count = 16;
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && !pipe_count && size_calls == before);
    CHECK(appl_read(APR_NOWAIT,16,message) == 0 && size_calls == before);
    CHECK(evnt_timer(0) == 1 && size_calls == before);
    control_event(260,200,0,1);
    CHECK(evnt_mesag(message) == 1 && message[0] == WM_SIZED && message[6] == 241 && message[7] == 171);
    control_at = control_count = 0; state_values[2] = 0;
    control_event(210,160,1,1); control_event(260,200,0,1);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == WM_SIZED && size_calls == before+1);
    state_values[2] = 2; control_at = control_count = 0;
    control_event(210,160,3,3); control_event(260,200,0,3);
    CHECK(evnt_timer(0) == 1 && !pipe_count);
    control_event(210,160,1,1); control_event(260,200,0,1); pipe_count = sizeof(pipe_data);
    CHECK(appl_read(pid,16,message) == 1 && pipe_count == 48);
    CHECK(wind_set(id,WF_CURRXYWH,30,40,210,150) == 1);
    CHECK(appl_read(pid,16,message) == 1 && evnt_mesag(message) == 1 && evnt_mesag(message) == 1 && evnt_mesag(message) == 1);
    CHECK(message[0] == WM_SIZED && message[4] == 20 && message[5] == 30 && message[6] == 241 && message[7] == 171);
    CHECK(wind_close(id) == 1 && wind_delete(id) == 1);
    control_target = 0; control_at = control_count = 0;
    return 0;
}

static int control_timer_checks(void)
{
    short id;
    ULONG before;
    id = wind_create(0,0,0,100,100);
    CHECK(id > 0 && wind_open(id,20,30,100,100) == 1);
    control_target = native_windows[id-1]; control_at = control_count = 0;
    control_only_wakes = 3; menu_ticks = 0; before = wait_calls;
    CHECK(evnt_timer(20) == 1 && waited_interval == 0 && menu_ticks == 6 && wait_calls == before+3);
    control_only_wakes = 3; menu_ticks = 0x7ffffffeUL; before = wait_calls;
    CHECK(evnt_timer(20) == 1 && waited_interval == 0 && wait_calls == before+3);
    control_only_wakes = 0;
    display_error = EAGAIN;
    CHECK(aes_window_messages(handle,&aes_global) == E_OK && aes_frames_wait_display(&aes_global) && !aes_controls_listening(&aes_global));
    release_display_on_wait = TRUE; display_release_ticks = 6; menu_ticks = 0; before = wait_calls;
    CHECK(evnt_timer(20) == 1 && waited_interval == 0 && wait_calls == before+2 && !display_error);
    CHECK(wind_close(id) == 1 && wind_delete(id) == 1);
    control_target = 0; control_at = control_count = 0;
    return 0;
}

static int display_api_checks(void)
{
    short id, other, x = 99, y, w, h;
    ULONG blocks;
    AES_APP_CONTEXT *app = aes_app_context(&aes_global);
    CHECK(wind_update(END_UPDATE) == 0);
    CHECK(wind_update(END_MCTRL) == 0 && wind_update(-1) == 0);
    CHECK(wind_update(BEG_MCTRL | NO_BLOCK) == 1 && !mouse_block && mouse_nesting == 1);
    CHECK(mt_wind_update(BEG_MCTRL, &aes_global) == 1 && mouse_block == 1 && mouse_nesting == 2);
    CHECK(wind_update(END_MCTRL | NO_BLOCK) == 0 && wind_update(END_UPDATE | NO_BLOCK) == 0);
    CHECK(mouse_nesting == 2 && !display_nesting);
    CHECK(wind_update(END_MCTRL) == 1 && mouse_nesting == 1);
    mouse_error = EAGAIN;
    CHECK(wind_update(BEG_MCTRL | NO_BLOCK) == 0 && mouse_nesting == 1);
    CHECK(wind_update(END_MCTRL) == 0 && mouse_nesting == 1);
    mouse_error = 0;
    CHECK(mt_wind_update(END_MCTRL,&aes_global) == 1 && !mouse_nesting);
    CHECK(wind_update(BEG_UPDATE | NO_BLOCK) == 1 && wind_update(BEG_UPDATE) == 1);
    CHECK(display_nesting == 2);
    id = wind_create(0, 0, 0, 100, 100);
    other = wind_create(0, 0, 0, 100, 100);
    CHECK(id > 0 && other > 0 && display_nesting == 2);
    CHECK(wind_open(id, 0, 0, 20, 20) == 1 && wind_open(other, 0, 0, 20, 20) == 1);
    {
        int32_t fd = mt_appl_private_fd_68k(&aes_global,-1);
        CHECK(fd >= 0 && mt_appl_private_fd_68k(&aes_global,fd) > fd);
    }
    CHECK(display_nesting == 2 && wind_update(END_UPDATE) == 1 && display_nesting == 1);
    region_values[0][0] = 0; region_values[0][1] = 0; region_values[0][2] = 1; region_values[0][3] = 20;
    region_values[1][0] = 0; region_values[1][1] = 0; region_values[1][2] = 10; region_values[1][3] = 10;
    region_values[2][0] = 10; region_values[2][1] = 0; region_values[2][2] = 10; region_values[2][3] = 20;
    region_count = 3;
    CHECK(wind_get(id, WF_FIRSTXYWH, &x, &y, &w, &h) == 1 && x == 1 && y == 1 && w == 9 && h == 9);
    CHECK(wind_get(other, WF_FIRSTXYWH, &x, &y, &w, &h) == 1 && x == 1);
    /* Another region consumer replaces the kernel snapshot. NEXT must
     * still use the original caller-owned rectangles without transport. */
    region_alloc_failure = TRUE; x = 99;
    CHECK(wind_get(id, WF_FIRSTXYWH, &x, &y, &w, &h) == 0 && x == 99);
    region_alloc_failure = FALSE;
    region_error = EIMBA;
    CHECK(wind_get(id, WF_NEXTXYWH, &x, &y, &w, &h) == 1 && x == 10 && y == 1 && w == 9 && h == 18);
    CHECK(wind_get(other, WF_NEXTXYWH, &x, &y, &w, &h) == 1 && x == 10);
    CHECK(wind_get(id, WF_NEXTXYWH, &x, &y, &w, &h) == 1 && !w && !h);
    CHECK(wind_get(id, WF_NEXTXYWH, &x, &y, &w, &h) == 1 && !w && !h);
    region_error = 0;
    CHECK(wind_get(id, WF_FIRSTXYWH, &x, &y, &w, &h) == 1 && x == 1);
    CHECK(wind_update(END_UPDATE) == 1 && !display_nesting);
    CHECK(wind_get(id,WF_FIRSTXYWH,&x,&y,&w,&h) && !display_nesting);
    app->graphics.mouse_depth = 1;
    CHECK(wind_get(id,WF_FIRSTXYWH,&x,&y,&w,&h) && !display_nesting);
    aes_global.ap_4resv = CLASSIC_CONTEXT_TAG;
    CHECK(wind_get(id,WF_WORKXYWH,&x,&y,&w,&h) && !display_nesting);
    display_error = EACCDN;
    x = y = w = h = 99;
    CHECK(!wind_get(id,WF_FIRSTXYWH,&x,&y,&w,&h) && x == 99 && y == 99 && w == 99 && h == 99);
    CHECK(!display_nesting && !app->windows.legacy_redraw && !app->windows.redraw_scopes);
    display_error = EAGAIN;
    release_display_on_block = TRUE;
    blocks = display_block_requests;
    CHECK(wind_get(id,WF_FIRSTXYWH,&x,&y,&w,&h) && display_nesting == 1 &&
          app->windows.legacy_redraw && app->windows.redraw_scopes == 1);
    CHECK(display_block_requests == blocks+1 && !release_display_on_block && x == 1 && w == 9);
    CHECK(wind_update(BEG_UPDATE) == 1 && display_nesting == 2);
    app->graphics.mouse_depth = 0;
    CHECK(aes_end_legacy_redraw(&aes_global) && display_nesting == 2);
    CHECK(wind_update(END_UPDATE) == 1 && !display_nesting && !app->windows.redraw_scopes);
    app->graphics.mouse_depth = 1;
    CHECK(wind_get(id,WF_FIRSTXYWH,&x,&y,&w,&h) && display_nesting == 1);
    current_tid = 2;
    display_error = EACCDN;
    blocks = display_block_requests;
    x = y = w = h = 99;
    CHECK(!wind_get(id,WF_FIRSTXYWH,&x,&y,&w,&h) && x == 99 && y == 99 && w == 99 && h == 99);
    CHECK(display_block_requests == blocks+1 && display_nesting == 1 &&
          app->windows.redraw_owner_tid == 1 && app->windows.redraw_scopes == 1);
    /* Retiring the owner releases the kernel grant while its AES scopes remain. */
    display_nesting = 0;
    display_error = 0;
    CHECK(wind_get(id,WF_FIRSTXYWH,&x,&y,&w,&h) && x == 1 && w == 9);
    CHECK(display_block_requests == blocks+2 && display_nesting == 1 &&
          app->windows.redraw_owner_tid == current_tid && app->windows.update_depth == 1 &&
          app->windows.legacy_redraw && app->windows.redraw_scopes == 1 && app->windows.redraw_tokens[0]);
    CHECK(aes_end_legacy_redraw(&aes_global) && !display_nesting && !app->windows.legacy_redraw);
    current_tid = 1;
    app->graphics.mouse_depth = 0;
    aes_global.ap_4resv = 0;
    CHECK(wind_delete(id) == 1 && wind_delete(other) == 1 && !display_nesting);
    display_error = EAGAIN;
    CHECK(wind_update(BEG_UPDATE | NO_BLOCK) == 0 && wind_create(0, 0, 0, 20, 20) == -1);
    display_error = 0; region_count = 0;
    return 0;
}
static int classic_message_redraw_checks(void)
{
    AES_APP_CONTEXT *app = aes_app_context(&aes_global);
    WORD id, other, message[8] = {WM_REDRAW,0,0,0,9,20,8,7};
    WORD received[8] = {0};
    VDI_SURFACE *other_surface;
    GRECT work;
    AES_WINDOW_SCOPE scope;
    const LONG previous_at = window_at_result;
    ULONG blocks, waits;
    LONG retained;
    WORD saved_clip[4];
    WORD scroll[8] = {WM_VSLID,0,0,0,500};

    id = wind_create(0,0,0,100,100);
    other = wind_create(0,0,0,100,100);
    CHECK(id > 0 && other > 0 && wind_open(id,10,20,30,40) && wind_open(other,8,18,30,40));
    message[3] = id;
    aes_global.ap_4resv = CLASSIC_CONTEXT_TAG;

    region_values[0][0] = 10; region_values[0][1] = 20;
    region_values[0][2] = 30; region_values[0][3] = 40;
    region_count = 1;
    CHECK(wind_update(BEG_UPDATE) && wind_get(other,WF_FIRSTXYWH,NULL,NULL,NULL,NULL));
    other_surface = redraw_surface;
    retained = app->windows.classic_target;
    __builtin_memcpy(saved_clip,redraw_clip,sizeof(saved_clip));
    CHECK(retained && redraw_depth == 1);
    CHECK(wind_update(BEG_UPDATE) && wind_get(id,WF_FIRSTXYWH,NULL,NULL,NULL,NULL));
    CHECK(redraw_depth == 2 && redraw_surface != other_surface &&
          redraw_stack[redraw_depth].token != retained &&
          __builtin_memcmp(saved_clip,redraw_clip,sizeof(saved_clip)));
    CHECK(wind_update(END_UPDATE) && redraw_depth == 1 && redraw_surface == other_surface &&
          redraw_stack[redraw_depth].token == retained &&
          !__builtin_memcmp(saved_clip,redraw_clip,sizeof(saved_clip)));
    scroll[3] = id;
    CHECK(aes_begin_message_redraw(scroll,&aes_global) && redraw_surface == other_surface);
    aes_begin_message_redraw(message,&aes_global);
    CHECK(display_nesting == 1 && app->windows.redraw_scopes == 1 &&
          !app->windows.legacy_redraw && redraw_surface == other_surface);
    CHECK(wind_update(END_UPDATE) && !display_nesting && redraw_depth == 1 && redraw_surface == other_surface);

    /* QED scrolls the work area before BEG_UPDATE, then redraws the strip.
     * Message selection must also work without a subsequent region query. */
    CHECK(aes_begin_message_redraw(scroll,&aes_global) && redraw_surface != other_surface &&
          redraw_clip[0] == 11 && redraw_clip[1] == 21 && redraw_clip[2] == 38 && redraw_clip[3] == 58);
    scroll[0] = WM_HSLID;
    scroll[3] = other;
    CHECK(aes_begin_message_redraw(scroll,&aes_global) && redraw_surface == other_surface);
    scroll[0] = WM_ARROWED;
    scroll[3] = id;
    CHECK(aes_begin_message_redraw(scroll,&aes_global) && redraw_surface != other_surface);
    CHECK(!display_nesting && !app->windows.redraw_scopes && redraw_depth == 1);
    CHECK(wind_get(other,WF_FIRSTXYWH,NULL,NULL,NULL,NULL) && redraw_surface == other_surface);
    CHECK(wind_get(other,WF_NEXTXYWH,NULL,NULL,NULL,NULL) && redraw_depth == 1 && redraw_surface == other_surface);
    CHECK(!display_nesting && !app->windows.redraw_scopes && app->windows.classic_target);
    /* An unbound redraw for id must never reach the overlapping other window. */
    display_error = EACCDN;
    CHECK(aes_begin_message_redraw(message,&aes_global));
    CHECK(!redraw_surface && !redraw_depth && !app->windows.classic_target && !display_nesting);
    display_error = 0;
    CHECK(wind_get(other,WF_FIRSTXYWH,NULL,NULL,NULL,NULL) && redraw_surface == other_surface);
    app->prg_message_redraw = TRUE;
    display_error = EAGAIN;
    CHECK(!aes_begin_message_redraw(message,&aes_global) && aes_message_redraw_pending(&aes_global));
    CHECK(redraw_surface == other_surface);
    display_error = EACCDN;
    CHECK(aes_retry_message_redraw(received,&aes_global,TRUE) && received[3] == id);
    CHECK(!redraw_surface && !redraw_depth && !app->windows.classic_target && !display_nesting);
    app->prg_message_redraw = FALSE;
    display_error = 0;
    CHECK(wind_get(other,WF_FIRSTXYWH,NULL,NULL,NULL,NULL) && redraw_surface == other_surface);
    display_error = EAGAIN;
    CHECK(aes_begin_message_redraw(scroll,&aes_global) && !redraw_depth);
    CHECK(!wind_get(id,WF_FIRSTXYWH,NULL,NULL,NULL,NULL) && !display_nesting);
    display_error = 0;
    region_count = 0;

    window_at_result = other;
    CHECK(wind_get(id,WF_WORKXYWH,&work.g_x,&work.g_y,&work.g_w,&work.g_h));
    const GRECT screen = {0,0,640,400};
    CHECK(aes_classic_draw_begin(&aes_global,&screen,work.g_x,work.g_y,&scope) &&
          redraw_surface != other_surface && redraw_clip[0] == work.g_x && redraw_clip[1] == work.g_y &&
          redraw_clip[2] == work.g_x+work.g_w-1 && redraw_clip[3] == work.g_y+work.g_h-1);
    CHECK(mt_wind_draw_end(&scope,&aes_global) && !display_nesting);
    window_at_result = previous_at;

    CHECK(!app->graphics.mouse_depth);
    aes_begin_message_redraw(message,&aes_global);
    CHECK(display_nesting == 1 && app->windows.legacy_redraw &&
          app->windows.redraw_scopes == 1 && redraw_surface != other_surface);
    CHECK(redraw_clip[0] == 11 && redraw_clip[1] == 21 && redraw_clip[2] == 16 && redraw_clip[3] == 26);
    CHECK(appl_read(APR_NOWAIT,16,received) == 0 && display_nesting == 1);
    CHECK(appl_read(aes_global.ap_id,0,NULL) == 1 && display_nesting == 1);
    waits = wait_calls;
    wait_error = EAGAIN;
    CHECK(appl_read(aes_global.ap_id,16,received) == 0 && wait_calls == waits+1);
    CHECK(!display_nesting && !app->windows.redraw_scopes);
    wait_error = 0;

    /* A full stream starts with a redraw, followed by ordinary messages.
     * The grant owner can need 32 bytes of stream space before releasing it. */
    app->prg_message_redraw = TRUE;
    CHECK(appl_write(aes_global.ap_id,16,message));
    received[0] = 123;
    while (pipe_count < sizeof(pipe_data)) CHECK(appl_write(aes_global.ap_id,16,received));
    display_error = EAGAIN;
    blocks = display_block_requests;
    CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,received,0,
                     NULL,NULL,NULL,NULL,NULL,NULL) == MU_TIMER && pipe_count == 48 &&
          received[0] == 123 && aes_message_redraw_pending(&aes_global));
    CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,received,0,
                     NULL,NULL,NULL,NULL,NULL,NULL) == (MU_MESAG|MU_TIMER) &&
          received[0] == 123 && pipe_count == 32 && !display_nesting);
    while (pipe_count) CHECK(appl_read(APR_NOWAIT,16,received) == 1);
    release_display_on_wait = TRUE;
    CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,received,0,
                     NULL,NULL,NULL,NULL,NULL,NULL) == (MU_MESAG|MU_TIMER) &&
          received[0] == WM_REDRAW && received[3] == id && received[6] == 28 &&
          redraw_surface != other_surface && display_nesting == 1 &&
          display_block_requests == blocks && !aes_message_redraw_pending(&aes_global));
    CHECK(aes_end_legacy_redraw(&aes_global));

    /* An appl_read message receive can claim a deferred redraw even while
     * the display remains busy. Both blocking modes leave the grant alone. */
    {
        const WORD ids[] = {APR_NOWAIT,aes_global.ap_id};
        unsigned int i;

        display_error = EAGAIN;
        for (i = 0; i < sizeof(ids)/sizeof(ids[0]); i++) {
            CHECK(appl_write(aes_global.ap_id,16,message));
            CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,received,0,
                             NULL,NULL,NULL,NULL,NULL,NULL) == MU_TIMER && aes_message_redraw_pending(&aes_global));
            waits = wait_calls;
            CHECK(appl_read(ids[i],16,received) && received[0] == WM_REDRAW && received[3] == id &&
                  wait_calls == waits && !display_nesting && !aes_message_redraw_pending(&aes_global));
        }
        display_error = 0;
    }

    /* A redraw header and its extension must stay in stream order. */
    {
        WORD extended[16] = {WM_REDRAW,0,16,id,9,20,8,7,123,1,2,3,4,5,6,7};
        WORD following[8] = {WM_TOPPED,0,0,id};

        display_error = EAGAIN;
        CHECK(appl_write(aes_global.ap_id,sizeof(extended),extended));
        CHECK(appl_write(aes_global.ap_id,sizeof(following),following));
        CHECK(evnt_mesag(received) && !__builtin_memcmp(received,extended,sizeof(received)) &&
              !display_nesting && !aes_message_redraw_pending(&aes_global));
        CHECK(appl_read(aes_global.ap_id,received[2],received) &&
              !__builtin_memcmp(received,extended+8,sizeof(received)));
        CHECK(evnt_mesag(received) && !__builtin_memcmp(received,following,sizeof(received)) && !pipe_count);
        display_error = 0;

        /* The payload is opaque even when it looks like a lifecycle packet. */
        extended[8] = AC_CLOSE;
        CHECK(appl_write(aes_global.ap_id,sizeof(extended),extended));
        CHECK(evnt_mesag(received) && display_nesting == 1);
        CHECK(appl_read(aes_global.ap_id,received[2],received) &&
              !__builtin_memcmp(received,extended+8,sizeof(received)) && display_nesting == 1);
        CHECK(aes_end_legacy_redraw(&aes_global));

        CHECK(appl_write(aes_global.ap_id,16,extended));
        CHECK(evnt_mesag(received) && display_nesting == 1);
        redraw_payload_on_wait = extended+8;
        redraw_display_on_wait = 1;
        CHECK(appl_read(aes_global.ap_id,received[2],received) &&
              !__builtin_memcmp(received,extended+8,sizeof(received)) &&
              !redraw_display_on_wait && display_nesting == 1);
        CHECK(aes_end_legacy_redraw(&aes_global));
    }

    /* A caller already holding mouse control must receive WM_REDRAW
     * without waiting for or acquiring the foreign display grant. */
    CHECK(wind_update(BEG_MCTRL));
    display_error = EAGAIN;
    CHECK(appl_write(aes_global.ap_id,16,message));
    CHECK(evnt_mesag(received) && received[0] == WM_REDRAW && received[3] == id &&
          mouse_nesting == 1 && !display_nesting && !aes_message_redraw_pending(&aes_global));
    CHECK(appl_write(aes_global.ap_id,16,message));
    CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,received,0,
                     NULL,NULL,NULL,NULL,NULL,NULL) == (MU_MESAG|MU_TIMER) &&
          received[0] == WM_REDRAW && !display_nesting && !aes_message_redraw_pending(&aes_global));
    CHECK(wind_update(END_MCTRL));

    /* Mouse control can also be acquired between deferral and retry. */
    CHECK(appl_write(aes_global.ap_id,16,message));
    CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,received,0,
                     NULL,NULL,NULL,NULL,NULL,NULL) == MU_TIMER && aes_message_redraw_pending(&aes_global));
    CHECK(wind_update(BEG_MCTRL));
    CHECK(evnt_multi(MU_MESAG,0,0,0,0,0,0,0,0,0,0,0,0,0,received,0,
                     NULL,NULL,NULL,NULL,NULL,NULL) == MU_MESAG && received[0] == WM_REDRAW &&
          !display_nesting && !aes_message_redraw_pending(&aes_global));
    CHECK(wind_update(END_MCTRL));
    CHECK(display_block_requests == blocks);
    display_error = 0;

    /* Both clip endpoints can exceed signed WORD range even for a valid
     * window and message. The hosted surface stub avoids a huge allocation. */
    CHECK(wind_set(other,WF_CURRXYWH,600,600,32700,32700));
    {
        WORD large[8] = {WM_REDRAW,0,0,other,600,600,32700,32700};
        CHECK(appl_write(aes_global.ap_id,16,large) && evnt_mesag(received));
        CHECK(display_nesting == 1 && redraw_clip[0] == 601 && redraw_clip[1] == 601 &&
              redraw_clip[2] == 32767 && redraw_clip[3] == 32767);
        CHECK(aes_end_legacy_redraw(&aes_global));
        display_error = EAGAIN;
        CHECK(appl_write(aes_global.ap_id,16,large));
        CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,received,0,
                         NULL,NULL,NULL,NULL,NULL,NULL) == MU_TIMER && aes_message_redraw_pending(&aes_global));
        display_error = 0;
        CHECK(evnt_mesag(received) && received[0] == WM_REDRAW && received[3] == other);
        CHECK(display_nesting == 1 && redraw_clip[2] == 32767 && redraw_clip[3] == 32767);
        CHECK(aes_end_legacy_redraw(&aes_global));
    }
    app->prg_message_redraw = FALSE;

    blocks = display_block_requests;
    message[3] = 32767;
    aes_begin_message_redraw(message,&aes_global);
    CHECK(display_block_requests == blocks);
    message[3] = id;
    message[0] = WM_TOPPED;
    aes_begin_message_redraw(message,&aes_global);
    CHECK(display_block_requests == blocks);
    message[0] = WM_REDRAW;
    message[4] = 100;
    aes_begin_message_redraw(message,&aes_global);
    CHECK(!display_nesting && !app->windows.legacy_redraw && !app->windows.redraw_scopes);
    message[4] = 9;
    redraw_begin_failure = TRUE;
    aes_begin_message_redraw(message,&aes_global);
    CHECK(!display_nesting && !app->windows.legacy_redraw && !app->windows.redraw_scopes);
    redraw_begin_failure = FALSE;

    CHECK(wind_close(id));
    blocks = display_block_requests;
    aes_begin_message_redraw(message,&aes_global);
    CHECK(display_block_requests == blocks && !display_nesting);
    aes_global.ap_4resv = 0;
    CHECK(wind_delete(id) && wind_delete(other));
    return 0;
}

static int window_message_checks(void)
{
    short id, message[8], x, y, buttons, mods, key, clicks;
    ULONG before;
    id = wind_create(0, 0, 0, 100, 100);
    CHECK(id > 0 && wind_open(id, 10, 20, 30, 40) == 1);
    notice_native = native_windows[id - 1]; notice_id = id;
    notice_kind = CUIS_NOTICE_REDRAW; publish_failure = ENSMEM;
    CHECK(evnt_mesag(message) == 0 && notice_kind == CUIS_NOTICE_REDRAW && !pipe_count);
    publish_failure = 0; read_error = EIMBA;
    CHECK(evnt_mesag(message) == 0 && !notice_kind && pipe_count == 16);
    read_error = 0;
    CHECK(appl_read(APR_NOWAIT, 16, message) == 1 && message[0] == WM_REDRAW && !message[1] && !message[2]);
    CHECK(message[3] == id && message[4] == 11 && message[5] == 21 && message[6] == 28 && message[7] == 38);
    notice_on_wait = CUIS_NOTICE_ACTIVATE; before = wait_calls;
    CHECK(evnt_multi(MU_MESAG | MU_TIMER, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, message, 0,
                     &x, &y, &buttons, &mods, &key, &clicks) == (MU_MESAG | MU_TIMER));
    CHECK(wait_calls == before + 1 && message[0] == WM_TOPPED && message[3] == id && !message[4]);
    notice_kind = CUIS_NOTICE_REDRAW;
    CHECK(evnt_multi(MU_TIMER, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, NULL, 0,
                     &x, &y, &buttons, &mods, &key, &clicks) == MU_TIMER && notice_kind);
    __builtin_memset(pipe_data, 7, sizeof(pipe_data)); pipe_count = sizeof(pipe_data);
    CHECK(appl_read(APR_NOWAIT, 16, message) == 1 && notice_kind && pipe_count == 48);
    CHECK(appl_read(APR_NOWAIT, 16, message) == 1 && !notice_kind && pipe_count == 48);
    pipe_count = 0;
    CHECK(wind_set(id, WF_TOP, 0, 0, 0, 0) == 1 && wind_set(id, WF_BOTTOM, 0, 0, 0, 0) == 1);
    CHECK(wind_close(id) == 1 && wind_set(id, WF_TOP, 0, 0, 0, 0) == 0 && wind_delete(id) == 1);
    return 0;
}
static int metadata_checks(void)
{
    short a = 91, b = 92, c = 93, d = 94;
    stack_values[0] = 1; stack_values[1] = 32767; stack_values[2] = 2;
    CHECK(wind_get(0, WF_TOP, &a, &b, &c, &d) == 1 && a == 1 && b == 32767 && c == 2 && !d);
    a = 91; b = 92; c = 93; d = 94;
    stack_values[1] = 32768;
    CHECK(wind_get(0, WF_TOP, &a, &b, &c, &d) == 0 && a == 91 && b == 92 && c == 93 && d == 94);
    stack_values[1] = 7; stack_values[0] = 65537;
    CHECK(wind_get(0, WF_BOTTOM, &a, &b, &c, &d) == 0 && a == 91);
    stack_values[0] = -1; stack_values[1] = 1;
    CHECK(wind_get(1, WF_OWNER, &a, &b, &c, &d) == 0 && a == 91);
    stack_values[0] = 7; stack_values[1] = 2;
    CHECK(wind_get(1, WF_OWNER, &a, &b, &c, &d) == 0 && a == 91);
    stack_values[1] = 1; stack_values[3] = 32768;
    CHECK(wind_get(1, WF_OWNER, &a, &b, &c, &d) == 0 && a == 91);
    stack_values[3] = 3;
    CHECK(wind_get(1, WF_OWNER, &a, &b, &c, &d) == 1 && a == 7 && b == 1 && c == 2 && d == 3);
    return 0;
}
#include "window_desktop_api.c"
static int lifecycle_poll_case(BOOL split)
{
    short window, message[8], kind;
    short redraws[16] = {WM_REDRAW,0,0,0,1,2,3,4,WM_REDRAW,0,0,0,5,6,7,8};
    short fresh[8] = {WM_REDRAW,0,0,0,9,10,11,12};
    executable_name = "Poll.PRG"; entry_type = PTOS_ENTRY_ACCESSORY; registered_items = 0;
    CHECK(appl_init() == 7 && menu_register(7,"One") == 0 && menu_register(7,"Two") == 1);
    window = wind_create(0,10,10,100,100);
    CHECK(window > 0 && wind_open(window,10,10,100,100));
    lifecycle_test = TRUE; lifecycle_work = CUIS_BATCH_REQUEST;
    CHECK(aes_lifecycle_messages(&aes_global) == E_OK && pipe_count == 32);
    display_error = EAGAIN;
    CHECK(appl_read(APR_NOWAIT,16,message) == 0 && pipe_count == 32 && !display_nesting);
    CHECK(aes_lifecycle_wait_display(&aes_global) && wind_get(window,WF_KIND,&kind,NULL,NULL,NULL));
    CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,message,0,
                     NULL,NULL,NULL,NULL,NULL,NULL) == MU_TIMER && pipe_count == 32);
    redraws[3] = window;
    if (split) {
        CHECK(appl_write(7,8,redraws) == 1 && appl_write(7,8,redraws + 4) == 1);
        CHECK(appl_write(7,16,redraws + 8) == 1);
    } else CHECK(appl_write(7,sizeof(redraws),redraws) == 1);
    display_error = 0;
    CHECK(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,message,0,
                     NULL,NULL,NULL,NULL,NULL,NULL) == (MU_MESAG|MU_TIMER));
    CHECK(message[0] == AC_CLOSE && !aes_lifecycle_wait_display(&aes_global) && pipe_count == 48);
    CHECK(!wind_get(window,WF_KIND,&kind,NULL,NULL,NULL));
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && message[0] == AC_CLOSE && pipe_count == 32);
    lifecycle_test = FALSE;
    CHECK(wind_create(0,10,10,100,100) == window);
    fresh[3] = window;
    CHECK(appl_write(7,sizeof(fresh),fresh) == 1);
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && !__builtin_memcmp(message,redraws + 8,16));
    CHECK(appl_read(APR_NOWAIT,16,message) == 1 && !__builtin_memcmp(message,fresh,16) && !pipe_count);
    CHECK(wind_delete(window));
    CHECK(appl_exit()); executable_name = "GemTest.Prg"; entry_type = PTOS_ENTRY_PROGRAM;
    return 0;
}
static int buffered_classic_retry(void)
{
    AES_APP_CONTEXT *app;
    WORD first[8] = {123}, filtered[8] = {WM_REDRAW,0,0,1}, last[8] = {124}, message[8];
    ULONG i, waits;

    CHECK(appl_init() == 7);
    CHECK(appl_write(7,sizeof(first),first) && appl_read(APR_NOWAIT,sizeof(message),message));
    app = aes_app_context(&aes_global);
    for (i = 0; i < 2; i++) {
        ULONG offset;

        for (offset = 0; offset < 20 * sizeof(filtered); offset += sizeof(filtered))
            __builtin_memcpy(app->legacy_messages + offset,filtered,sizeof(filtered));
        __builtin_memcpy(app->legacy_messages + offset,last,sizeof(last));
        app->legacy_stale_bytes = offset;
        app->legacy_bytes = offset + sizeof(last);
        waits = wait_calls;
        CHECK(i ? evnt_mesag(message) : appl_read(7,sizeof(message),message));
        CHECK(!__builtin_memcmp(message,last,sizeof(message)) && !app->legacy_bytes && !pipe_count && wait_calls == waits);
    }
    CHECK(appl_exit());
    return 0;
}
static int buffered_reader_owner(void)
{
    WORD packet[16] = {123,0,0,0,0,0,0,0,124}, message[8];

    model_reader_admission = TRUE;
    CHECK(appl_init() == 7 && appl_write(7,sizeof(packet),packet));
    CHECK(appl_read(APR_NOWAIT,sizeof(message),message) && message[0] == 123 && !pipe_count);
    current_tid = 2;
    CHECK(!appl_read(APR_NOWAIT,sizeof(message),message));
    CHECK(!evnt_mesag(message));
    CHECK(!evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,message,0,
                      NULL,NULL,NULL,NULL,NULL,NULL));
    model_reader_tid = 0; /* The original kernel receiver has exited. */
    CHECK(appl_read(APR_NOWAIT,sizeof(message),message) && message[0] == 124);
    CHECK(appl_exit());
    model_reader_admission = FALSE;
    current_tid = 1;
    return 0;
}
static int partial_classic_reads(void)
{
    AES_APP_CONTEXT *app;
    UBYTE packet[64], byte;
    unsigned i;

    for (i = 0; i < sizeof(packet); i++) packet[i] = i;
    CHECK(appl_init() == 7 && appl_write(7,sizeof(packet),packet));
    app = aes_app_context(&aes_global);
    for (i = 0; i < sizeof(packet); i++) {
        CHECK(appl_read(APR_NOWAIT,1,&byte) && byte == i);
        CHECK(app->legacy_bytes == sizeof(packet) - i - 1);
        CHECK(app->legacy_offset == (app->legacy_bytes ? i + 1 : 0));
    }
    CHECK(!pipe_count && appl_exit());
    return 0;
}
/* Distinct user contexts do not share retained window metadata, even when
 * the mocked kernel session is shared as on the current CUIS backend. */
static int window_context_checks(void)
{
    AES_APP_CONTEXT left = {0}, right = {0};
    AESGLOBAL first = {0}, second = {0}, alias = {0};
    short a, b, kind;
    GRECT rect;
    OBJECT tree_a = {NIL,NIL,NIL,G_IBOX,LASTOB,NORMAL,{0},0,0,640,400};
    OBJECT tree_b = {NIL,NIL,NIL,G_IBOX,LASTOB,NORMAL,{0},0,0,640,400};
    OBJECT *tree;
    void *buffer_a, *buffer_b;
    LONG bytes_a, bytes_b;
    ULONG allocations = region_allocations, releases = region_releases;
    left.session = right.session = handle;
    first.ap_id = second.ap_id = alias.ap_id = 7;
    first.ap_3resv = alias.ap_3resv = &left;
    second.ap_3resv = &right;
    live = TRUE;
    pipe_count = notice_kind = publish_failure = 0;
    control_count = control_at = 0;
    a = mt_wind_create(0,0,0,100,80,&first);
    b = mt_wind_create(0,10,20,120,90,&second);
    CHECK(a > 0 && b > 0 && a != b);
    CHECK(mt_wind_get(a,WF_KIND,&kind,NULL,NULL,NULL,&first) == 1 && !kind);
    CHECK(mt_wind_get(a,WF_KIND,&kind,NULL,NULL,NULL,&alias) == 1);
    CHECK(mt_wind_get(a,WF_KIND,&kind,NULL,NULL,NULL,&second) == 0);
    CHECK(mt_wind_get(b,WF_KIND,&kind,NULL,NULL,NULL,&first) == 0);
    CHECK(mt_wind_get(b,WF_KIND,&kind,NULL,NULL,NULL,&second) == 1);
    CHECK(aes_controls_listening(&first) && aes_controls_listening(&second));
    CHECK(aes_frames_suspend(&first) && aes_frames_suspend(&alias));
    CHECK(aes_frames_suspended(&alias) && !aes_frames_suspended(&second));
    aes_frames_resume(&alias);
    CHECK(aes_frames_suspended(&first));
    aes_frames_resume(&first);
    CHECK(!aes_frames_suspended(&alias));
    CHECK(aes_frames_dialog(TRUE,&first) && aes_frames_dialog(TRUE,&second));
    CHECK(aes_frames_dialog(FALSE,&alias));
    CHECK(!aes_frames_suspended(&first) && aes_frames_suspended(&second));
    CHECK(aes_frames_dialog(FALSE,&second) && !aes_frames_suspended(&second));
    display_error = EAGAIN;
    CHECK(aes_window_messages_poll(handle,&first) == E_OK);
    CHECK(aes_frames_wait_display(&alias) && !aes_frames_wait_display(&second));
    display_error = 0;
    CHECK(aes_window_messages_poll(handle,&first) == E_OK && !aes_frames_wait_display(&first));
    notice_kind = CUIS_NOTICE_REDRAW; notice_native = native_windows[a-1]; notice_id = a;
    publish_failure = EAGAIN;
    CHECK(aes_window_messages_poll(handle,&first) == E_OK);
    CHECK(aes_windows_pending(&alias) && !aes_windows_pending(&second));
    notice_kind = publish_failure = 0;
    CHECK(aes_window_messages_poll(handle,&first) == E_OK && !aes_windows_pending(&first));
    CHECK(mt_wind_open(a,0,0,200,160,&first) && mt_wind_open(b,0,0,200,160,&second));
    region_count = 2;
    region_values[0][0] = 1; region_values[0][1] = 2;
    region_values[0][2] = 30; region_values[0][3] = 40;
    region_values[1][0] = 10; region_values[1][1] = 20;
    region_values[1][2] = 20; region_values[1][3] = 30;
    CHECK(mt_wind_get_grect(a,WF_FIRSTXYWH,&rect,&first) && rect.g_x == 1);
    CHECK(mt_wind_get_grect(b,WF_FIRSTXYWH,&rect,&second) && rect.g_x == 1);
    CHECK(mt_wind_get_grect(a,WF_NEXTXYWH,&rect,&alias) && rect.g_x == 10);
    CHECK(mt_wind_get_grect(b,WF_NEXTXYWH,&rect,&second) && rect.g_x == 10);
    CHECK(aes_desktop_set(&tree_a,0,&first) && aes_desktop_registered(&alias));
    CHECK(!aes_desktop_registered(&second) && !aes_frames_registered(&second));
    CHECK(aes_desktop_set(&tree_b,0,&second));
    CHECK(aes_desktop_get(&tree,NULL,&alias) && tree == &tree_a);
    CHECK(aes_desktop_get(&tree,NULL,&second) && tree == &tree_b);
    buffer_a = aes_screen_buffer(&bytes_a,&first);
    buffer_b = aes_screen_buffer(&bytes_b,&second);
    CHECK(buffer_a && buffer_b && buffer_a != buffer_b && bytes_a == bytes_b);
    CHECK(aes_screen_buffer(&bytes_a,&alias) == buffer_a);
    background_regions = TRUE;
    CHECK(aes_desktop_region(TRUE,&rect,&first) && rect.g_x == 1);
    CHECK(aes_desktop_region(TRUE,&rect,&second) && rect.g_x == 1);
    CHECK(aes_desktop_region(FALSE,&rect,&alias) && rect.g_x == 10);
    CHECK(aes_desktop_region(FALSE,&rect,&second) && rect.g_x == 10);
    CHECK(aes_desktop_region(TRUE,&rect,&first) && rect.g_x == 1);
    CHECK(aes_desktop_region(TRUE,&rect,&second) && rect.g_x == 1);
    aes_desktop_reset(&alias);
    CHECK(!aes_desktop_registered(&first) && aes_desktop_registered(&second));
    CHECK(aes_screen_buffer(&bytes_b,&second) == buffer_b);
    CHECK(aes_desktop_region(FALSE,&rect,&second) && rect.g_x == 10);
    CHECK(aes_desktop_get(&tree,NULL,&second) && tree == &tree_b);
    CHECK(mt_wind_close(a,&alias) && mt_wind_delete(a,&alias));
    CHECK(aes_frames_suspend(&first) && aes_frames_suspend(&second));
    aes_windows_reset(&alias);
    CHECK(!aes_frames_suspended(&first) && aes_frames_suspended(&second));
    CHECK(mt_wind_get(b,WF_KIND,&kind,NULL,NULL,NULL,&second));
    aes_frames_resume(&second);
    CHECK(!aes_controls_listening(&first) && aes_controls_listening(&second));
    CHECK(mt_wind_close(b,&second) && mt_wind_delete(b,&second));
    aes_windows_reset(&second); aes_desktop_reset(&second);
    CHECK(region_allocations-allocations == region_releases-releases);
    background_regions = FALSE; background_state = 0;
    live = FALSE;
    return 0;
}

int main(void)
{
    AESGLOBAL other = { 0 };
    short a = 1, b = 2, c = 3, d = 4;
    short message[8] = { 123, 7, 0, 4, 5, 6, 7, 8 }, result[8];
    ULONG count;
    short held;
    /* Generic time remains usable before any GUI endpoint is registered. */
    menu_ticks = 0x80000001UL;
    CHECK(aes_clock_ticks() == 1 && !starts && !live);
    menu_ticks = 0xffffffffUL;
    CHECK(aes_clock_ticks() == 0x7fffffffL && !starts && !live);
    menu_ticks = 0;
    CHECK(gl_apid == -1 && aes_global.ap_id == -1);
    CHECK(wind_find(0,0) == -1 && mt_wind_find(0,0,NULL) == -1 && !window_at_calls);
    CHECK(wind_create(0, 0, 0, 100, 100) == -1 && !window_calls);
    CHECK(wind_get(1, WF_KIND, &a, &b, &c, &d) == 0 && a == 1 && !window_calls);
    CHECK(appl_exit() == 0 && appl_yield() == 0 && evnt_timer(0) == 0);
    CHECK(mt_appl_init(NULL) == -1);
    CHECK(mt_evnt_multi(MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,NULL,0,
                        NULL,NULL,NULL,NULL,NULL,NULL,&aes_global) == 0);
    aes_global.ap_private = 0x12345678L;
    other.ap_private = 0x76543210L;
    pid = 32768; CHECK(appl_init() == -1 && !starts && gl_apid == -1);
    pid = -1; CHECK(appl_init() == -1 && !starts);
    pid = 7; failure = ENSMEM;
    CHECK(appl_init() == -1 && gl_ap_version == 0 && !live);
    failure = 0;
    CHECK(appl_init() == 7 && gl_apid == 7 && _AESapid == 7 && _AESnumapps == -1);
    CHECK(menu_register(8,"Not my identity") == -1 && !registered_items);
    CHECK(mt_menu_register(7,"Null globals",NULL) == -1 && !registered_items);
    CHECK(menu_register(7,NULL) == -1 && menu_register(7,"") == -1);
    CHECK(menu_register(REG_NEWNAME,"RENAMED ") == 0 && !registered_items);
    label_result = EIMBA;
    CHECK(menu_register(REG_NEWNAME,"RENAMED ") == -1);
    label_result = 0;
    for (count = 0; count < 6; count++) CHECK(menu_register(7,"  Accessory") == (short)count);
    CHECK(!__builtin_strcmp(registered_text,"  Accessory"));
    CHECK(menu_register(7,"Full") == -1 && registered_items == 63);
    registered_items = 0;
    CHECK(menu_register(REG_NEWNAME,"GEMTEST ") == 0);
    CHECK(gl_ap_version == aes_global.ap_version && gl_ap_version == 0x0400);
    /* The menu strip is reserved before any application has installed one. */
    CHECK(wind_get(0,WF_WORKXYWH,&a,&b,&c,&d) == 1 && a == 0 && b == 19 && c == 640 && d == 381);
    CHECK(wind_get(0,WF_CURRXYWH,&a,&b,&c,&d) == 1 && a == 0 && b == 0 && c == 640 && d == 400);
    other.ap_3resv = aes_global.ap_3resv; /* Sharing is explicit. */
    CHECK(mt_appl_init(&other) == 7 && other.ap_id == 7 && gl_apid == 7);
    CHECK(aes_global.ap_private == 0x12345678L && other.ap_private == 0x76543210L);
    CHECK(appl_init() == 7 && closes == 0); /* Repeated registration is idempotent. */
    CHECK(mt_appl_private_fd_68k(&aes_global,-1) == MODEL_WAIT_FD);
    window_at_result = 0;
    CHECK(wind_find(-32768,32767) == 0 && window_at_calls == 1);
    CHECK(window_at_x == (UQUAD)(QUAD)-32768 && window_at_y == 32767);
    window_at_result = 32767;
    CHECK(mt_wind_find(32767,-32768,&other) == 32767 && window_at_calls == 2);
    CHECK(window_at_x == 32767 && window_at_y == (UQUAD)(QUAD)-32768);
    window_at_result = 32768;
    CHECK(wind_find(0,0) == -1);
    window_at_result = EACCDN;
    CHECK(wind_find(0,0) == -1);
    window_at_result = EINVAL;
    CHECK(wind_find(0,0) == -1);
    CHECK(appl_yield() == 1 && yields == 1);
    yield_result = EACCDN; CHECK(mt_appl_yield(&other) == 0);
    yield_result = 0;
    CHECK(evnt_timer(0) == 1 && yields == 3 && !delays);
    retire_on_yield = TRUE;
    CHECK(mt_evnt_timer(0, &other) == 0 && yields == 4 && !delays);
    retire_on_yield = FALSE;
    live = TRUE;
    for (reuse_on_yield = REUSE_UNREADY; reuse_on_yield <= REUSE_READABLE; reuse_on_yield++) {
        CHECK(evnt_multi(MU_TIMER|MU_KEYBD,0,0,0,0,0,0,0,0,0,0,0,0,0,
                         NULL,0,NULL,NULL,NULL,NULL,NULL,NULL) == 0);
        CHECK(reused_descriptor == reuse_on_yield && !pending_wait.generation &&
              reused_polls == (ULONG)reuse_on_yield && !reused_blocking_polls && !reused_reads);
        reused_descriptor = REUSE_NONE;
    }
    reuse_on_yield = REUSE_NONE;
    reuse_before_poll = TRUE;
    CHECK(evnt_timer(20) == 0 && reused_polls == 3 && reused_blocking_polls == 1 && !reused_reads);
    reuse_before_poll = FALSE;
    reused_descriptor = REUSE_NONE;
    reuse_after_poll = TRUE;
    CHECK(evnt_timer(20) == 0 && rejected_commits == 1 && !reused_reads && pending_wait.generation == 2);
    pending_wait.generation = 0;
    reuse_after_poll = FALSE;
    reused_descriptor = REUSE_NONE;
    CHECK(mt_evnt_timer(0xffffffffUL, &other) == 1 && interval == 0xffffffffULL);
    count = delays;
    if (sizeof(unsigned long) > 4) CHECK(evnt_timer((unsigned long)(1ULL << 32)) == 0 && delays == count);
    failure = EACCDN; CHECK(evnt_timer(1) == 0); failure = 0;
    CHECK(appl_getinfo(32767, &a, &b, &c, &d) == 0 && !(a | b | c | d));
    CHECK(appl_getinfo(AES_WDIALOG,&a,&b,&c,&d) && a == 12 && !b && !c && !d);
    CHECK(appl_getinfo(AES_PROCESS, &a, &b, &c, &d) == 1 && a == 0 && b == 1 && c == 1 && d == 1);
    CHECK(appl_getinfo(AES_OBJECT, &a, &b, &c, &d) == 1 && a == 1 && b == 1 && c == 0 && d == 0);
    CHECK(appl_getinfo(AES_MESSAGE, &a, &b, &c, &d) == 1 && a == 0x28 && !b && !c && !d);
    CHECK(appl_getinfo(AES_PCGEM, &a, &b, &c, &d) == 1 && a == 0 && b == 0 && c == 0 && d == 1);
    CHECK(appl_getinfo(AES_INQUIRE, &a, &b, &c, &d) == 1 && a == 1 && b == 1 && c == 0 && d == 0);
    CHECK(appl_find(NULL) == 7 && appl_find("gemtest") == 7 && mt_appl_find("GEMTEST ", &other) == 7);
    CHECK(mt_appl_peer_endpoint(7,&other) == handle && mt_appl_peer_endpoint(8,&other) == EFILNF);
    CHECK(mt_appl_peer_endpoint(7,NULL) == EACCDN);
    CHECK(appl_find("missing") == -1 && appl_find((const char *)(uintptr_t)0xffff0007UL) == 7);
    CHECK(appl_find((const char *)(uintptr_t)0xfffe0007UL) == 7);
    CHECK(appl_find((const char *)(uintptr_t)0xffff0008UL) == -1);
    CHECK(appl_read(APR_NOWAIT, 16, result) == 0 && pipe_block == 0);
    CHECK(appl_read(8, 16, result) == 0 && appl_write(8, 16, message) == 0);
    CHECK(appl_write(7, -1, message) == 0 && appl_read(7, -1, result) == 0);
    CHECK(appl_write(7, 0, NULL) == 1 && appl_read(7, 0, NULL) == 1);
    CHECK(mt_appl_write_16(7, 16, message, &other) == 1 && pipe_block == 1);
    CHECK(mt_evnt_mesag_16(result, &other) == 1 && pipe_block == 0);
    CHECK(!__builtin_memcmp(result, message, sizeof(message)));
    CHECK(appl_write(7, 16, message) == 1 && appl_read(APR_NOWAIT, 16, result) == 1 && pipe_block == 0);
    failure = EACCDN;
    CHECK(appl_write(7, 16, message) == 0 && evnt_mesag(result) == 0);
    failure = 0;
    CHECK(child_message_checks() == 0 && event_checks() == 0 && input_api_checks() == 0);
    CHECK(native_wait_checks() == 0 && keyboard_retry_checks() == 0 && extended_keyboard_checks() == 0 &&
          classic_keyboard_checks() == 0 && keyboard_layout_checks() == 0);
    CHECK(gem_window_checks(&other) == 0 && window_failures() == 0 && frame_failures() == 0 && frame_event_checks() == 0 && control_api_checks() == 0 && control_timer_checks() == 0 && move_api_checks() == 0 && arrow_api_checks() == 0 && slider_api_checks() == 0 && size_api_checks() == 0 && display_api_checks() == 0 && window_message_checks() == 0 && metadata_checks() == 0);
    CHECK(classic_message_redraw_checks() == 0);
    CHECK(window_desktop_api_checks(&other) == 0);
    CHECK(mt_appl_getinfo(-1, NULL, NULL, NULL, NULL, &other) == 0);
    held = wind_create(0, 0, 0, 10, 10); CHECK(held > 0);
    resource_resets = graphics_resets = 0;
    close_result = EACCDN;
    CHECK(appl_exit() == 0 && live && gl_apid == 7 && !resource_resets && !graphics_resets);
    CHECK(wind_get(held, WF_KIND, NULL, NULL, NULL, NULL) == 1);
    close_result = 0;
    CHECK(mt_appl_exit(&other) == 1 && !live && closes == 1 && other.ap_id == -1 && resource_resets == 1 && graphics_resets == 1);
    CHECK(gl_apid == 7 && aes_global.ap_id == 7 && gl_ap_version == 0x400);
    CHECK(aes_global.ap_private == 0x12345678L && other.ap_private == 0x76543210L);
    aes_global.ap_3resv = NULL; /* The old default global is a dangling alias. */
    CHECK(appl_init() == 7 && live);
    CHECK(wind_get(held, WF_KIND, NULL, NULL, NULL, NULL) == 0);
    live = FALSE; /* Authoritative kernel teardown invalidates stale library state. */
    CHECK(appl_yield() == 0 && evnt_timer(0) == 0);
    live = TRUE; /* Restore the same live session after the injected query failure. */
    CHECK(appl_exit() == 1 && closes == 2);
    pid = 32767; client_id = 32767;
    CHECK(appl_init() == 32767 && gl_apid == 32767 && appl_exit() == 1 && closes == 3);
    label_result = EACCDN;
    CHECK(mt_appl_init(&other) == -1 && !live && gl_apid == -1 && other.ap_id == -1 && closes == 3);
    {
        char name[9] = { 'u', 'n', 't', 'o', 'u', 'c', 'h', 'e', 'd' };
        short type = -7, found = -7;
        CHECK(appl_search(APP_FIRST,name,&type,&found) == 0 && type == -7 && found == -7);
        label_result = 0; pid = 7; client_id = 7;
        const AES_PRG_LAUNCH classic = {"GemTest.Prg", "", "", 1, FALSE};
        CHECK(mt_appl_init_68k(&other,&classic) == 7);
        CHECK(!mt_appl_getinfo(AES_WDIALOG,&a,&b,&c,&d,&other) && !(a|b|c|d));
        mt_fslx_enable_68k(&other);
        CHECK(mt_appl_getinfo(AES_WDIALOG,&a,&b,&c,&d,&other) && a == 8 && !(b|c|d));
        mt_fnts_enable_68k(&other);
        CHECK(mt_appl_getinfo(AES_WDIALOG,&a,&b,&c,&d,&other) && a == 12 && !(b|c|d));
        aes_app_context(&other)->classic_trees.interrupted = TRUE;
        CHECK(!mt_evnt_prepare_68k(&other) && !mt_evnt_mesag(result,&other) && !mt_evnt_timer(10,&other));
        live = FALSE; /* The worker's kernel endpoint is already retired. */
        close_result = EACCDN;
        CHECK(mt_appl_abandon_68k(&other) == 1 && other.ap_id == -1 && closes == 3);
        close_result = E_OK;
        CHECK(appl_init() == 7);
        CHECK(appl_control(7,APC_INFO,&type) == 1 && type == 0);
        CHECK(appl_control(7,APC_TOP,NULL) == 1);
        peer_state_flags = CUIS_PEER_HAS_SURFACE|CUIS_PEER_HAS_BACKGROUND;
        CHECK(appl_control(-1,APC_INFO,&type) == 1 && type == (APCI_HASMBAR|APCI_HASDESK));
        CHECK(appl_control(8,APC_TOP,NULL) == 0 && appl_control(7,APC_INFO,NULL) == 0);
        CHECK(appl_control(7,APC_HIDE,NULL) == 0 && appl_control(7,APC_MENU,(void *)1) == 0);
        peer_state_flags = 0;
        CHECK(appl_search(APP_FIRST,name,&type,&found) == 1 && found == 7 && type == APP_APPLICATION);
        CHECK(!__builtin_memcmp(name,"GEMTEST ",9));
        CHECK(appl_search(APP_NEXT,name,&type,&found) == 0 && found == 7);
        CHECK(appl_search(APP_DESK,name,&type,&found) == 0);
        CHECK(appl_search(-7,name,&type,&found) == 0 && appl_search(3,name,&type,&found) == 0);
        CHECK(appl_search(APP_FIRST,NULL,&type,&found) == 0);
        CHECK(appl_search(APP_FIRST,name,NULL,NULL) == 1);
        CHECK(menu_register(REG_NEWNAME,"RENAMED ") == 0);
        CHECK(appl_search(APP_FIRST,name,&type,&found) == 1 && !__builtin_memcmp(name,"RENAMED ",9));
        CHECK(appl_find("RENAMED ") == 7 && appl_exit() == 1);
        executable_name = "Clock.ACC";
        CHECK(appl_init() == 7);
        CHECK(appl_search(APP_FIRST,name,&type,&found) == 1 && type == APP_APPLICATION);
        CHECK(appl_exit() == 1);
        entry_type = PTOS_ENTRY_ACCESSORY;
        CHECK(appl_init() == 7);
        CHECK(aes_lifecycle_write(SWM_NEWMSG,NM_APTERM,0,NULL,&aes_global) == 1);
        CHECK(appl_search(APP_FIRST,name,&type,&found) == 1 && type == APP_ACCESSORY && found == 7);
        CHECK(!__builtin_memcmp(name,"CLOCK   ",9));
        CHECK(appl_exit() == 1);
        entry_type = PTOS_ENTRY_PROGRAM;
        executable_name = "GemTest.Prg";
    }
    CHECK(lifecycle_poll_case(FALSE) == 0 && lifecycle_poll_case(TRUE) == 0);
    CHECK(native_lifecycle_display_wait() == 0);
    CHECK(buffered_classic_retry() == 0);
    CHECK(buffered_reader_owner() == 0);
    CHECK(partial_classic_reads() == 0);
    /* Two GUI clients share one PROCESS/PID; normal routes use AES IDs. */
    {
        char name[9];
        short type, found;
        client_id = 42; shared_process_peer = TRUE; pid = 7;
        CHECK(appl_init() == 42 && aes_global.ap_id == 42 && appl_find(NULL) == 42);
        CHECK(appl_find("GEMTEST ") == 42);
        CHECK(appl_find((const char *)(uintptr_t)0xffff0007UL) == 41);
        CHECK(appl_find((const char *)(uintptr_t)0xfffe002aUL) == 7);
        CHECK(appl_find((const char *)(uintptr_t)0xfffe0029UL) == 7);
        CHECK(appl_find((const char *)(uintptr_t)0xffff002aUL) == -1);
        CHECK(appl_search(APP_FIRST,name,&type,&found) == 1 && found == 42);
        CHECK(appl_search(APP_NEXT,name,&type,&found) == 1 && found == 41 &&
              !__builtin_memcmp(name,"SIBLING ",8));
        peer_queries=peer_enumerations=0;
        CHECK(appl_control(41,APC_TOP,NULL) == 1 && active_peer == SIBLING_HANDLE);
        CHECK(peer_queries==1 && peer_enumerations==0);
        peer_queries=peer_enumerations=0;
        last_message_peer = 0;
        CHECK(appl_write(41,16,message) == 1 && last_message_peer == SIBLING_HANDLE);
        CHECK(peer_queries==1 && peer_enumerations==0);
        CHECK(appl_write(7,16,message) == 0 && appl_control(7,APC_TOP,NULL) == 0);
        CHECK(appl_exit() == 1);
        shared_process_peer = FALSE; client_id = 7;
    }
    CHECK(window_context_checks() == 0);
    proc_status_text = "Name:\tFromProc.PRG\nPid:\t7\nIdentity:\t000000050000007b\n";
    CHECK(appl_init() == 7 && appl_find("FROMPROC") == 7 && appl_exit() == 1);
    proc_status_text = "Name:\tIncomplete";
    CHECK(appl_init() == 7 && appl_find("GEMTEST ") == 7 && appl_exit() == 1 && proc_status_closes == 2);
    proc_status_text = NULL;
    return 0;
}

void aes_fslx_reset(AESGLOBAL *global) { (void)global; }
void aes_fnts_reset(AESGLOBAL *global) { (void)global; }

FNT_DIALOG *aes_fnts_window(short id, AESGLOBAL *global) { (void)id; (void)global; return NULL; }
BOOL aes_fnts_window_busy(FNT_DIALOG *selector) { (void)selector; return FALSE; }
void aes_fnts_window_changed(FNT_DIALOG *selector, BOOL open, BOOL deleted)
{ (void)selector; (void)open; (void)deleted; }
void aes_fnts_reset_windows(AESGLOBAL *global) { (void)global; }
