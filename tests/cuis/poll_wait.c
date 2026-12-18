/* Check that a CUIS registration shares a poll with ordinary descriptors. */
#include <assert.h>
#include "cuis_wait.h"

static const UQUAD generation = 9, binding = 13;
static UWORD gui_events, file_events;
static LONG commit_result, poll_error;
static QUAD expected_timeout;
static unsigned armed, polled, committed, disarmed;

static UQUAD gemdos(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    if (function == GEMDOS_FPOLL_TIME64) {
        PTOS_BOUND_POLLFD *fds = (void *)(uintptr_t)a;
        assert(b == (PTOS_POLL_BINDINGS | 2U));
        assert((QUAD)((c << 32) | d) == expected_timeout);
        assert(fds[0].pollfd.fd == (armed ? 7 : -1));
        assert(fds[0].binding == (armed ? binding : 0));
        assert(fds[1].pollfd.fd == 8 && fds[1].pollfd.events == PTOS_POLLIN);
        polled++;
        if (poll_error) return poll_error;
        fds[0].pollfd.revents = gui_events;
        fds[1].pollfd.revents = file_events;
        return (gui_events != 0) + (file_events != 0);
    }
    assert(function == GEMDOS_FCNTL32 && a == 7);
    if (c == CUIS_FD_ARM) {
        CUIS_POLL_REQUEST *request = (void *)(uintptr_t)b;
        assert(request->size == sizeof(*request) && request->session == 4);
        request->generation = generation;
        request->binding = binding;
        armed++;
        return E_OK;
    }
    if (c == CUIS_FD_COMMIT) {
        const CUIS_POLL_COMMIT *commit = (const void *)(uintptr_t)b;
        CUIS_POLL_RESULT *out = (void *)(uintptr_t)commit->output;
        assert(commit->generation == generation);
        committed++;
        if (commit_result) return commit_result;
        out->generation = generation;
        out->events = CUIS_READY_RECT1 | CUIS_READY_TIMER;
        return sizeof(*out);
    }
    assert(c == CUIS_FD_DISARM && *(const UQUAD *)(uintptr_t)b == generation);
    disarmed++;
    return E_OK;
}

static LONG wait_for(ULONG mask, QUAD timeout)
{
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT result = {0};
    PTOS_BOUND_POLLFD fds[2] = {{{0,0,0},0},{{8,PTOS_POLLIN,0},0}};
    LONG events;

    request.events = mask;
    request.milliseconds = 10;
    expected_timeout = timeout;
    armed = polled = committed = disarmed = 0;
    events = cuis_wait_merged(gemdos,7,3,&request,&result,fds,2,timeout);
    assert(armed == (mask != 0) && polled == 1);
    if (events >= 0) assert(fds[1].pollfd.revents == file_events);
    return events;
}

int main(void)
{
    const ULONG mask = CUIS_READY_RECT1 | CUIS_READY_TIMER;

    gui_events = file_events = PTOS_POLLIN;
    assert(wait_for(mask,-1) == (LONG)mask && committed == 1 && !disarmed);
    gui_events = 0;
    assert(wait_for(mask,-1) == E_OK && !committed && disarmed == 1);
    gui_events = PTOS_POLLIN;
    commit_result = EAGAIN;
    assert(wait_for(mask,-1) == E_OK && committed == 1 && disarmed == 1);
    file_events = 0;
    assert(wait_for(mask,500) == EAGAIN && committed == 1 && disarmed == 1);
    poll_error = EACCDN;
    assert(wait_for(mask,-1) == EACCDN && !committed && disarmed == 1);
    poll_error = gui_events = 0;
    assert(wait_for(0,INT64_C(0x100000005)) == E_OK && !committed && !disarmed);
    return 0;
}
