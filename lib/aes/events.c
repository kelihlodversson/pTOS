/* Standard GEM application input, message and timer events. */
#include "libaes.h"
#include "gemerror.h"
#include "transport.h"
#include "application.h"
#include "menubar.h"
#include "lifecycle.h"
#include "app_context.h"
#include "native_bindings.h"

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


static LONG event_once(const AES_WAIT_OPTIONS *opts, AES_WAIT_OUTPUT *out, WORD message[8],
                       AESGLOBAL *global, PTOS_BOUND_POLLFD *fds, ULONG count, BOOL clocked, UQUAD start)
{
    LONG session, ready, result = 0, state[4], input[5];
    ULONG mask = 0, wait_mask, i;
    ULONG events = opts->flags;
    QUAD interval = opts->interval;
    BOOL frame_work, child_failed = FALSE, retry_display = FALSE, retry_redraw = FALSE;
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT record = {0};
    LONG (*messages)(LONG,AESGLOBAL *) = ((events & MU_TIMER) && !interval) ?
        aes_window_messages_poll : aes_window_messages;
    session = aes_application_session(global);
    if (session < 0) return 0;
    frame_work = aes_frames_registered(global);
    if (events & MU_KEYBD) mask |= CUIS_READY_KEY;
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
    if (!aes_lifecycle_wait_display(global) && ((events & MU_MESAG) || frame_work) && messages(session, global) < 0) return 0;
    if (aes_event_interrupted(global)) return 0;
    if (events & MU_MESAG) {
        child_failed = aes_child_messages(session) < 0;
        mask |= CUIS_READY_STREAM | CUIS_READY_NOTICE | CUIS_READY_CHILD;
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
    if (aes_lifecycle_wait_display(global)) {
        wait_mask &= ~(CUIS_READY_STREAM|CUIS_READY_NOTICE|CUIS_READY_CHILD|CUIS_READY_BATCH|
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
    ready = aes_poll_wait_fds(aes_app_context(global)->wait_fd,session,&request,&record,fds,count,
                             mask & CUIS_READY_TIMER ? (UQUAD)interval : 0,start);
    if (ready < 0 || ((ULONG)ready & ~wait_mask)) return 0;
    for (i = 1; i < count; i++)
        if (fds[i].pollfd.revents) result |= AES_WAIT_IO;
    if (!ready && !result) return 0;
    if (ready & CUIS_READY_BATCH) {
        if (aes_lifecycle_messages(global) < 0) return 0;
        ready &= ~CUIS_READY_BATCH;
        if (!ready && !result) return -1;
    }
    if (!aes_lifecycle_wait_display(global) && (ready & (CUIS_READY_NOTICE|CUIS_READY_DISPLAY|CUIS_READY_CONTROL|CUIS_READY_SERVICE)) && messages(session, global) < 0) return 0;
    input[0] = record.key; input[1] = record.clicks;
    state[0] = record.x; state[1] = record.y;
    state[2] = record.buttons; state[3] = record.modifiers;
    /* Input was already consumed by the native wait. A failed child publish
     * must leave its completion pending without dropping simultaneous input. */
    if ((ready & CUIS_READY_CHILD) && aes_child_messages(session) < 0) {
        ready &= ~CUIS_READY_CHILD;
        child_failed = TRUE;
    }
    if (!aes_lifecycle_wait_display(global) && frame_work && !(ready & CUIS_READY_NOTICE) && messages(session,global) < 0) return 0;
    if ((ready & CUIS_READY_NOTICE) && aes_frames_wait_display(global)) {
        ready &= ~CUIS_READY_NOTICE;
        if (!ready && !result) return -1;
    }
    retry_display = (ready & CUIS_READY_DISPLAY) && aes_lifecycle_wait_display(global) && (events & MU_MESAG);
    retry_redraw = (ready & CUIS_READY_DISPLAY) && (events & MU_MESAG) && aes_message_redraw_pending(global);
    if (ready & (CUIS_READY_DISPLAY|CUIS_READY_CONTROL|CUIS_READY_SERVICE)) {
        ready &= ~(CUIS_READY_DISPLAY|CUIS_READY_CONTROL|CUIS_READY_SERVICE);
        if (!ready && !result && !retry_display && !retry_redraw) return -1;
    }
    if ((ready & CUIS_READY_NOTICE) && !(mask & CUIS_READY_NOTICE)) {
        ready &= ~CUIS_READY_NOTICE;
        if (!ready && !result) return -1;
    }
    if (ready & CUIS_READY_SURFACE) {
        if (aes_menu_dispatch(global) < 0) return 0;
        ready &= ~CUIS_READY_SURFACE;
        if (!ready && !result) return -1; /* Re-arm user predicates after internal tracking. */
    }
    if ((ready & (CUIS_READY_STREAM | CUIS_READY_NOTICE | CUIS_READY_CHILD)) || retry_display || retry_redraw) {
        LONG count = aes_read_event_message(message,global,TRUE);
        /* A background notice may only repaint, without publishing a GEM
         * message. Keep simultaneous public events and otherwise re-arm. */
        if (count == 16) result |= MU_MESAG;
        else if (count != EAGAIN && count != 0) return 0;
    }
    if (ready & CUIS_READY_TIMER) result |= MU_TIMER;
    if (ready & CUIS_READY_KEY) result |= MU_KEYBD;
    if (ready & CUIS_READY_BUTTON) result |= MU_BUTTON;
    if (ready & CUIS_READY_RECT1) result |= MU_M1;
    if (ready & CUIS_READY_RECT2) result |= MU_M2;
    if (!result) return child_failed ? 0 : -1;
    output_state(state,&out->x,&out->y,&out->buttons,&out->modifiers);
    out->key = ready & CUIS_READY_KEY ? (WORD)(((ULONG)input[0] >> 8 & 0xff00) | (input[0] & 255)) : 0;
    out->clicks = ready & CUIS_READY_BUTTON ? (WORD)input[1] : 0;
    return result;
}

LONG aes_wait_events(const AES_WAIT_OPTIONS *options, AES_WAIT_OUTPUT *output,
                     WORD message[8], AESGLOBAL *global, PTOS_BOUND_POLLFD *fds, ULONG count)
{
    LONG result, fd;
    UQUAD start = 0;
    ULONG events = options->flags;
    BOOL clocked;

    if (!events || (events & ~(MU_KEYBD | MU_BUTTON | MU_M1 | MU_M2 | MU_MESAG | MU_TIMER | AES_WAIT_IO)) ||
        ((events & MU_MESAG) && !message) || ((events & MU_BUTTON) && (options->clicks & 0xfe00)) ||
        ((events & MU_M1) && options->rect[0].leave > 1) ||
        ((events & MU_M2) && options->rect[1].leave > 1) ||
        ((events & MU_TIMER) && options->interval < -1) ||
        !count || count > PTOS_POLL_MAX || ((events & AES_WAIT_IO) != 0) != (count > 1)) return 0;
    if (aes_application_session(global) < 0 || aes_event_interrupted(global)) return 0;
    clocked = (events & MU_TIMER) && options->interval >= 0 &&
        ((events & MU_MESAG) || aes_menu_registered(global) || aes_frames_registered(global) ||
         aes_controls_listening(global) || aes_frames_wait_display(global) || aes_lifecycle_listening(global));
    if (clocked) {
        fd = aes_app_context(global)->wait_fd;
        if (options->interval > UINT32_MAX) {
            if ((LONG)aes_gemdos_call(GEMDOS_FCNTL32,fd,(uintptr_t)&start,CUIS_FD_CLOCK64) < 0) return 0;
        } else {
            LONG ticks = aes_poll_clock(fd);
            if (ticks < 0) return 0;
            start = (ULONG)ticks;
        }
    }
    for (;;) {
        if (aes_lifecycle_messages(global) < 0) return 0;
        if (aes_menu_dispatch(global) < 0) return 0;
        result = event_once(options,output,message,global,fds,count,clocked,start);
        if (result >= 0) return result;
    }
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

short mt_evnt_multi(short events, short clicks, short button_mask, short button_state,
                    short m1_leave, short m1_x, short m1_y, short m1_w, short m1_h,
                    short m2_leave, short m2_x, short m2_y, short m2_w, short m2_h,
                    short message[], unsigned long interval, short *mx, short *my,
                    short *buttons, short *modifiers, short *key, short *click_count, AESGLOBAL *global)
{
    return mt_evnt_multi_16(events,clicks,button_mask,button_state,m1_leave,m1_x,m1_y,m1_w,m1_h,
                           m2_leave,m2_x,m2_y,m2_w,m2_h,message,interval,mx,my,buttons,modifiers,
                           key,click_count,global);
}

short mt_evnt_keybd(AESGLOBAL *global)
{
    short key = 0;
    mt_evnt_multi(MU_KEYBD, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                  NULL, 0, NULL, NULL, NULL, NULL, &key, NULL, global);
    return key;
}


short mt_evnt_button(short clicks, short mask, short state, short *mx, short *my,
                     short *buttons, short *modifiers, AESGLOBAL *global)
{
    short count = 0;
    mt_evnt_multi(MU_BUTTON, clicks, mask, state, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                  NULL, 0, mx, my, buttons, modifiers, NULL, &count, global);
    return count;
}

short mt_evnt_mouse(short leave, short x, short y, short width, short height,
                    short *mx, short *my, short *buttons, short *modifiers, AESGLOBAL *global)
{
    return mt_evnt_multi(MU_M1, 0, 0, 0, leave, x, y, width, height, 0, 0, 0, 0, 0,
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
