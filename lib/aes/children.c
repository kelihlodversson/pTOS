/* GEM child launch and CH_EXIT encoding. */
#include "emutos.h"
#include "libaes.h"
#include "application.h"
#include "transport.h"
#include "gemerror.h"
#include "cuis_process_receipt.h"

LONG aes_child_messages(LONG session)
{
    ULONG i;

    for (i = 0; i < CUIS_RECEIPT_SLOTS; i++) {
        CUIS_PROCESS_RECEIPT receipt;
        short message[8] = {CH_EXIT, 0, 0, 0, 0, 0, 0, 0};
        LONG result = cuis_call6(CUIS_STREAM_RECEIPT, session, CUIS_RECEIPT_NEXT_COMPLETION,
                                 (uintptr_t)&receipt, sizeof(receipt), 0, 0);
        if (result <= 0)
            return result;
        message[3] = (short)receipt.completion.pid;
        message[4] = (short)(receipt.completion.kind == PROCESS_COMPLETION_SIGNAL ?
                             (UWORD)receipt.completion.signal << 8 : receipt.completion.status);
        result = cuis_call6(CUIS_STREAM_RECEIPT, session, CUIS_RECEIPT_PUBLISH_COMPLETION,
                            (uintptr_t)&receipt, sizeof(receipt), (uintptr_t)message,
                            CUIS_STREAM_WORDS | sizeof(message));
        if (result == EAGAIN || result == EIHNDL)
            return E_OK;
        if (result < 0)
            return result;
    }
    return E_OK;
}

LONG aes_child_launch(LONG session, PEXECVE_LAUNCH *request, BOOL console, BOOL observed)
{
    ULONG policy = (console ? CUIS_RECEIPT_CONSOLE : 0) | (observed ? CUIS_RECEIPT_OBSERVE : 0);
    LONG descriptor = -1;
    LONG result;

    if (observed) {
        result = aes_child_messages(session);
        if (result < 0)
            return result;
    }
    if (policy) {
        descriptor = cuis_call6(CUIS_STREAM_RECEIPT, session, CUIS_RECEIPT_RESERVE_FD, policy, 0, 0, 0);
        if (descriptor < 0)
            return descriptor;
    }
    request->process_fd = descriptor;
    result = (LONG)aes_gemdos_call4(GEMDOS_PEXECVE, PEXECVE_START_ATTRS, (uintptr_t)request, sizeof(*request), 0);
    if (descriptor >= 0)
        (void)cuis_call6(CUIS_STREAM_RECEIPT, session, CUIS_RECEIPT_FINISH_LAUNCH, descriptor, 0, 0, 0);
    return result;
}

LONG aes_child_defer(PEXECVE_LAUNCH *request)
{
    request->process_fd = -1;
    return (LONG)aes_gemdos_call4(GEMDOS_PEXECVE, PEXECVE_DEFER_ATTRS, (uintptr_t)request, sizeof(*request), 0);
}
