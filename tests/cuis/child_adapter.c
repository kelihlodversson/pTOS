/* Production libaes adapter with modeled process descriptor receipts. */
#include <stdio.h>
#include <stdlib.h>
#include "emutos.h"
#include "gem.h"
#include "gemerror.h"
#include "string.h"
#include "../../lib/aes/children.c"

#define VERIFY(c) do { if (!(c)) { fprintf(stderr,"child adapter:%d: %s\n",__LINE__,#c); abort(); } } while (0)
static PROCESS_COMPLETION completions[2];
static ULONG next_completion, policy, last_mode;
static LONG publication_error, reserve_error, launch_error, snapshot_error;
static unsigned launches, finishes;
static PEXECVE_LAUNCH launched;
static const LONG session_id = 71;

LONG cuis_call6(ULONG function, UQUAD session, UQUAD action, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    CUIS_PROCESS_RECEIPT *receipt = (CUIS_PROCESS_RECEIPT *)(uintptr_t)a;

    VERIFY(function == CUIS_STREAM_RECEIPT && session == (UQUAD)session_id);
    switch (action) {
    case CUIS_RECEIPT_NEXT_COMPLETION:
        VERIFY(b == sizeof(*receipt) && !c && !d);
        if (snapshot_error) return snapshot_error;
        if (next_completion == 2) return 0;
        receipt->slot = next_completion;
        receipt->generation_low = 23 + next_completion;
        receipt->completion = completions[next_completion];
        return 1;
    case CUIS_RECEIPT_PUBLISH_COMPLETION:
        {
            const short *message = (const short *)(uintptr_t)c;
            const PROCESS_COMPLETION *completed = &completions[next_completion];
            short expected = completed->kind == PROCESS_COMPLETION_SIGNAL ?
                             (short)(completed->signal << 8) : (short)completed->status;
            VERIFY(b == sizeof(*receipt) && d == (CUIS_STREAM_WORDS | 16) && receipt->slot == next_completion);
            VERIFY(receipt->generation_low == 23 + next_completion && message[0] == CH_EXIT);
            VERIFY(!message[1] && !message[2] && message[3] == completed->pid && message[4] == expected);
            VERIFY(!message[5] && !message[6] && !message[7]);
            if (publication_error) return publication_error;
            next_completion++;
            return E_OK;
        }
    case CUIS_RECEIPT_RESERVE_FD:
        VERIFY(!b && !c && !d);
        policy = (ULONG)a;
        return reserve_error ? reserve_error : 17;
    case CUIS_RECEIPT_FINISH_LAUNCH:
        VERIFY(a == 17 && !b && !c && !d);
        finishes++;
        return E_OK;
    }
    abort();
}
UQUAD aes_gemdos_call4(ULONG function, UQUAD mode, UQUAD address, UQUAD size, UQUAD reserved)
{
    const PEXECVE_LAUNCH *request = (const PEXECVE_LAUNCH *)(uintptr_t)address;
    VERIFY(function == GEMDOS_PEXECVE && size == sizeof(*request) && !reserved);
    VERIFY(mode == PEXECVE_START_ATTRS || mode == PEXECVE_DEFER_ATTRS);
    last_mode = (ULONG)mode;
    launched = *request;
    if (mode == PEXECVE_DEFER_ATTRS) return E_OK;
    launches++;
    return launch_error ? (QUAD)launch_error : 123;
}
int main(void)
{
    PEXECVE_LAUNCH request = {0};

    request.path = 0x12000;
    request.argv = 0x13000;
    request.envp = 0x14000;
    request.directory = 0x15000;
    completions[0].pid = 42;
    completions[0].kind = PROCESS_COMPLETION_NORMAL;
    completions[0].status = 0xffff;
    completions[1].pid = 41;
    completions[1].kind = PROCESS_COMPLETION_SIGNAL;
    completions[1].signal = 4;
    snapshot_error = EIMBA;
    VERIFY(aes_child_messages(session_id) == EIMBA && !next_completion);
    snapshot_error = 0;
    publication_error = EAGAIN;
    VERIFY(aes_child_messages(session_id) == E_OK && !next_completion);
    publication_error = EIMBA;
    VERIFY(aes_child_messages(session_id) == EIMBA && !next_completion);
    publication_error = 0;
    VERIFY(aes_child_messages(session_id) == E_OK && next_completion == 2);
    VERIFY(aes_child_messages(session_id) == E_OK && next_completion == 2);
    reserve_error = EAGAIN;
    VERIFY(aes_child_launch(session_id, &request, FALSE, TRUE) == EAGAIN && !launches && !finishes);
    reserve_error = 0;
    launch_error = ENSMEM;
    VERIFY(aes_child_launch(session_id, &request, FALSE, TRUE) == ENSMEM && launches == 1 && finishes == 1);
    launch_error = 0;
    VERIFY(aes_child_launch(session_id, &request, TRUE, TRUE) == 123 && launches == 2 && finishes == 2);
    VERIFY(policy == (CUIS_RECEIPT_OBSERVE | CUIS_RECEIPT_CONSOLE) && launched.process_fd == 17);
    VERIFY(launched.directory == request.directory);
    VERIFY(aes_child_launch(session_id, &request, TRUE, FALSE) == 123 && policy == CUIS_RECEIPT_CONSOLE);
    VERIFY(aes_child_launch(session_id, &request, FALSE, FALSE) == 123 && launched.process_fd == -1);
    VERIFY(launches == 4 && finishes == 3);
    VERIFY(aes_child_defer(&request) == E_OK && last_mode == PEXECVE_DEFER_ATTRS && launched.process_fd == -1);
    VERIFY(launched.path == request.path && launched.argv == request.argv && launched.envp == request.envp);
    puts("Production libaes CHILD policy: completion encoding, retry, launch reservation and cleanup: PASS");
    return 0;
}
