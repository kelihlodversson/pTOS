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


static short event_once(short events, short clicks, short button_mask, short button_state,
                    short m1_leave, short m1_x, short m1_y, short m1_w, short m1_h,
                    short m2_leave, short m2_x, short m2_y, short m2_w, short m2_h,
                    short message[], unsigned long interval, short *mx, short *my,
                    short *buttons, short *modifiers, short *key, short *click_count, AESGLOBAL *global,
                    BOOL clocked, LONG start)
{
    LONG session, ready, result = 0, state[4], input[5];
    ULONG mask = 0, wait_mask;
#if !CONF_WITH_CUIS_POLL
    ULONG elapsed, ticks, duration;
    LONG now;
#endif
    BOOL frame_work, child_failed = FALSE, retry_display = FALSE;
#if CONF_WITH_CUIS_POLL
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT record;
#endif
    LONG (*messages)(LONG,AESGLOBAL *) = ((events & MU_TIMER) && !interval) ?
        aes_window_messages_poll : aes_window_messages;
    if (!events || (events & ~(MU_KEYBD | MU_BUTTON | MU_M1 | MU_M2 | MU_MESAG | MU_TIMER)) ||
        ((events & MU_MESAG) && !message) || ((events & MU_TIMER) && interval > 0xffffffffUL) ||
        ((events & MU_BUTTON) && ((UWORD)clicks & 0xfe00)) ||
        ((events & MU_M1) && (m1_leave < 0 || m1_leave > 1)) ||
        ((events & MU_M2) && (m2_leave < 0 || m2_leave > 1))) return 0;
    session = aes_application_session(global);
    if (session < 0) return 0;
    frame_work = aes_frames_registered(global);
    if (events & MU_KEYBD) mask |= CUIS_READY_KEY;
    if (events & MU_BUTTON) {
#if CONF_WITH_CUIS_POLL
        request.button_mask = (UWORD)button_mask; request.button_state = (UWORD)button_state;
        request.clicks = clicks & 255; request.invert = ((UWORD)clicks >> 8) & 1;
#else
        if (cuis_call6(CUIS_INPUT_BUTTON, session, (UWORD)button_mask, (UWORD)button_state,
                       clicks & 255, ((UWORD)clicks >> 8) & 1, 0) < 0) return 0;
#endif
        mask |= CUIS_READY_BUTTON;
    }
    if (events & MU_M1) {
#if CONF_WITH_CUIS_POLL
        request.rect[0] = (CUIS_POLL_RECT){m1_x,m1_y,m1_w,m1_h,m1_leave};
#else
        if (cuis_call6(CUIS_INPUT_RECT, session, m1_leave * 2, (QUAD)m1_x, (QUAD)m1_y,
                       (QUAD)m1_w, (QUAD)m1_h) < 0) return 0;
#endif
        mask |= CUIS_READY_RECT1;
    }
    if (events & MU_M2) {
#if CONF_WITH_CUIS_POLL
        request.rect[1] = (CUIS_POLL_RECT){m2_x,m2_y,m2_w,m2_h,m2_leave};
#else
        if (cuis_call6(CUIS_INPUT_RECT, session, 1 + m2_leave * 2, (QUAD)m2_x, (QUAD)m2_y,
                       (QUAD)m2_w, (QUAD)m2_h) < 0) return 0;
#endif
        mask |= CUIS_READY_RECT2;
    }
    if (!aes_lifecycle_wait_display(global) && ((events & MU_MESAG) || frame_work) && messages(session, global) < 0) return 0;
    if (events & MU_MESAG) {
        child_failed = aes_child_messages(session) < 0;
        mask |= CUIS_READY_STREAM | CUIS_READY_NOTICE | CUIS_READY_CHILD;
    }
    if (events & MU_TIMER) mask |= CUIS_READY_TIMER;
    wait_mask = mask | (aes_menu_listening(global) ? CUIS_READY_SURFACE : 0);
    if (aes_lifecycle_listening(global) && !aes_frames_wait_display(global) && !aes_lifecycle_wait_display(global)) wait_mask |= CUIS_READY_BATCH;
    /* A multi-click owns per-call accumulation until completion. Service
     * frame work afterward rather than interrupting that unfinished count. */
    if (aes_frames_listening(global) && (!(events & MU_BUTTON) || (clicks & 255) <= 1))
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
    }
#if !CONF_WITH_CUIS_POLL
    if (clocked) {
        now = aes_clock_ticks();
        if (now < 0) return 0;
        duration = interval/5 + (interval%5 != 0) + (interval != 0);
        elapsed = ((ULONG)now-(ULONG)start) & 0x7fffffffUL;
        ticks = elapsed >= duration ? 0 : duration-elapsed;
        interval = ticks > 1 ? (ticks-1)*5 : ticks ? 1 : 0;
    }
#endif
    /* Internal service wakes also work with double-click-capable calls.
     * CUIS defers them while a real multi-click is accumulating, without
     * replacing the application's independent timer deadline. */
    if (aes_controls_repeating(global)) wait_mask |= CUIS_READY_SERVICE;
#if CONF_WITH_CUIS_POLL
    request.events = wait_mask; request.milliseconds = interval; request.minimum = 16;
    if (clocked) {
        request.flags = CUIS_POLL_ABSOLUTE_TIMER;
        request.timer_start = start;
    }
    ready = aes_poll_wait(aes_app_context(global)->wait_fd,&request,&record);
#else
    ready = cuis_call6(CUIS_SESSION_WAIT, session, 16, wait_mask, interval, 0, 0);
#endif
    if (ready <= 0 || ((ULONG)ready & ~wait_mask)) return 0;
    if (ready & CUIS_READY_BATCH) {
        if (aes_lifecycle_messages(global) < 0) return 0;
        ready &= ~CUIS_READY_BATCH;
        if (!ready) return -1;
    }
    if (!aes_lifecycle_wait_display(global) && (ready & (CUIS_READY_NOTICE|CUIS_READY_DISPLAY|CUIS_READY_CONTROL|CUIS_READY_SERVICE)) && messages(session, global) < 0) return 0;
#if CONF_WITH_CUIS_POLL
    input[0] = record.key; input[1] = record.clicks;
    state[0] = record.x; state[1] = record.y;
    state[2] = record.buttons; state[3] = record.modifiers;
#else
    if (mask & CUIS_READY_INPUT) {
        if (cuis_call6(CUIS_INPUT_RESULT, session, (uintptr_t)&input[0], (uintptr_t)&input[1],
                       (uintptr_t)&input[2], (uintptr_t)&input[3], (uintptr_t)&input[4]) != E_OK) return 0;
        state[0] = input[2]; state[1] = input[3];
        state[2] = (ULONG)input[4] & 0xffff; state[3] = (ULONG)input[4] >> 16;
    } else if (snapshot(session, state) != E_OK) return 0;
#endif
    /* Input was already consumed by the native wait. A failed child publish
     * must leave its completion pending without dropping simultaneous input. */
    if ((ready & CUIS_READY_CHILD) && aes_child_messages(session) < 0) {
        ready &= ~CUIS_READY_CHILD;
        child_failed = TRUE;
    }
    if (!aes_lifecycle_wait_display(global) && frame_work && !(ready & CUIS_READY_NOTICE) && messages(session,global) < 0) return 0;
    if ((ready & CUIS_READY_NOTICE) && aes_frames_wait_display(global)) {
        ready &= ~CUIS_READY_NOTICE;
        if (!ready) return -1;
    }
    retry_display = (ready & CUIS_READY_DISPLAY) && aes_lifecycle_wait_display(global) && (events & MU_MESAG);
    if (ready & (CUIS_READY_DISPLAY|CUIS_READY_CONTROL|CUIS_READY_SERVICE)) {
        ready &= ~(CUIS_READY_DISPLAY|CUIS_READY_CONTROL|CUIS_READY_SERVICE);
        if (!ready && !retry_display) return -1;
    }
    if ((ready & CUIS_READY_NOTICE) && !(mask & CUIS_READY_NOTICE)) {
        ready &= ~CUIS_READY_NOTICE;
        if (!ready) return -1;
    }
    if (ready & CUIS_READY_SURFACE) {
        if (aes_menu_dispatch(global) < 0) return 0;
        ready &= ~CUIS_READY_SURFACE;
        if (!ready) return -1; /* Re-arm user predicates after internal tracking. */
    }
    if ((ready & (CUIS_READY_STREAM | CUIS_READY_NOTICE | CUIS_READY_CHILD)) || retry_display) {
        LONG count = aes_lifecycle_read(message,16,global,TRUE);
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
    output_state(state, mx, my, buttons, modifiers);
    if (key) *key = ready & CUIS_READY_KEY ? (short)(((ULONG)input[0] >> 8 & 0xff00) | (input[0] & 255)) : 0;
    if (click_count) *click_count = ready & CUIS_READY_BUTTON ? (short)input[1] : 0;
    return (short)result;
}
short mt_evnt_multi(short events, short clicks, short button_mask, short button_state,
                    short m1_leave, short m1_x, short m1_y, short m1_w, short m1_h,
                    short m2_leave, short m2_x, short m2_y, short m2_w, short m2_h,
                    short message[], unsigned long interval, short *mx, short *my,
                    short *buttons, short *modifiers, short *key, short *click_count, AESGLOBAL *global)
{
    LONG start = 0;
    short result;
    BOOL clocked;
    if (aes_application_session(global) < 0) return 0;
    clocked = (events & MU_TIMER) &&
        ((events & MU_MESAG) || aes_menu_registered(global) || aes_frames_registered(global) ||
         aes_controls_listening(global) || aes_frames_wait_display(global) || aes_lifecycle_listening(global));
    if ((events & MU_TIMER) && interval > 0xffffffffUL) return 0;
    if (clocked) {
#if CONF_WITH_CUIS_POLL
        start = aes_poll_clock(aes_app_context(global)->wait_fd);
#else
        start = aes_clock_ticks();
#endif
        if (start < 0) return 0;
    }
    for (;;) {
        if (aes_lifecycle_messages(global) < 0) return 0;
        if (aes_menu_dispatch(global) < 0) return 0;
        result = event_once(events,clicks,button_mask,button_state,m1_leave,m1_x,m1_y,m1_w,m1_h,
                            m2_leave,m2_x,m2_y,m2_w,m2_h,message,interval,mx,my,buttons,modifiers,key,click_count,global,clocked,start);
        if (result >= 0) return result;
    }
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
