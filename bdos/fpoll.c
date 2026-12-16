/* GEMDOS descriptor readiness and scheduler-backed monotonic waits. */
#include "emutos.h"
#include "bdosstub.h"
#include "../bios/bios.h"
#include "console.h"
#include "fpoll_kernel.h"
#include "fs.h"
#include "gemerror.h"
#include "kheap.h"
#include "kproc.h"
#include "ksched.h"
#include "ksched_sequence.h"
#include "ksignal.h"
#include "process_files.h"
#include "user_callback.h"

#define POLL_READ_EVENTS  (PTOS_POLLIN | PTOS_POLLRDNORM)
#define POLL_WRITE_EVENTS (PTOS_POLLOUT | PTOS_POLLWRNORM)
#define POLL_PRI_EVENTS   (PTOS_POLLPRI | PTOS_POLLRDBAND)

typedef struct {
    FS_FILE_REFERENCE file;
    UQUAD generation;
    WORD bios;
} POLL_REFERENCE;

typedef struct {
    const PROCESS_FILES *files;
    UQUAD epoch;
    UQUAD deadline;
    UQUAD sample_tick, provider_tick;
    BOOL finite, sample, provider;
} POLL_WAIT;

static volatile UQUAD ticks;
static KSCHED_WAIT_SEQUENCE readiness_changes;

void fpoll_tick(void)
{
    ticks++;
#if CONF_WITH_SIGNALS
    ksignal_timer_tick(ticks);
#endif
}

void fpoll_notify(void)
{
    ksched_wake_sequence(&readiness_changes);
}

void fpoll_observe(KSCHED_WAIT_OBSERVATION *observation)
{
    ksched_sequence_observe(&readiness_changes, observation);
}

UQUAD fpoll_now(void)
{
    uintptr_t flags = kowner_irq_save();
    UQUAD now = ticks;
    kowner_irq_restore(flags);
    return now;
}

static BOOL poll_user_context_allowed(void)
{
#if CONF_WITH_USER_CALLBACKS
    if (user_callback_active())
        return FALSE;
#endif
    return ksched_spawn_allowed() && ksched_exit_thread(run);
}

static BOOL deadline_reached(UQUAD now, UQUAD deadline)
{
    /* The largest supported interval is shorter than half the tick range. */
    return now - deadline < (1ULL << 63);
}

static BOOL poll_wake(void *argument)
{
    const POLL_WAIT *wait = argument;
    UQUAD now = fpoll_now();

    return (wait->finite && deadline_reached(now, wait->deadline)) ||
           (wait->provider && deadline_reached(now, wait->provider_tick)) ||
           (wait->sample && now != wait->sample_tick) ||
           (wait->files && (wait->files->retiring || wait->files->epoch != wait->epoch));
}

static LONG bios_status(WORD handle, UWORD events)
{
    LONG ready = 0;

    if ((events & FS_READY_READ) && console_input_status(HXFORM(handle)))
        ready |= FS_READY_READ;
    if ((events & FS_READY_WRITE) && bcostat(HXFORM(handle)))
        ready |= FS_READY_WRITE;
    return ready;
}

static LONG poll_pin(const PROCESS_FILES *files, LONG fd, UQUAD expected, POLL_REFERENCE *reference)
{
    LONG error;

    if (fd < 0)
        return E_OK;
    error = process_files_poll_pin(files, fd, expected, &reference->file,
                                   &reference->bios, &reference->generation);
    return error == EIHNDL || error == EACCDN ? E_OK : error;
}

static LONG poll_bios_status(const POLL_REFERENCE *reference, UWORD events)
{
    if (reference->file.owned) {
        FS_HANDLE handle;
        LONG error = fs_reference_lookup(&reference->file, &handle);

        if (error)
            return error == EACCDN ? EAGAIN : error;
    }
    return bios_status(reference->bios, events);
}

static BOOL poll_binding_current(const PROCESS_FILES *files, LONG fd,
                                 const POLL_REFERENCE *reference)
{
    return process_files_binding_matches(files, fd, reference->generation);
}

static UWORD poll_revents(const PTOS_POLLFD *fd, const POLL_REFERENCE *reference,
                         POLL_WAIT *wait)
{
    UWORD events = 0, result = 0;
    LONG ready;

    if (fd->fd < 0)
        return 0;
    if (!poll_binding_current(wait->files, fd->fd, reference))
        return PTOS_POLLNVAL;

    if (fd->events & POLL_READ_EVENTS) events |= FS_READY_READ;
    if (fd->events & POLL_WRITE_EVENTS) events |= FS_READY_WRITE;
    if (fd->events & POLL_PRI_EVENTS) events |= FS_READY_PRIORITY;

    if (reference->bios) {
        /* Legacy BIOS status vectors lack a notification contract. Recheck
         * interested devices at the tick, on their own THREAD's stack. */
        ready = DISK_CALL(poll_bios_status(reference, events));
        if ((events & FS_READY_WRITE) ||
            ((events & FS_READY_READ) && reference->bios != H_Print))
            wait->sample = TRUE;
    } else {
        UQUAD next = 0;

        ready = DISK_CALL(fs_reference_ready_at(&reference->file, events, &next));
        if (ready >= 0 && (ready & FS_READY_RESAMPLE) &&
            (!wait->provider || deadline_reached(wait->provider_tick, next))) {
            wait->provider_tick = next;
            wait->provider = TRUE;
        }
    }
    if (ready == EAGAIN) {
        /* An admitted alias can be flushing the same description. */
        wait->sample = TRUE;
        return 0;
    }
    if (ready == EIHNDL || ready == E_CHNG) return PTOS_POLLNVAL;
    if (ready < 0) return PTOS_POLLERR;

    if (ready & FS_READY_READ) result |= fd->events & POLL_READ_EVENTS;
    if (ready & FS_READY_WRITE) result |= fd->events & POLL_WRITE_EVENTS;
    if (ready & FS_READY_PRIORITY) result |= fd->events & POLL_PRI_EVENTS;
    if (ready & FS_READY_ERROR) result |= PTOS_POLLERR;
    if (ready & FS_READY_HANGUP) result |= PTOS_POLLHUP;
    return result;
}

static PTOS_POLLFD *poll_entry(void *entries, BOOL bound, ULONG i)
{
    return bound ? &((PTOS_BOUND_POLLFD *)entries)[i].pollfd : &((PTOS_POLLFD *)entries)[i];
}

static LONG poll_wait(void *entries, ULONG nfds, BOOL bound, QUAD timeout, UQUAD start,
                      PROCESS_FD max_fd)
{
    PROCESS_FILE_OPERATION operation = PROCESS_FILE_OPERATION_INIT;
    KSCHED_CLEANUP_SCOPE cleanup = {0};
    KPROC *owner = NULL;
    POLL_REFERENCE *references = NULL;
    POLL_WAIT wait = {0};
    BOOL interrupted = FALSE;
    ULONG i;
    LONG result = E_OK;

    ksched_cleanup_begin(&cleanup);
    if (nfds) {
        result = process_files_operation_begin(run, &operation);
        if (result)
            goto done;
        if (!operation.table) {
            result = EINVFN;
            goto done;
        }
        wait.files = operation.table;
        references = kalloc(nfds * sizeof(*references));
        if (!references) {
            result = ENSMEM;
            goto done;
        }
        for (i = 0; i < nfds; i++) {
            PTOS_BOUND_POLLFD *entry = bound ? &((PTOS_BOUND_POLLFD *)entries)[i] : NULL;
            PTOS_POLLFD *pollfd = poll_entry(entries, bound, i);
            BOOL capture = entry && (pollfd->events & PTOS_POLL_CAPTURE_BINDING);
            UQUAD expected = entry && !capture ? entry->binding : 0;
            BOOL absent = entry && !capture && !expected && (pollfd->events & PTOS_POLL_EXACT_BINDING);

            if (!absent && pollfd->fd <= max_fd) {
                result = poll_pin(wait.files, pollfd->fd, expected, &references[i]);
                if (result)
                    goto done;
            }
            if (capture) {
                entry->binding = references[i].generation;
                pollfd->events = (pollfd->events & ~PTOS_POLL_CAPTURE_BINDING) | PTOS_POLL_EXACT_BINDING;
            }
        }
        /* Snapshot admission ends with the non-yielding pins. The separate
         * identity reference owns the table until these pins are released. */
        owner = kproc_retain_live(operation.owner);
        if (!owner) {
            result = EACCDN;
            goto done;
        }
        process_files_operation_end(&operation);
    }

    wait.finite = timeout > 0;
    /* A tick may arrive immediately after start. Round up the interval and
     * allow that partial initial tick to avoid completing a sleep early. */
    if (wait.finite)
        wait.deadline = start + ((UQUAD)timeout + 4) / 5 + 1;

    for (;;) {
        KSCHED_WAIT_OBSERVATION observation;
        KSCHED_WAIT_RESULT status;

        if (ksched_cancellation_pending() || (wait.files && wait.files->retiring)) {
            result = EACCDN;
            break;
        }
        fpoll_observe(&observation);
        wait.sample_tick = fpoll_now();
        wait.sample = FALSE;
        wait.provider = FALSE;

        for (i = 0; i < nfds; i++) {
            PTOS_POLLFD *fd = poll_entry(entries, bound, i);

            fd->revents = poll_revents(fd, &references[i], &wait);
        }

        /* A later BIOS status vector can reenter and invalidate an earlier
         * sample. Validate every binding after the last vector has returned. */
        if (wait.files && wait.files->retiring) {
            result = EACCDN;
            break;
        }
        result = 0;
        for (i = 0; i < nfds; i++) {
            PTOS_POLLFD *fd = poll_entry(entries, bound, i);

            if (fd->fd >= 0 && !poll_binding_current(wait.files, fd->fd, &references[i]))
                fd->revents = PTOS_POLLNVAL;
            if (fd->revents)
                result++;
        }
        if (result || !timeout || (wait.finite && deadline_reached(fpoll_now(), wait.deadline)))
            break;
        if (interrupted) {
            result = EINTR;
            break;
        }
        /* Changes during the scan are accounted for by binding validation.
         * Use the current epoch to observe changes while asleep. */
        wait.epoch = wait.files ? wait.files->epoch : 0;
        status = ksched_wait_signal_observed(poll_wake, &wait, &observation);
        if (status == KSCHED_WAIT_SIGNAL) {
            /* The scheduler predicate only observes wake hints. Perform a
             * full descriptor sample before returning an interruption. */
            interrupted = TRUE;
            continue;
        }
        if (status != KSCHED_WAIT_READY) {
            result = status == KSCHED_WAIT_CANCELLED ? EACCDN : EINVFN;
            break;
        }
    }

done:
    process_files_operation_end(&operation);
    if (references) {
        for (i = 0; i < nfds; i++)
            if (references[i].file.owned)
                fs_reference_unpin(&references[i].file);
        kfree(references);
    }
    kproc_release(owner);
    if (ksched_cancellation_pending())
        result = EACCDN;
    ksched_cleanup_end(&cleanup);
    return result;
}

static LONG poll_user(UQUAD address, UQUAD nfds, QUAD timeout, BOOL bound, PROCESS_FD max_fd)
{
    KPROC_USER_COPY output = {0};
    void *entries;
    ULONG bytes;
    LONG result;
    UQUAD start = fpoll_now();
    if (timeout < -1 || nfds > PTOS_POLL_MAX)
        return EINVAL;
    if (!poll_user_context_allowed())
        return EINVFN;
    if (!nfds)
        return poll_wait(NULL, 0, bound, timeout, start, max_fd);
    if (!address || (VADDR)address != address)
        return EIMBA;

    bytes = (ULONG)nfds * (bound ? sizeof(PTOS_BOUND_POLLFD) : sizeof(PTOS_POLLFD));
    entries = kalloc(bytes);
    if (!entries)
        return ENSMEM;
    result = kproc_user_copy_begin(&output, (VADDR)address, bytes, TRUE);
    if (!result)
        result = kproc_copy_from_user_checked(entries, (VADDR)address, bytes);
    if (!result)
        result = poll_wait(entries, (ULONG)nfds, bound, timeout, start, max_fd);
    if (result >= 0 && !kproc_user_copy_write(&output, entries))
        result = EIMBA;
    kproc_user_copy_end(&output);
    kfree(entries);
    return result;
}

LONG xfpoll_time64(UQUAD address, UQUAD nfds, QUAD timeout)
{
    return poll_user(address, nfds & ~(UQUAD)PTOS_POLL_BINDINGS, timeout,
                     (nfds & PTOS_POLL_BINDINGS) != 0, INT32_MAX);
}

LONG xfpoll_legacy(UQUAD address, UQUAD nfds, LONG timeout)
{
    return poll_user(address, nfds, timeout < 0 ? -1 : timeout, FALSE, INT16_MAX);
}

LONG xfselect_legacy(UWORD timeout, UQUAD read, UQUAD write, UQUAD except)
{
    static const UWORD events[3] = { PTOS_POLLIN, PTOS_POLLOUT, PTOS_POLLPRI };
    UQUAD addresses[3] = { read, write, except };
    KPROC_USER_COPY masks[3] = {{0}};
    ULONG wanted[3] = {0}, ready[3] = {0};
    PTOS_POLLFD files[32];
    ULONG requested, count = 0, i, j;
    LONG result = E_OK;
    UQUAD start = fpoll_now();

    if (!poll_user_context_allowed())
        return EINVFN;
    for (i = 0; i < ARRAY_SIZE(addresses); i++) {
        if (!addresses[i])
            continue;
        if ((VADDR)addresses[i] != addresses[i]) {
            result = EIMBA;
            goto done;
        }
        result = kproc_user_copy_begin(&masks[i], (VADDR)addresses[i], sizeof(wanted[i]), TRUE);
        if (!result)
            result = kproc_copy_from_user_checked(&wanted[i], (VADDR)addresses[i], sizeof(wanted[i]));
        if (result)
            goto done;
    }

    requested = wanted[0] | wanted[1] | wanted[2];
    for (i = 0; i < 32; i++) {
        ULONG bit = 1UL << i;

        if (!(requested & bit))
            continue;
        files[count].fd = i;
        files[count].events = 0;
        for (j = 0; j < ARRAY_SIZE(events); j++)
            if (wanted[j] & bit)
                files[count].events |= events[j];
        count++;
    }
    result = poll_wait(files, count, FALSE, timeout ? (QUAD)timeout : -1, start, INT16_MAX);
    if (result < 0)
        goto done;
    result = 0;
    for (i = 0; i < count; i++) {
        if (files[i].revents & PTOS_POLLNVAL) {
            ready[0] = ready[1] = ready[2] = 0;
            result = EIHNDL;
            break;
        }
        for (j = 0; j < ARRAY_SIZE(events); j++)
            if ((files[i].events & events[j]) &&
                (files[i].revents & (events[j] | PTOS_POLLERR | PTOS_POLLHUP))) {
                ready[j] |= 1UL << files[i].fd;
                result++;
            }
    }
    for (i = 0; i < ARRAY_SIZE(addresses); i++) {
        if (!addresses[i])
            continue;
        for (j = i + 1; j < ARRAY_SIZE(addresses); j++)
            if (addresses[j] == addresses[i]) {
                ready[i] |= ready[j];
                addresses[j] = 0;
            }
        if (!kproc_user_copy_write(&masks[i], &ready[i]))
            result = EIMBA;
    }
done:
    /* Each prepared mask opens a nested cleanup scope. */
    for (i = ARRAY_SIZE(masks); i > 0; i--)
        kproc_user_copy_end(&masks[i - 1]);
    return result;
}
