/* Standard GEM application input, message and timer events. */
#include "libaes.h"
#include "gemerror.h"
#include "transport.h"
#include "application.h"
#include "menubar.h"
#include "lifecycle.h"
#include "app_context.h"
#include "native_bindings.h"

#define EVENT_REARM INT32_MIN

static short coordinate(LONG value)
{
    return value > 32767 ? 32767 : value < -32768 ? -32768 : (short)value;
}

static LONG snapshot(LONG session, LONG state[4])
{
    return cuis_call6(CUIS_INPUT_STATE, session, (uintptr_t)&state[0], (uintptr_t)&state[1],
                      (uintptr_t)&state[2], (uintptr_t)&state[3], 0);
}

static void output_state(const LONG state[4], short *mx, short *my, short *buttons, short *modifiers)
{
    if (mx) *mx = coordinate(state[0]);
    if (my) *my = coordinate(state[1]);
    if (buttons) *buttons = (short)(state[2] & 3);
    if (modifiers) *modifiers = (short)(state[3] & 15);
}

short mt_graf_mkstate(short *mx, short *my, short *buttons, short *modifiers, AESGLOBAL *global)
{
    LONG state[4], session = aes_application_session(global);
    if (session < 0 || snapshot(session, state) != E_OK) return 0;
    output_state(state, mx, my, buttons, modifiers);
    return 1;
}


static LONG keyboard_open(AES_APP_CONTEXT *app)
{
    return app->keyboard.fd >= 0 ? E_OK :
        kbd_input_open(&app->keyboard,aes_gemdos_call4,app->session);
}

int32_t mt_evnt_key_state(KBD_STATE *state, AESGLOBAL *global)
{
    AES_APP_CONTEXT *app;
    UQUAD now;
    LONG result;

    if (!state) return EINVAL;
    result = aes_application_session(global);
    if (result < 0) return result;
    app = aes_app_context(global);
    result = keyboard_open(app);
    if (!result) result = kbd_input_clock(aes_gemdos_call4,app->wait_fd,&now);
    if (!result) result = kbd_input_read(&app->keyboard,aes_gemdos_call4,now);
    if (result < 0) return result;
    *state = app->keyboard.state[0];
    return E_OK;
}

int32_t mt_evnt_key_global(const KBD_STATE *chord, int enable, AESGLOBAL *global)
{
    AES_APP_CONTEXT *app;
    LONG result;

    if (!chord || (enable != 0 && enable != 1)) return EINVAL;
    result = aes_application_session(global);
    if (result < 0) return result;
    app = aes_app_context(global);
    result = keyboard_open(app);
    if (result < 0) return result;
    return (LONG)aes_gemdos_call(GEMDOS_FCNTL32,app->keyboard.fd,(uintptr_t)chord,
                               enable ? KBD_REGISTER_GLOBAL : KBD_UNREGISTER_GLOBAL);
}

static LONG event_once(const AES_WAIT_OPTIONS *opts, AES_WAIT_OUTPUT *out, WORD message[8],
                       struct AES_MESSAGE_INFO *head, AESGLOBAL *global, PTOS_BOUND_POLLFD *fds,
                       ULONG count, BOOL clocked, UQUAD start, int key_slot)
{
    LONG session, ready, result = 0, state[4], socket_error = E_OK, service;
    ULONG mask = 0, wait_mask, i;
    ULONG events = opts->flags;
    QUAD interval = opts->interval;
    BOOL frame_work, staged, child_failed = FALSE, retry_display = FALSE, retry_redraw = FALSE;
    BOOL wait_for_display, key_wake = FALSE;
    AES_APP_CONTEXT *app = aes_app_context(global);
    KBD_INPUT *keyboard = &app->keyboard;
    QUAD timeout = -1;
    UQUAD now;
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT record = {0};
    LONG (*messages)(LONG,AESGLOBAL *) = ((events & MU_TIMER) && !interval) ?
        aes_window_messages_poll : aes_window_messages;
    session = aes_application_session(global);
    if (session < 0) return session;
    frame_work = aes_frames_registered(global);
    if (events & MU_BUTTON) {
        request.button_mask = opts->button_mask; request.button_state = opts->button_state;
        request.clicks = opts->clicks & 255; request.invert = (opts->clicks >> 8) & 1;
        mask |= CUIS_READY_BUTTON;
    }
    if (events & MU_M1) {
        request.rect[0] = opts->rect[0];
        mask |= CUIS_READY_RECT1;
    }
    if (events & MU_M2) {
        request.rect[1] = opts->rect[1];
        mask |= CUIS_READY_RECT2;
    }
    if (!aes_lifecycle_wait_display(global) && ((events & MU_MESAG) || frame_work)) {
        service = messages(session,global);
        if (service < 0) return service;
    }
    if (aes_event_interrupted(global)) return EINTR;
    if (events & MU_MESAG) {
        if (!head) child_failed = aes_child_messages(session) < 0;
        mask |= CUIS_READY_NOTICE | CUIS_READY_CHILD;
        if (!head) mask |= CUIS_READY_MESSAGE;
    }
    if ((events & MU_TIMER) && interval >= 0) mask |= CUIS_READY_TIMER;
    wait_mask = mask | (aes_menu_listening(global) ? CUIS_READY_SURFACE : 0);
    if (aes_lifecycle_listening(global) && !aes_frames_wait_display(global) && !aes_lifecycle_wait_display(global)) wait_mask |= CUIS_READY_BATCH;
    /* A multi-click owns per-call accumulation until completion. Service
     * frame work afterward rather than interrupting that unfinished count. */
    if (aes_frames_listening(global) && (!(events & MU_BUTTON) || request.clicks <= 1))
        wait_mask |= CUIS_READY_NOTICE;
    if (aes_controls_listening(global)) wait_mask |= CUIS_READY_CONTROL;
    if (aes_frames_suspended(global)) wait_mask &= ~CUIS_READY_NOTICE;
    else if (aes_frames_wait_display(global)) {
        wait_mask &= ~(CUIS_READY_NOTICE|CUIS_READY_CONTROL); wait_mask |= CUIS_READY_DISPLAY;
    }
    wait_for_display = aes_lifecycle_wait_display(global);
    if (wait_for_display) {
        wait_mask &= ~(CUIS_READY_MESSAGE|CUIS_READY_NOTICE|CUIS_READY_CHILD|CUIS_READY_BATCH|
                       CUIS_READY_CONTROL|CUIS_READY_SURFACE|CUIS_READY_SERVICE);
        if (events & MU_MESAG) wait_mask |= CUIS_READY_DISPLAY;
    } else if ((events & MU_MESAG) && aes_message_redraw_pending(global)) {
        wait_mask |= CUIS_READY_DISPLAY;
        request.flags |= CUIS_POLL_REDRAW_DISPLAY;
    }
    /* Internal service wakes also work with double-click-capable calls.
     * CUIS defers them while a real multi-click is accumulating, without
     * replacing the application's independent timer deadline. */
    if (aes_controls_repeating(global)) wait_mask |= CUIS_READY_SERVICE;
    request.events = wait_mask; request.minimum = 16;
    if (clocked) request.flags |= CUIS_POLL_ABSOLUTE_TIMER;
    staged = !head && (wait_mask & CUIS_READY_MESSAGE) && aes_app_context(global)->legacy_bytes >= 16;
    /* A readable mailbox head cannot make progress until display reset.
     * Keep polling for descriptor errors while waiting for the grant. */
    if (head && wait_for_display) fds[1].pollfd.events = 0;
    if (key_slot >= 0) {
        service = kbd_input_clock(aes_gemdos_call4,app->wait_fd,&now);
        if (service < 0) return service;
        timeout = kbd_input_timeout(keyboard,now);
    }
    if (staged) timeout = 0;
    ready = aes_poll_wait_fds(app->wait_fd,session,&request,&record,fds,count,
                             mask & CUIS_READY_TIMER ? (UQUAD)interval : 0,start,timeout);
    if (head && wait_for_display) fds[1].pollfd.events = PTOS_POLLIN;
    /* A finite keyboard poll can lose CUIS readiness before COMMIT. Re-arm
     * with the original caller timer and the current repeat deadline. */
    if (ready == EAGAIN && timeout > 0) return EVENT_REARM;
    if (ready < 0) return ready;
    if ((ULONG)ready & ~wait_mask) return EINTRN;
    if (staged) ready |= CUIS_READY_MESSAGE;
    for (i = head ? 2 : 1; i < count; i++)
        if ((int)i != key_slot && fds[i].pollfd.revents) result |= AES_WAIT_IO;
    out->key = 0;
    out->keyboard = (AES_KEY_EVENT){0};
    if (key_slot >= 0) {
        AES_KEY_EVENT event;
        UWORD level = fds[key_slot].pollfd.revents;
        BOOL extended = (events & MU_KEYBD_EXT) != 0;

        if (level & (PTOS_POLLHUP | PTOS_POLLNVAL)) return EIHNDL;
        key_wake = level || timeout >= 0;
        if (key_wake) {
            service = kbd_input_clock(aes_gemdos_call4,app->wait_fd,&now);
            if (service < 0) return service;
            service = kbd_input_read(keyboard,aes_gemdos_call4,now);
            if (service < 0 && service != EAGAIN) return service;
            if (service == E_OK) kbd_input_repeat(keyboard,now);
            if (kbd_input_next(keyboard,extended,&event)) {
                if (extended) {
                    out->keyboard = event;
                    result |= MU_KEYBD_EXT;
                } else {
                    out->key = event.logical;
                    out->keyboard.modifiers = event.modifiers;
                    result |= MU_KEYBD;
                }
            }
        }
    }
    if (head && (fds[1].pollfd.revents & (PTOS_POLLERR | PTOS_POLLHUP | PTOS_POLLNVAL)))
        return EIHNDL;
    if (!ready && !result && !(head && (fds[1].pollfd.revents & PTOS_POLLIN)))
        return key_wake ? EVENT_REARM : 0;
    if (ready & CUIS_READY_BATCH) {
        service = aes_lifecycle_messages(global);
        if (service < 0) return service;
        ready &= ~CUIS_READY_BATCH;
        if (!head && !ready && !result) return EVENT_REARM;
    }
    if (!aes_lifecycle_wait_display(global) &&
        ((ready & (CUIS_READY_NOTICE|CUIS_READY_DISPLAY|CUIS_READY_CONTROL|CUIS_READY_SERVICE)) ||
         (frame_work && !(ready & CUIS_READY_NOTICE)))) {
        service = messages(session,global);
        if (service < 0) return service;
    }
    state[0] = record.x; state[1] = record.y;
    state[2] = record.buttons; state[3] = record.modifiers;
    /* Input was already consumed by the native wait. A failed child publish
     * must leave its completion pending without dropping simultaneous input. */
    if (!head && (ready & CUIS_READY_CHILD) && aes_child_messages(session) < 0) {
        ready &= ~CUIS_READY_CHILD;
        child_failed = TRUE;
    }
    if ((ready & CUIS_READY_NOTICE) && aes_frames_wait_display(global)) {
        ready &= ~CUIS_READY_NOTICE;
        if (!head && !ready && !result) return EVENT_REARM;
    }
    retry_display = (ready & CUIS_READY_DISPLAY) && aes_lifecycle_wait_display(global) && (events & MU_MESAG);
    retry_redraw = (ready & CUIS_READY_DISPLAY) && (events & MU_MESAG) && aes_message_redraw_pending(global);
    if (ready & (CUIS_READY_DISPLAY|CUIS_READY_CONTROL|CUIS_READY_SERVICE)) {
        ready &= ~(CUIS_READY_DISPLAY|CUIS_READY_CONTROL|CUIS_READY_SERVICE);
        if (!head && !ready && !result && !retry_display && !retry_redraw) return EVENT_REARM;
    }
    if ((ready & CUIS_READY_NOTICE) && !(mask & CUIS_READY_NOTICE)) {
        ready &= ~CUIS_READY_NOTICE;
        if (!head && !ready && !result) return EVENT_REARM;
    }
    if (ready & CUIS_READY_SURFACE) {
        service = aes_menu_dispatch(global);
        if (service < 0) return service;
        ready &= ~CUIS_READY_SURFACE;
        if (!head && !ready && !result) return EVENT_REARM;
    }
    /* Batch, notice and menu service can publish a message after the poll. */
    if (head && (!aes_lifecycle_wait_display(global) || retry_display)) {
        socket_error = aes_message_peek(head,global);
        if (socket_error == E_OK) result |= MU_MESAG;
    }
    if (!head && ((ready & (CUIS_READY_MESSAGE | CUIS_READY_NOTICE | CUIS_READY_CHILD)) || retry_display || retry_redraw)) {
        LONG count = aes_read_event_message(message,global,TRUE);
        /* A background notice may only repaint, without publishing a GEM
         * message. Keep simultaneous public events and otherwise re-arm. */
        if (count == 16) result |= MU_MESAG;
        else if (count != EAGAIN && count != 0) return count < 0 ? count : EINTRN;
    }
    if (ready & CUIS_READY_TIMER) result |= MU_TIMER;
    if (ready & CUIS_READY_BUTTON) result |= MU_BUTTON;
    if (ready & CUIS_READY_RECT1) result |= MU_M1;
    if (ready & CUIS_READY_RECT2) result |= MU_M2;
    if (!result) return child_failed ? EACCDN :
        socket_error < 0 && socket_error != EAGAIN ? socket_error : EVENT_REARM;
    if (!record.generation && result && snapshot(session,state) < 0) {
        /* Socket-only and descriptor-only readiness remains valid if the
         * independent mouse-state snapshot cannot be obtained. */
        state[0] = state[1] = state[2] = state[3] = 0;
    }
    output_state(state,&out->x,&out->y,&out->buttons,&out->modifiers);
    if (!(result & (MU_BUTTON | MU_M1 | MU_M2))) {
        if ((result & MU_KEYBD) ||
            ((result & MU_KEYBD_EXT) && !(out->keyboard.flags & AES_KEY_GLOBAL)))
            out->modifiers = out->keyboard.modifiers & 15;
    }
    out->clicks = ready & CUIS_READY_BUTTON ? (WORD)record.clicks : 0;
    return result;
}

static LONG wait_events(const AES_WAIT_OPTIONS *options, AES_WAIT_OUTPUT *output, WORD message[8],
                        struct AES_MESSAGE_INFO *head, AESGLOBAL *global, PTOS_BOUND_POLLFD *fds, ULONG count,
                        int key_slot)
{
    LONG result, fd;
    UQUAD start = 0;
    ULONG events = options->flags;
    BOOL clocked;

    if (!events || (events & ~(MU_KEYBD | MU_KEYBD_EXT | MU_BUTTON | MU_M1 | MU_M2 | MU_MESAG | MU_TIMER | AES_WAIT_IO)) ||
        ((events & MU_MESAG) && !message && !head) || ((events & MU_BUTTON) && (options->clicks & 0xfe00)) ||
        ((events & MU_M1) && options->rect[0].leave > 1) ||
        ((events & MU_M2) && options->rect[1].leave > 1) ||
        ((events & MU_TIMER) && options->interval < -1) ||
        count < (head ? 2 : 1) || count > PTOS_POLL_MAX ||
        ((events & AES_WAIT_IO) != 0) != (count > (ULONG)((head ? 2 : 1) + (key_slot >= 0)))) return EINVAL;
    result = aes_application_session(global);
    if (result < 0) return result;
    if (aes_event_interrupted(global)) return EINTR;
    if (events & MU_MESAG) {
        result = aes_message_receiver(result);
        if (result < 0) return result;
        if (head) {
            if (aes_app_context(global)->legacy_bytes) return EACCDN;
            fds[1] = (PTOS_BOUND_POLLFD){{result,PTOS_POLLIN,0},aes_app_context(global)->message_binding};
        }
    }
    clocked = (events & MU_TIMER) && options->interval >= 0 &&
        ((events & MU_MESAG) || aes_menu_registered(global) || aes_frames_registered(global) ||
         aes_controls_listening(global) || aes_frames_wait_display(global) || aes_lifecycle_listening(global) ||
         key_slot >= 0);
    if (key_slot >= 0) {
        AES_APP_CONTEXT *app = aes_app_context(global);
        result = keyboard_open(app);
        if (result < 0) return result;
        fds[key_slot] = (PTOS_BOUND_POLLFD){{app->keyboard.fd,PTOS_POLLIN,0},0};
    }
    if (clocked) {
        fd = aes_app_context(global)->wait_fd;
        if (options->interval > UINT32_MAX) {
            result = (LONG)aes_gemdos_call(GEMDOS_FCNTL32,fd,(uintptr_t)&start,CUIS_FD_CLOCK64);
            if (result < 0) return result;
        } else {
            LONG ticks = aes_poll_clock(fd);
            if (ticks < 0) return ticks;
            start = (ULONG)ticks;
        }
    }
    for (;;) {
        result = aes_lifecycle_messages(global);
        if (result < 0) return result;
        result = aes_menu_dispatch(global);
        if (result < 0) return result;
        result = event_once(options,output,message,head,global,fds,count,clocked,start,key_slot);
        if (result != EVENT_REARM) return result;
    }
}

LONG aes_wait_events(const AES_WAIT_OPTIONS *options, AES_WAIT_OUTPUT *output,
                     WORD message[8], AESGLOBAL *global, PTOS_BOUND_POLLFD *fds, ULONG count)
{
    LONG result;
    if (options->flags & MU_KEYBD) {
        PTOS_BOUND_POLLFD stack[4], *with_keyboard = stack;
        UQUAD address = 0;
        ULONG i;
        if (!count || count >= PTOS_POLL_MAX) return 0;
        if (count >= sizeof(stack) / sizeof(*stack)) {
            address = aes_memory_call(0x48,(count+1) * sizeof(*fds));
            if ((QUAD)address <= 0) return 0;
            with_keyboard = (PTOS_BOUND_POLLFD *)(uintptr_t)address;
        }
        for (i = 1; i < count; i++) with_keyboard[i] = fds[i];
        result = wait_events(options,output,message,NULL,global,with_keyboard,count+1,count);
        for (i = 1; i < count; i++) fds[i] = with_keyboard[i];
        if (address) (void)aes_memory_call(0x49,address);
    } else result = wait_events(options,output,message,NULL,global,fds,count,-1);
    return result < 0 ? 0 : result;
}

int32_t mt_evnt_multi(uint32_t flags, const struct EVNT_MULTI_OPTS *opts,
                            struct EVNT_MULTI_OUTPUT *out, AESGLOBAL *global)
{
    AES_WAIT_OPTIONS options = {0};
    AES_WAIT_OUTPUT output;
    PTOS_BOUND_POLLFD stack[3], *fds = stack;
    struct AES_MESSAGE_INFO *head;
    unsigned i, base = flags & MU_MESAG ? 2 : 1, count = base;
    BOOL has_keyboard = (flags & (MU_KEYBD | MU_KEYBD_EXT)) != 0;
    UQUAD address = 0;
    LONG result;

    if (!out || (flags & ~(MU_KEYBD | MU_KEYBD_EXT | MU_BUTTON | MU_M1 | MU_M2 | MU_MESAG | MU_TIMER | MU_IO)) ||
        (!opts && (flags & (MU_BUTTON | MU_M1 | MU_M2 | MU_TIMER | MU_IO)))) return EINVAL;
    *out = (struct EVNT_MULTI_OUTPUT){0};
    if (!flags) return E_OK;
    options.flags = flags;
    if (flags & MU_BUTTON) {
        options.clicks = opts->clicks;
        options.button_mask = opts->button_mask;
        options.button_state = opts->button_state;
    }
    if (flags & MU_TIMER) options.interval = opts->milliseconds;
    for (i = 0; i < 2; i++) {
        if (flags & (MU_M1 << i)) {
            const struct EVNT_MULTI_RECT *rect = &opts->rect[i];
            options.rect[i] = (CUIS_POLL_RECT){rect->x,rect->y,rect->width,rect->height,rect->leave};
        }
    }
    if (flags & MU_IO) {
        if (!opts->fds || !opts->fd_count || opts->fd_count > PTOS_POLL_MAX - base - has_keyboard) return EINVAL;
        count += opts->fd_count;
        address = aes_memory_call(0x48,(count + has_keyboard) * sizeof(*fds));
        if (!address) return ENSMEM;
        if ((QUAD)address < 0) return (LONG)address;
        fds = (PTOS_BOUND_POLLFD *)(uintptr_t)address;
        for (i = base; i < count; i++) {
            fds[i] = (PTOS_BOUND_POLLFD){opts->fds[i-base],0};
            fds[i].pollfd.events |= PTOS_POLL_CAPTURE_BINDING;
            opts->fds[i-base].revents = 0;
        }
    }
    head = flags & MU_MESAG ? &out->message : NULL;
    result = wait_events(&options,&output,NULL,head,global,fds,count + has_keyboard,
                         has_keyboard ? (int)count : -1);
    if (result > 0) {
        out->x = output.x; out->y = output.y;
        out->buttons = output.buttons; out->modifiers = output.modifiers;
        out->key = output.key; out->clicks = output.clicks;
        if (result & MU_KEYBD_EXT) out->keyboard = output.keyboard;
    }
    for (i = base; i < count; i++)
        opts->fds[i-base].revents = result > 0 ? fds[i].pollfd.revents : 0;
    if (address) (void)aes_memory_call(0x49,address);
    return result;
}

int32_t mt_evnt_mesag(struct AES_MESSAGE_INFO *message, AESGLOBAL *global)
{
    struct EVNT_MULTI_OUTPUT output;
    LONG result;

    if (!message) return EINVAL;
    result = mt_evnt_multi(MU_MESAG,NULL,&output,global);
    if (result > 0) *message = output.message;
    return result;
}

short mt_evnt_multi_16(short events, short clicks, short button_mask, short button_state,
                    short m1_leave, short m1_x, short m1_y, short m1_w, short m1_h,
                    short m2_leave, short m2_x, short m2_y, short m2_w, short m2_h,
                    short message[], unsigned long interval, short *mx, short *my,
                    short *buttons, short *modifiers, short *key, short *click_count, AESGLOBAL *global)
{
    AES_WAIT_OPTIONS options = {(UWORD)events,0,clicks,button_mask,button_state,
        {{m1_x,m1_y,m1_w,m1_h,m1_leave}, {m2_x,m2_y,m2_w,m2_h,m2_leave}}};
    AES_WAIT_OUTPUT output;
    PTOS_BOUND_POLLFD descriptor;
    LONG result;

    if ((events & MU_TIMER) && interval > 0xffffffffUL) return 0;
    if (events & MU_TIMER) options.interval = (QUAD)interval;
    result = aes_wait_events(&options,&output,message,global,&descriptor,1);
    if (result > 0) {
        if (mx) *mx = output.x;
        if (my) *my = output.y;
        if (buttons) *buttons = output.buttons;
        if (modifiers) *modifiers = output.modifiers;
        if (key) *key = output.key;
        if (click_count) *click_count = output.clicks;
    }
    return (WORD)result;
}


short mt_evnt_keybd(AESGLOBAL *global)
{
    short key = 0;
    mt_evnt_multi_16(MU_KEYBD, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                  NULL, 0, NULL, NULL, NULL, NULL, &key, NULL, global);
    return key;
}


short mt_evnt_button(short clicks, short mask, short state, short *mx, short *my,
                     short *buttons, short *modifiers, AESGLOBAL *global)
{
    short count = 0;
    mt_evnt_multi_16(MU_BUTTON, clicks, mask, state, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                  NULL, 0, mx, my, buttons, modifiers, NULL, &count, global);
    return count;
}

short mt_evnt_mouse(short leave, short x, short y, short width, short height,
                    short *mx, short *my, short *buttons, short *modifiers, AESGLOBAL *global)
{
    return mt_evnt_multi_16(MU_M1, 0, 0, 0, leave, x, y, width, height, 0, 0, 0, 0, 0,
                         NULL, 0, mx, my, buttons, modifiers, NULL, NULL, global) == MU_M1;
}

short mt_evnt_dclick(short rate, short set, AESGLOBAL *global)
{
    static const ULONG intervals[5] = { 450, 330, 275, 220, 165 };
    LONG session = aes_application_session(global), value;
    short i;
    if (session < 0 || set < 0 || set > 1 || (set && (rate < 0 || rate > 4))) return 0;
    value = cuis_call6(CUIS_INPUT_INTERVAL, session, set ? intervals[rate] : 0, set, 0, 0, 0);
    for (i = 0; i < 5; i++) if (value == (LONG)intervals[i]) return i;
    return 0;
}
