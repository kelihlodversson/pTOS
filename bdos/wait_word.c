/* Address-based, process-private waits on the single-CPU scheduler.
 * GPL-2.0-or-later. See doc/license.txt.
 */
#include "emutos.h"
#include "bdosstub.h"
#include "fpoll_kernel.h"
#include "gemerror.h"
#include "hosted_runtime.h"
#include "kproc.h"
#include "ksched.h"
#include "ksched_sequence.h"

typedef struct word_wait WORD_WAIT;
struct word_wait {
    WORD_WAIT *next;
    const KPROC_USER_COPY *word;
    KSCHED_WAIT_SEQUENCE event;
    GEMDOS_TIMESPEC64 deadline;
    UQUAD ticks;
    BOOL timed, woken, realtime;
};
static WORD_WAIT *waiters;

static BOOL elapsed(const WORD_WAIT *wait)
{
    if (!wait->timed)
        return FALSE;
    if (wait->realtime) {
        GEMDOS_TIMESPEC64 now = gemdos_realtime();
        return now.seconds > wait->deadline.seconds ||
               (now.seconds == wait->deadline.seconds &&
                now.nanoseconds >= wait->deadline.nanoseconds);
    }
    return fpoll_now() >= wait->ticks;
}

static BOOL word_ready(void *context)
{
    const WORD_WAIT *wait = context;
    return wait->woken || elapsed(wait);
}

static LONG read_deadline(uintptr_t address, WORD_WAIT *wait)
{
    GEMDOS_TIMESPEC64 deadline;
    ULONG partial;
    LONG rc = kproc_copy_from_user_checked(&deadline, address, sizeof(deadline));

    if (rc < 0)
        return rc;
    if (deadline.nanoseconds >= 1000000000UL || deadline.reserved)
        return EINVAL;
    wait->deadline = deadline;
    if (wait->realtime || deadline.seconds < 0)
        return E_OK;
    partial = (deadline.nanoseconds + 4999999UL) / 5000000UL;
    if ((UQUAD)deadline.seconds > (~0ULL - partial) / 200)
        return EOVERFLOW;
    wait->ticks = (UQUAD)deadline.seconds * 200 + partial;
    return E_OK;
}

static LONG pin_word(KPROC_USER_COPY *word, uintptr_t address)
{
    if (!ksched_spawn_allowed() || !ksched_exit_thread(run))
        return EINVFN;
    if (!address || address > UINT32_MAX || (address & 3))
        return EINVAL;
    return kproc_user_copy_begin(word, address, sizeof(ULONG), FALSE);
}

LONG gemdos_wait_word(uintptr_t address, ULONG expected, uintptr_t deadline, WORD clock)
{
    KPROC_USER_COPY word = {0};
    WORD_WAIT wait = {.word = &word, .timed = deadline != 0};
    KSCHED_WAIT_RESULT status;
    uintptr_t irq;
    ULONG value;
    LONG rc;

    if (clock != PTOS_CLOCK_REALTIME && clock != PTOS_CLOCK_MONOTONIC)
        return EINVAL;
    wait.realtime = clock == PTOS_CLOCK_REALTIME;
    if (deadline) {
        rc = read_deadline(deadline, &wait);
        if (rc < 0)
            return rc;
    }
    rc = pin_word(&word, address);
    if (rc < 0)
        return rc;

    /* Reading the pinned word and publishing the stack registration are
     * one non-yielding transaction. The mapping lease prevents address reuse. */
    irq = kowner_irq_save();
    if (!kproc_user_copy_read(&word, &value))
        rc = EIMBA;
    else if (value != expected)
        rc = EAGAIN;
    else if (word.lease && !kaspace_copy_hold_mapping(word.lease))
        rc = EACCDN;
    else {
        WORD_WAIT **link;

        wait.next = waiters;
        waiters = &wait;
        while (!word_ready(&wait)) {
            KSCHED_WAIT_OBSERVATION observation;

            ksched_sequence_observe(&wait.event, &observation);
            status = ksched_wait_signal_observed(word_ready, &wait, &observation);
            if (status != KSCHED_WAIT_READY) {
                rc = status == KSCHED_WAIT_SIGNAL ? EINTR :
                     status == KSCHED_WAIT_CANCELLED ? EACCDN : EINVFN;
                break;
            }
        }
        if (!rc)
            rc = wait.woken ? E_OK : ETIMEDOUT;
        for (link = &waiters; *link != &wait; link = &(*link)->next)
            ;
        *link = wait.next;
    }
    kowner_irq_restore(irq);
    kproc_user_copy_end(&word);
    ksched_cancel_point();
    return rc;
}

LONG gemdos_wake_word(uintptr_t address, ULONG count)
{
    KPROC_USER_COPY word = {0};
    WORD_WAIT *wait;
    uintptr_t irq;
    LONG rc;

    if (count > INT32_MAX)
        return EINVAL;
    rc = pin_word(&word, address);
    if (rc < 0)
        return rc;
    irq = kowner_irq_save();
    for (wait = waiters; wait && (ULONG)rc < count; wait = wait->next) {
        if (wait->woken || wait->word->process != word.process ||
            wait->word->space != word.space || wait->word->address != word.address)
            continue;
        if (elapsed(wait))
            continue;
        wait->woken = TRUE;
        ksched_wake_sequence(&wait->event);
        rc++;
    }
    kowner_irq_restore(irq);
    kproc_user_copy_end(&word);
    return rc;
}
