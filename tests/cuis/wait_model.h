/* Hosted scheduler adapter for exercising the shared CUIS predicates,
 * sampler and observer ownership with deterministic scheduler hooks.
 * The native tests exercise the descriptor, ioctl, poll and read path. */
enum { MODEL_RECT, MODEL_BUTTON, MODEL_RESULT };

static LONG *modeled_input_result(const CUIS_CLIENT *client)
{
    static struct {
        ULONG aes_id;
        LONG values[5];
    } snapshots[ARRAY_SIZE(pool)];
    ULONG index = client->aes_id % ARRAY_SIZE(snapshots);

    if (snapshots[index].aes_id != client->aes_id) {
        memset(snapshots[index].values,0,sizeof(snapshots[index].values));
        snapshots[index].aes_id = client->aes_id;
    }
    return snapshots[index].values;
}

typedef struct {
    CUIS_CLIENT *client;
    CUIS_WINDOW *window;
    ULONG events, start, duration;
    LONG timeout;
} CUIS_WAIT;

/* A scheduler predicate sees kernel-owned state only, with IRQs masked. */
static BOOL wait_ready(void *argument)
{
    CUIS_WAIT *wait = argument;
    CUIS_WINDOW *window = wait->window;
    ULONG events = wait->events;
    if (wait->client->retired || (window && window->retired)) return TRUE;
    if (window && (!window->visible || (events == CUIS_EVENT_KEY && focus_window != window))) return TRUE;
    if (window_ready(window,events)) return TRUE;
    return wait->timeout >= 0 && (ULONG)(cuis_input_ticks() - wait->start) >= wait->duration;
}

/* One retained wait scope. No input queue is consumed here: READY only
 * advertises data for the separate read operation. Cancel wins before ready.
 * The predicate is unpublished by ksched before these references are put. */
static LONG finish_event_wait(CUIS_WAIT *wait, UQUAD flags, LONG result, BOOL cancel)
{
    if (wait->window) window_put(wait->window);
    client_put(wait->client);
    if (cancel) return cancel_after_unlock(flags);
    cuis_input_unlock(flags);
    return result;
}

static LONG wait_events(CUIS_CLIENT *client, CUIS_WINDOW *window, ULONG events, UQUAD argument)
{
    LONG timeout;
    ULONG duration = 0;
    UQUAD flags;
    CUIS_WAIT wait;
    timeout = (LONG)argument;
    if (argument != (UQUAD)(QUAD)timeout || timeout < -1) return EINVAL;
    /* Include the current partial tick: positive waits must not expire early. */
    if (timeout > 0) duration = (ULONG)timeout / 5 + ((ULONG)timeout % 5 != 0) + 1;
    flags = cuis_input_lock();
    if (!client_get(client)) { cuis_input_unlock(flags); return EACCDN; }
    if (window && (window->client != client || window->retired || window->references == 0xffffffffUL)) {
        client_put(client); cuis_input_unlock(flags); return EACCDN;
    }
    if (window) window->references++;
    wait.client = client; wait.window = window; wait.events = events;
    wait.start = cuis_input_ticks(); wait.duration = duration; wait.timeout = timeout;
    for (;;) {
        if (ksched_cancellation_pending()) return finish_event_wait(&wait,flags,EACCDN,TRUE);
        if (client->retired || (window && (window->retired || !window->visible ||
            (events == CUIS_EVENT_KEY && focus_window != window))))
            return finish_event_wait(&wait,flags,EACCDN,FALSE);
        if (window_ready(window,events)) return finish_event_wait(&wait,flags,1,FALSE);
        if (timeout >= 0 && (ULONG)(cuis_input_ticks() - wait.start) >= duration)
            return finish_event_wait(&wait,flags,0,FALSE);
#if CONF_WITH_X86_64_MEMTEST
        if (timeout == -1) cuis_input_test_wait(events);
#endif
        if (cancelable_wait(wait_ready, &wait)) return finish_event_wait(&wait,flags,EACCDN,TRUE);
    }
}

/* A timer has no input/message predicate, and never consumes queued events.
 * All unsigned 32-bit millisecond intervals fit the wrap-safe tick span. */
static LONG model_delay(UQUAD handle, UQUAD milliseconds)
{
    CUIS_CLIENT *client = *find_owner(run);
    CUIS_WAIT wait;
    UQUAD flags;
    if (handle > 0x7fffffffULL || milliseconds > 0xffffffffULL) return EINVAL;
    if (!client || client->handle != handle) return EACCDN;
    if (!milliseconds) return ksched_yield();
    flags = cuis_input_lock();
    if (!client_get(client)) { cuis_input_unlock(flags); return EACCDN; }
    wait.client = client; wait.window = NULL; wait.events = 0;
    wait.start = cuis_input_ticks(); wait.timeout = 0;
    wait.duration = (ULONG)(milliseconds / 5 + (milliseconds % 5 != 0) + 1);
    for (;;) {
        if (ksched_cancellation_pending()) return finish_event_wait(&wait,flags,EACCDN,TRUE);
        if (client->retired) return finish_event_wait(&wait,flags,EACCDN,FALSE);
        if (wait_ready(&wait)) break;
        if (cancelable_wait(wait_ready, &wait)) return finish_event_wait(&wait,flags,EACCDN,TRUE);
    }
    return finish_event_wait(&wait,flags,E_OK,FALSE);
}

static LONG model_event_wait(UQUAD handle, UQUAD events, UQUAD timeout)
{
    CUIS_WINDOW *window;
    if (handle > 0x7fffffffULL || !events ||
        (events & ~(UQUAD)(CUIS_EVENT_KEY | CUIS_EVENT_POINTER | CUIS_EVENT_REDRAW | CUIS_EVENT_CONTROL))) return EINVAL;
    window = input_window(handle);
    if (!window) return EACCDN;
    refresh_pointer_bounds();
    return wait_events(*find_owner(run), window, (ULONG)events, timeout);
}

static BOOL session_wait_ready(void *argument)
{
    CUIS_SESSION_WAIT_STATE *wait = argument;
    return wait->client->retired || session_input_error(wait) || session_ready(wait) != 0;
}
static BOOL session_poll_ready(void *argument) { (void)argument; return TRUE; }

static LONG finish_session_wait(CUIS_SESSION_WAIT_STATE *wait, KSCHED_CLEANUP_SCOPE *cleanup, UQUAD flags, LONG result, BOOL cancel)
{
    unpublish_session_wait(wait);
    cuis_input_unlock(flags);
    release_session_wait(wait);
    ksched_cleanup_end(cleanup);
#if CONF_WITH_MULTITHREADING
    if (cancel) ksched_cancel_point();
#else
    (void)cancel;
#endif
    return result;
}

static LONG model_session_wait(UQUAD handle, UQUAD minimum, UQUAD events, UQUAD milliseconds,
                       UQUAD observer_address, UQUAD observer_count)
{
    CUIS_CLIENT *client;
    CUIS_SESSION_WAIT_STATE wait={0};
    KSCHED_CLEANUP_SCOPE cleanup={0};
    UQUAD flags;
    LONG ready;
    ULONG handles[CUIS_PROCESS_WAIT_MAX];
    BOOL explicit_observers=observer_count!=0;
    if (handle > 0x7fffffffULL || !events || events > CUIS_READY_ALL ||
        ((events & CUIS_READY_STREAM) && (!minimum || minimum > CUIS_STREAM_MAX)) ||
        ((events & CUIS_READY_TIMER) && milliseconds > 0xffffffffULL)) return EINVAL;
    if (observer_count>CUIS_PROCESS_WAIT_MAX || (!observer_count && observer_address) ||
        (observer_count && !(events & CUIS_READY_CHILD))) return EINVAL;
    if (observer_count && (!observer_address || observer_address>0xffffffffULL ||
        observer_count*4 > 0x100000000ULL-observer_address)) return EIMBA;
    if (observer_count && (observer_address & 3)) return EINVAL;
    ksched_cleanup_begin(&cleanup);
    if (events & CUIS_READY_CHILD) wait.owner=kproc_retain(run);
    flags = cuis_input_lock();
    client = (events & CUIS_READY_CHILD) ? owned_client(handle):*find_owner(run);
    if (client && client->handle!=handle) client=NULL;
    if ((events & CUIS_READY_CHILD) && (!wait.owner || !client || client->process!=wait.owner))
        return finish_session_wait(&wait,&cleanup,flags,EACCDN,FALSE);
    if (!client || !client_get(client)) return finish_session_wait(&wait,&cleanup,flags,EACCDN,FALSE);
    wait.client = client;
    if (explicit_observers) {
        cuis_input_unlock(flags);
        ready = kproc_copy_from_user_checked(handles,observer_address,(ULONG)observer_count*4);
        flags = cuis_input_lock();
        if (ready) return finish_session_wait(&wait,&cleanup,flags,ready,FALSE);
    }
    ready = prepare_session_wait(&wait,minimum,events,milliseconds,handles,observer_count,&flags);
    if (ready) return finish_session_wait(&wait,&cleanup,flags,ready,ksched_cancellation_pending());
    activate_session_wait(&wait);
    if ((events & CUIS_READY_TIMER) && !milliseconds && !(session_ready(&wait) & ~CUIS_READY_TIMER)) {
        /* A zero timer poll also gives cooperative peers one opportunity,
         * unless a requested source was already ready at the initial check. */
        KSCHED_WAIT_RESULT result = ksched_wait_cancelable(session_poll_ready,NULL);
        if (result == KSCHED_WAIT_CANCELLED) return finish_session_wait(&wait,&cleanup,flags,EACCDN,TRUE);
        if (result == KSCHED_WAIT_UNMANAGED) {
            cuis_input_unlock(flags);
            ksched_yield();
            flags = cuis_input_lock();
        }
    }
    for (;;) {
        /* Cancellation wins until the non-yielding commit. Cleanup unpublishes
         * both operation identities before putting storage/restoring IRQs. */
        if (ksched_cancellation_pending()) return finish_session_wait(&wait,&cleanup,flags,EACCDN,TRUE);
        if (client->retired) return finish_session_wait(&wait,&cleanup,flags,EACCDN,FALSE);
        { LONG error = session_input_error(&wait); if (error) return finish_session_wait(&wait,&cleanup,flags,error,FALSE); }
        ready = session_ready(&wait);
        if (ready) {
            if (client->wait_operation != wait.operation) return finish_session_wait(&wait,&cleanup,flags,EACCDN,FALSE);
            if (events & CUIS_READY_INPUT) {
                LONG error = commit_session_input(&wait,ready);
                if (error) return finish_session_wait(&wait,&cleanup,flags,error,FALSE);
                modeled_input_result(client)[0] = 0;
                if (ready & CUIS_READY_KEY) {
                    if (keyboard_owner == client || (!focus_window &&
                        (windowless_focus ? windowless_focus : background_front ? background_front : surface_owner) == client)) {
                        modeled_input_result(client)[0] = client->keys[client->key_head];
                        client->key_head = (client->key_head + 1) % CUIS_KEY_CAPACITY;
                        client->key_count--;
                    } else {
                        modeled_input_result(client)[0] = focus_window->keys[focus_window->key_head];
                        focus_window->key_head = (focus_window->key_head + 1) % CUIS_KEY_CAPACITY;
                        focus_window->key_count--;
                    }
                }
                /* A per-call cap must not reduce a completed click count.
                 * Queued edges belong to newer input, not this snapshot. */
                if ((ready & CUIS_READY_BUTTON) && wait.input->buttons == pointer_buttons &&
                    !client->edge_count && wait.input->count > client->recent_count) {
                    client->recent_buttons = pointer_buttons; client->recent_count = wait.input->count;
                }
                modeled_input_result(client)[1] = ready & CUIS_READY_BUTTON ? wait.input->count : 0;
                modeled_input_result(client)[2] = wait.input->x; modeled_input_result(client)[3] = wait.input->y;
                modeled_input_result(client)[4] = (wait.input->buttons & 0xffff) | ((wait.input->modifiers & 0xffff) << 16);
            }
            return finish_session_wait(&wait,&cleanup,flags,ready,FALSE);
        }
        if (cancelable_wait(session_wait_ready,&wait)) return finish_session_wait(&wait,&cleanup,flags,EACCDN,TRUE);
    }
}

static LONG model_input(ULONG function, UQUAD session, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e)
{
    CUIS_CLIENT *client;
    CUIS_INPUT_RECTANGLE rect;
    UQUAD flags, outputs[5];
    LONG values[5];
    ULONG i;
    if (session > 0x7fffffffULL) return EINVAL;
    if (function == CUIS_INPUT_INTERVAL) return cuis_input_interval(session,a,b,c,d,e);
    if (function == MODEL_RECT) {
        if (a > 3 || b != (UQUAD)(QUAD)(LONG)b || c != (UQUAD)(QUAD)(LONG)c ||
            d != (UQUAD)(QUAD)(LONG)d || e != (UQUAD)(QUAD)(LONG)e) return EINVAL;
        rect.x = (LONG)b; rect.y = (LONG)c; rect.width = (LONG)d; rect.height = (LONG)e;
        rect.leave = (a & 2) != 0;
    } else if (function == MODEL_BUTTON) {
        if (a > 0xffff || b > 0xffff || c > 255 || d > 1 || e) return EINVAL;
    } else if (function != MODEL_RESULT) return EINVFN;
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != session) { cuis_input_unlock(flags); return EACCDN; }
    if (function == MODEL_RECT) {
        configure_rect(client,a & 1,&rect);
    } else if (function == MODEL_BUTTON) {
        configure_button(client,a,b,c,d);
    } else {
        memcpy(values, modeled_input_result(client), sizeof(values));
        cuis_input_unlock(flags);
        outputs[0] = a; outputs[1] = b; outputs[2] = c; outputs[3] = d; outputs[4] = e;
        for (i = 0; i < 5; i++)
            if (!kproc_validate_user_write(outputs[i], sizeof(LONG))) return EIMBA;
        for (i = 0; i < 5; i++)
            if (!kproc_copy_to_user(outputs[i], &values[i], sizeof(LONG))) return EIMBA;
        return E_OK;
    }
    cuis_input_unlock(flags); return E_OK;
}
