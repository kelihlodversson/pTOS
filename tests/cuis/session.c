/* Exercise CUIS input, ownership and allocation failures. */
#include "emutos.h"
#include "bdosdefs.h"
#define CUIS_HOST_FIXTURE 1
#define CUIS_WINDOW_IDENTIFY 34UL
#define CUIS_WINDOW_OUTSET 37UL
#define CUIS_WINDOW_POLICY 38UL
#define CUIS_WINDOW_CONTENT 55UL
#define CUIS_WINDOW_CORNER 57UL
#include "../../aes/cuis_session.c"

/* Socket delivery and descriptor retirement are exercised by the native
 * GEM boot tests. These fixtures run the independent CUIS provider. */
LONG unix_socket_mailbox_open(ULONG endpoint, UWORD sender, LONG (*prepare)(ULONG),
                              UNIX_MAILBOX_CONSUMED consumed)
{
    (void)endpoint; (void)sender; (void)prepare; (void)consumed;
    return EINVFN;
}
void unix_socket_mailbox_retire(ULONG endpoint) { (void)endpoint; }
void unix_socket_mailbox_thread_exit(ULONG tid) { (void)tid; }
BOOL unix_socket_mailbox_ready(ULONG endpoint) { (void)endpoint; return FALSE; }
BOOL unix_socket_mailbox_head(ULONG endpoint, UQUAD serial, UWORD provenance)
{ (void)endpoint; (void)serial; (void)provenance; return FALSE; }
BOOL unix_socket_mailbox_space(ULONG endpoint, unsigned bytes, unsigned count)
{ (void)endpoint; (void)bytes; (void)count; return FALSE; }
LONG unix_socket_mailbox_batch(ULONG endpoint, UWORD sender, UWORD provenance, ULONG tag,
                               const UBYTE *frames, unsigned length, unsigned count)
{
    (void)endpoint; (void)sender; (void)provenance; (void)tag;
    (void)frames; (void)length; (void)count;
    return EINVFN;
}
LONG unix_socket_mailbox_publish(ULONG endpoint, UWORD sender, UWORD provenance,
                                 const void *data, unsigned length)
{
    (void)endpoint; (void)sender; (void)provenance; (void)data; (void)length;
    return EINVFN;
}
void process_files_close_exact(PD *owner, PROCESS_FD descriptor, UQUAD generation)
{
    (void)owner; (void)descriptor; (void)generation;
}

static WORD displayed_pen(void)
{
    BOOL hidden;
    const MFORM *form = pointer_presentation(&hidden);
    return form ? form->mf_fg : -1;
}

static BOOL displayed_hidden(void)
{
    BOOL hidden;
    (void)pointer_presentation(&hidden);
    return hidden;
}
#if CONF_WITH_CDIS_SURFACES
static BOOL console_scanout_visible = TRUE;
BOOL cdis_console_ready(void) { return TRUE; }
void cdis_console_visible(BOOL visible) { console_scanout_visible = visible; }
void cdis_console_copy_area(UBYTE *screen, ULONG x, ULONG y, ULONG columns, ULONG rows)
{
    SCREEN_MODE_DESC mode;
    ULONG row, column;
    screen_get_current_mode_desc(&mode);
    for (row = y; row < y + rows; row++) {
        ULONG *pixels = (ULONG *)(screen + row * mode.pitch);
        for (column = x; column < x + columns; column++) pixels[column] = 0x00555555;
    }
}
#endif
static BOOL text_console_active;
void vt52_console_mode(BOOL active)
{
    text_console_active = active;
    cdis_console_visible(active);
}
static PD first, second, third, fourth, fifth;
PD *run = &first;
static union {
    CUIS_CLIENT client;
    CUIS_WINDOW window;
    CUIS_RECT clips[CUIS_CLIP_LIMIT];
    UBYTE packet[sizeof(CUIS_PACKET) + CUIS_STREAM_MAX];
} pool[1024];
static UBYTE stream_rings[8][CUIS_STREAM_BYTES * (1 + sizeof(UWORD))] __attribute__((aligned(16)));
static ULONG stream_ring_count;
/* Stream lifetime cases use real allocation/free so ASan observes retirement
 * UAFs, while the older broad fixtures retain their deterministic pool. */
extern void *malloc(__SIZE_TYPE__ size);
extern void free(void *memory);
static BOOL stream_heap_mode, stream_heap_bad, stream_resident_copy;
static struct { void *address; BOOL live; } stream_heap[1024];
static ULONG stream_heap_count;
static void (*stream_operation_hook)(int phase); /* 0 preflight, 1 copyin, 2 copyout */
static void stream_hook(int phase)
{
    if (stream_operation_hook) {
        void (*hook)(int)=stream_operation_hook; stream_operation_hook=NULL; hook(phase);
    }
}
static ULONG allocations, frees;
static void *reuse_allocation;
static BOOL fail_allocation;
static ULONG fail_at_allocation;
static LONG copied[5];
static BOOL fail_copy;
static UQUAD fail_copy_address;
static BOOL input_irqs = TRUE, input_bad_idle;
static ULONG input_ticks, input_sleeps, poll_notifications;
static UBYTE stream_input[32768], stream_output[32768];
static BOOL stream_kill_peer, stream_drain_peer, stream_send_peer;
static ULONG stream_change_after;
static PD *stream_peer;
static LONG stream_peer_handle;
static BOOL release_held_pointer;
static BOOL region_exit_on_output, notice_withdraw_on_copy;
static void (*copy_from_user_hook)(void);
static PD *mouse_release_owner;
static ULONG mouse_release_steps;
static BOOL mouse_release_exit;
static PD *display_release_owner;
static BOOL display_release_exit;
#if CONF_WITH_CDIS_SURFACES
static void (*display_idle_hook)(void);
#endif
UQUAD cuis_input_lock(void)
{
    UQUAD flags = input_irqs ? 0x200 : 0;
    input_irqs = FALSE;
    return flags;
}
void cuis_input_unlock(UQUAD flags) { input_irqs = (flags & 0x200) != 0; }
ULONG cuis_input_ticks(void) { return input_ticks; }
UQUAD fpoll_now(void) { return input_ticks; }
void fpoll_notify(void) { poll_notifications++; }
static ULONG legacy_pointer_calls;
static ULONG input_modifiers;
ULONG cuis_input_modifiers(void) { return input_modifiers; }
void cuis_input_call_pointer(SBYTE *packet) { (void)packet; legacy_pointer_calls++; }
#if CONF_WITH_USER_CALLBACKS
void cuis_input_pointer_callback(PD *owner, UWORD channel, LONG a, LONG b, UQUAD packet)
{
    (void)owner; (void)channel; (void)a; (void)b; (void)packet;
}
#endif

void cuis_input_test_wait(ULONG events) { (void)events; }
static void (*stream_wait_hook)(void);
BOOL ksched_block(BOOL (*ready)(void *), void *argument)
{
    void (*hook)(void) = stream_wait_hook;

    (void)ready;
    (void)argument;
    if (input_irqs) input_bad_idle = TRUE;
    if (!hook) return FALSE;
    stream_wait_hook = NULL;
    hook();
    return TRUE;
}

static ULONG cleanup_depth;
void ksched_cleanup_begin(KSCHED_CLEANUP_SCOPE *scope)
{
    if (scope->active) __builtin_abort();
    scope->active=TRUE; scope->caller=run; scope->depth=++cleanup_depth;
}
void ksched_cleanup_end(KSCHED_CLEANUP_SCOPE *scope)
{
    if (!scope->active || scope->caller!=run || scope->depth!=cleanup_depth) __builtin_abort();
    cleanup_depth--; scope->active=FALSE;
}
static BOOL cancel_pending;
static BOOL cancellation_bad;
static ULONG cancellation_visits;
void ksched_cancel_point(void)
{
    cancellation_visits++;
    if (!input_irqs || cleanup_depth) cancellation_bad=TRUE;
}
static int cancel_on_wait;
BOOL ksched_cancellation_pending(void) { return cancel_pending; }
KSCHED_WAIT_RESULT ksched_wait_cancelable(BOOL (*ready)(void *), void *argument)
{
    (void)ready;
    (void)argument;
    if (input_irqs) input_bad_idle = TRUE;
    if (!cancel_on_wait) return KSCHED_WAIT_UNMANAGED;
    cancel_on_wait--;
    return KSCHED_WAIT_CANCELLED;
}
void cuis_input_idle(void)
{
    if (input_irqs) input_bad_idle = TRUE;
    input_irqs = TRUE;
    input_ticks++;
    input_sleeps++;
    if (stream_change_after && input_sleeps == stream_change_after) {
        PD *saved = run;
        if (stream_kill_peer) cuis_process_exit(stream_peer);
        if (stream_drain_peer) {
            stream_input[0] = 99; /* Modify the sender's input while its write is blocked. */
            run = stream_peer;
            cuis_stream_service(CUIS_STREAM_READ, stream_peer_handle, 0x20000, 16, 0, 0);
            run = saved;
        }
        if (stream_send_peer) {
            run = stream_peer;
            cuis_stream_service(CUIS_STREAM_WRITE, stream_peer_handle, 0x10000, 16, 0, 0);
            run = saved;
        }
        stream_change_after = 0;
    }
    if (release_held_pointer) {
        release_held_pointer = FALSE;
        cuis_pointer_packet((WORD)(210-pointer_x),(WORD)(210-pointer_y),0,NULL,NULL);
    }
    if (mouse_release_owner) {
        PD *saved = run;
        run = mouse_release_owner;
        if (mouse_release_exit) {
            mouse_release_exit = FALSE; mouse_release_owner = NULL;
            cuis_process_exit(run);
        } else {
            cuis_mouse_lock((*find_owner(run))->handle, 0, 0);
            if (!--mouse_release_steps) mouse_release_owner = NULL;
        }
        run = saved;
    }
    if (display_release_owner) {
        PD *saved = run;
        run = display_release_owner;
        display_release_owner = NULL;
        if (display_release_exit) { display_release_exit = FALSE; cuis_process_exit(run); }
        else cuis_display_lock((*find_owner(run))->handle, 0, 0);
        run = saved;
    }
#if CONF_WITH_CDIS_SURFACES
    if (display_idle_hook) display_idle_hook();
#endif
    input_irqs = FALSE;
}
static UWORD display_width = 1024, display_height = 768;
void screen_get_current_mode_desc(SCREEN_MODE_DESC *mode)
{
    *mode = (SCREEN_MODE_DESC){display_width, display_height, (display_width + 2U) * 4U,
          32, SCREEN_LAYOUT_PACKED, SCREEN_COLOR_TRUECOLOR, SCREEN_PIXEL_XRGB8888, 0};
}
BOOL kproc_validate_user_write(UQUAD address, ULONG size)
{
    if (!stream_resident_copy) stream_hook(0);
    if (region_exit_on_output) {
        region_exit_on_output = FALSE;
        cuis_process_exit(run);
        return FALSE;
    }
    if (address >= 0x20000 && address <= 0x28000 && size <= 0x28000 - address) return TRUE;
    return size == sizeof(LONG) && address >= 0x1000 && address <= 0x1010 &&
           !(address & 3);
}
BOOL kproc_copy_to_user(UQUAD address, const void *source, ULONG size)
{
    if (fail_copy || address == fail_copy_address || !kproc_validate_user_write(address, size)) return FALSE;
    if (address >= 0x20000) {
        memcpy(stream_output + (address - 0x20000), source, size); return TRUE;
    }
    copied[(address - 0x1000) / 4] = *(const LONG *)source;
    return TRUE;
}
BOOL kproc_copy_from_user(void *destination, UQUAD address, ULONG size)
{
    if (fail_copy || address < 0x10000 || address > 0x18000 || size > 0x18000 - address) return FALSE;
    if (notice_withdraw_on_copy) {
        CUIS_WINDOW *window;
        UQUAD flags;
        notice_withdraw_on_copy = FALSE;
        if (!input_irqs) input_bad_idle = TRUE;
        flags = cuis_input_lock();
        for (window = (*find_owner(run))->windows; window; window = window->next) window->notices = 0;
        cuis_input_unlock(flags);
    }
    memcpy(destination, stream_input + (address - 0x10000), size);
    if (copy_from_user_hook) {
        void (*hook)(void)=copy_from_user_hook;
        copy_from_user_hook=NULL;
        hook();
    }
    return TRUE;
}
LONG kproc_copy_from_user_checked(void *destination, VADDR address, ULONG size)
{
    return kproc_copy_from_user(destination, address, size) ? E_OK : EIMBA;
}
LONG kproc_copy_to_user_checked(VADDR address, const void *source, ULONG size)
{
    return kproc_copy_to_user(address, source, size) ? E_OK : EIMBA;
}
BOOL kproc_validate_user_range(UQUAD address, ULONG size)
{
    stream_hook(0);
    return !fail_copy && address >= 0x10000 && address <= 0x18000 && size <= 0x18000-address;
}
BOOL kproc_copy_from_user_resident(void *destination, UQUAD address, ULONG size)
{
    BOOL result;
    stream_hook(1); stream_resident_copy=TRUE;
    result=kproc_copy_from_user(destination,address,size);
    stream_resident_copy=FALSE; return result;
}
BOOL kproc_copy_to_user_resident(UQUAD address, const void *source, ULONG size)
{
    BOOL result;
    stream_hook(2); stream_resident_copy=TRUE;
    result=kproc_copy_to_user(address,source,size);
    stream_resident_copy=FALSE; return result;
}

void *kalloc(ULONG bytes)
{
    if (stream_heap_mode) {
        void *p;
        if (!bytes || fail_allocation || (fail_at_allocation && allocations==fail_at_allocation) ||
            stream_heap_count==1024) return NULL;
        p=malloc(bytes);
        if (!p) return NULL;
        memset(p,0xa5,bytes);
        stream_heap[stream_heap_count].address=p; stream_heap[stream_heap_count++].live=TRUE;
        allocations++; return p;
    }
    if (bytes == sizeof(stream_rings[0])) {
        if (fail_allocation || (fail_at_allocation && allocations == fail_at_allocation) || stream_ring_count == 8) return NULL;
        allocations++; return stream_rings[stream_ring_count++];
    }
    if (!bytes || bytes > sizeof(pool[0]) ||
        fail_allocation || (fail_at_allocation && allocations == fail_at_allocation) ||
        allocations == 1024)
        return NULL;
    if (reuse_allocation) {
        void *result=reuse_allocation; reuse_allocation=NULL; allocations++;
        memset(result,0xa5,bytes); return result;
    }
    if (bytes == sizeof(CUIS_CLIENT)) memset(&pool[allocations], 0xa5, bytes);
    return &pool[allocations++];
}
void kfree(void *memory)
{
    if (stream_heap_mode) {
        ULONG i=stream_heap_count;
        while (i) if (stream_heap[--i].address==memory && stream_heap[i].live) {
            stream_heap[i].live=FALSE; free(memory); frees++; return;
        }
        stream_heap_bad=TRUE; return;
    }
    (void)memory; frees++;
}
static ULONG process_references;
KPROC *kproc_retain(PD *pd)
{
    if (!pd) return NULL;
    process_references++; return (KPROC *)pd;
}
void kproc_release(KPROC *process)
{
    if (!process || !process_references) __builtin_abort();
    process_references--;
}
PD *kproc_live_pd(const KPROC *process) { return (PD *)process; }
void panic(const char *message, ...) { __builtin_printf("%s\n",message); __builtin_abort(); }
UQUAD kproc_ref_number(const KPROC *process)
{
    return process == (KPROC *)&first ? 0x100000001ULL : 0x200000001ULL;
}
WORD kproc_pid(PD *pd) { return pd == &first ? 1 : 2; }
#define CHECK(condition) do { if (!(condition)) { __builtin_printf("%s:%d\n", __FILE__, __LINE__); return __LINE__; } } while (0)
#include "endpoint_fixture.h"
#include "observer_wait.c"
#include "windows.c"
#if CONF_WITH_CDIS_SURFACES
#include "composition.c"
#endif
#include "visibility.c"
#include "regions.c"
#include "focus.c"
#include "input.c"
#include "pointer.c"
static LONG test_publish(LONG session, const CUIS_ENDPOINT_METADATA *metadata)
{
    memcpy(stream_input + 128,metadata,sizeof(*metadata));
    return cuis_endpoint_publish(session,0x10080);
}

static LONG test_peer(LONG session, UQUAD key, UQUAD selector, ULONG length)
{
    CUIS_PEER_STATE state;
    LONG result = cuis_peer_service(CUIS_PEER_QUERY,session,key,selector,0x20000,length);

    if (result != E_OK) return result;
    memcpy(&state,stream_output,sizeof(state));
    return (LONG)state.endpoint;
}

static LONG test_surface_install(LONG session, LONG height)
{
    LONG result = cuis_display_lock(session,1,0);

    if (result != E_OK) return result;
    result = cuis_surface_service(CUIS_SURFACE_BEGIN,session,height,0);
    if (result > 0) result = cuis_surface_service(CUIS_SURFACE_END,session,result,1);
    if (cuis_display_lock(session,0,0) != E_OK && result == E_OK) return EACCDN;
    return result;
}

static LONG test_surface_work(LONG session, BOOL success)
{
    LONG result = cuis_display_lock(session,1,0), flags;

    if (result != E_OK) return result;
    flags = cuis_surface_service(CUIS_SURFACE_STATUS,session,CUIS_SURFACE_CLAIM,0);
    if (flags > 0 && (flags & (CUIS_SURFACE_DIRTY | CUIS_SURFACE_POINTER)))
        result = cuis_surface_service(CUIS_SURFACE_STATUS,session,CUIS_SURFACE_SETTLE,success);
    if (cuis_display_lock(session,0,0) != E_OK) return EACCDN;
    return result == E_OK ? flags : result;
}

#include "streams.c"
#include "stream_lifetime.c"
#include "input_state.c"
#include "display.c"
#include "notices.c"
#include "mouse_control.c"
#include "surfaces.c"
#include "controls.c"
#include "pointer_style.c"
#include "window_at.c"
#include "background.c"
#include "receipt_runtime.c"
#include "entries.c"
#include "peers.c"
#include "client_identity.c"
#include "cohorts.c"
#include "input_history.c"

static int cancellation_adapter_checks(void)
{
    LONG a, b;
    run=&first; a=cuis_service(CUIS_SESSION_START,0);
    run=&second; b=cuis_service(CUIS_SESSION_START,0);
    CHECK(a>=0 && b>=0 && input_irqs);
    cancel_pending=TRUE;
    CHECK(cuis_display_lock(b,1,1)==EACCDN && !display_owner && input_irqs);
    CHECK(cuis_mouse_lock(b,1,1)==EACCDN && !mouse_owner && input_irqs);
    cancel_pending=FALSE;
    run=&first; CHECK(cuis_display_lock(a,1,0)==0);
    run=&second; cancel_on_wait=1;
    CHECK(cuis_display_lock(b,1,1)==EACCDN && input_irqs && display_owner->owner==&first);
    run=&first; CHECK(cuis_display_lock(a,0,0)==0);
    CHECK(cuis_mouse_lock(a,1,0)==0);
    run=&second; cancel_on_wait=1;
    CHECK(cuis_mouse_lock(b,1,1)==EACCDN && input_irqs && mouse_owner->owner==&first);
    run=&first; CHECK(cuis_mouse_lock(a,0,0)==0);
    cuis_process_exit(&first); cuis_process_exit(&second);
    CHECK(allocations==frees && !cancel_on_wait && !input_bad_idle && !cancellation_bad);
    next_handle=0; allocations=frees=0;
    return 0;
}

int main(void)
{
    LONG owner, other, reopened;
    int rc;
    rc=observer_wait_checks();
    if (rc) return rc;
    rc=stream_lifetime_checks();
    if (rc) return rc;
    CHECK(!cancellation_bad);
    rc=input_history_checks();
    if (rc) return rc;
    rc=cancellation_adapter_checks();
    if (rc) return rc;
    CHECK(cuis_service(99, ~0ULL) == EINVFN);
    CHECK(cuis_service(CUIS_SESSION_QUERY, 0) == EACCDN);
    CHECK(cuis_service(CUIS_SESSION_END, 0) == EACCDN);
    fail_allocation = TRUE;
    CHECK(cuis_service(CUIS_SESSION_START, 0) == ENSMEM);
    CHECK(!allocations && !cuis_session_count());
    fail_allocation = FALSE;
    CHECK(cuis_service(CUIS_SESSION_START, ~0ULL) == EINVAL);
    owner = cuis_service(CUIS_SESSION_START, 0);
    CHECK(owner == 0 && cuis_session_count() == 1);
    CHECK(cuis_service(CUIS_SESSION_START, 0) == owner && allocations == 1);
    CHECK(cuis_service(CUIS_SESSION_QUERY, 0x100000000ULL | (ULONG)owner) == EINVAL);
    CHECK(cuis_service(CUIS_SESSION_END, 0x100000000ULL | (ULONG)owner) == EINVAL);
    CHECK(cuis_service(CUIS_SESSION_QUERY, 0x80000000ULL) == EINVAL);
    CHECK(cuis_service(CUIS_SESSION_END, ~0ULL) == EINVAL);
    CHECK(cuis_service(CUIS_SESSION_QUERY, owner) == E_OK && cuis_session_count() == 1);
    run = &second;
    CHECK(cuis_service(CUIS_SESSION_QUERY, owner) == EACCDN);
    CHECK(cuis_service(CUIS_SESSION_END, owner) == EACCDN);
    other = cuis_service(CUIS_SESSION_START, 0);
    CHECK(other > owner && cuis_session_count() == 2);
    run = &first;
    CHECK(cuis_service(CUIS_SESSION_END, other) == EACCDN);
    CHECK(cuis_service(CUIS_SESSION_QUERY, owner) == E_OK);
    CHECK(cuis_service(CUIS_SESSION_END, owner) == E_OK && cuis_session_count() == 1);
    CHECK(cuis_service(CUIS_SESSION_END, owner) == EACCDN);
    reopened = cuis_service(CUIS_SESSION_START, 0);
    CHECK(reopened > other && cuis_service(CUIS_SESSION_QUERY, owner) == EACCDN);
    cuis_process_exit(&first); cuis_process_exit(&first);
    CHECK(cuis_session_count() == 1);
    run = &second;
    CHECK(cuis_service(CUIS_SESSION_QUERY, other) == E_OK);
    cuis_process_exit(&second);
    CHECK(!cuis_session_count() && allocations == frees);
    run = &first;
    next_handle = 0x7fffffffUL;
    CHECK(cuis_service(CUIS_SESSION_START, 0) == 0x7fffffffL);
    /* An existing session can still be returned after handle exhaustion. */
    CHECK(cuis_service(CUIS_SESSION_START, 0) == 0x7fffffffL);
    cuis_process_exit(&first);
    CHECK(cuis_service(CUIS_SESSION_START, 0) == ENSMEM && !cuis_session_count());
    CHECK(allocations == frees);
    rc = window_checks();
    if (rc) return rc;
#if CONF_WITH_CDIS_SURFACES
    rc = composition_checks();
    if (rc) return rc;
#endif
    rc = visibility_checks();
    if (rc) return rc;
    rc = region_checks();
    if (rc) return rc;
    rc = focus_checks();
    if (rc) return rc;
    rc = input_checks();
    if (rc) return rc;
    rc = pointer_checks();
    if (rc) return rc;
    rc = window_limit_checks();
    if (rc) return rc;
    rc = stream_checks();
    if (rc) return rc;
    rc = input_state_checks();
    if (rc) return rc;
    rc = display_checks();
    if (rc) return rc;
    rc = notice_checks();
    if (rc) return rc;
    rc = mouse_control_checks();
    if (rc) return rc;
    rc = fresh_mouse_checks();
    if (rc) return rc;
    rc = surface_checks();
    if (rc) return rc;
    rc = surface_cleanup_checks();
    if (rc) return rc;
    rc = control_checks();
    if (rc) return rc;
    rc = pointer_style_checks();
    if (rc) return rc;
    rc = window_at_checks();
    if (rc) return rc;
    rc = background_checks();
    if (rc) return rc;
    rc = background_keyboard_checks();
    if (rc) return rc;
    rc = background_release_checks();
    if (rc) return rc;
    rc = process_receipt_checks();
    if (rc) return 1;
    rc = entry_checks();
    if (rc) return rc;
    rc = client_identity_checks();
    if (rc) return rc;
    rc = peer_checks();
    if (rc) return rc;
    rc = cohort_checks();
    if (rc) return rc;
    rc = cohort_origin_checks();
    if (rc) return rc;
    rc = cohort_result_checks();
    if (rc) return rc;
    rc = cohort_publication_checks();
    if (rc) return rc;
    CHECK(!process_references);
    return 0;
}
