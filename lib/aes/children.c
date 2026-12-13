/* GEM child launch and CH_EXIT encoding. */
#include "emutos.h"
#include "libaes.h"
#include "application.h"
#include "transport.h"
#include "gemerror.h"
#include "cuis_process_receipt.h"

LONG aes_child_messages(LONG session)
{
    return cuis_call6(CUIS_CHILD_RECEIPT, session, CUIS_RECEIPT_FLUSH, 0, 0, 0, 0);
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
        descriptor = cuis_call6(CUIS_CHILD_RECEIPT, session, CUIS_RECEIPT_RESERVE_FD, policy, 0, 0, 0);
        if (descriptor < 0)
            return descriptor;
    }
    request->process_fd = descriptor;
    result = (LONG)aes_gemdos_call4(GEMDOS_PEXECVE, PEXECVE_START_ATTRS, (uintptr_t)request, sizeof(*request), 0);
    if (descriptor >= 0)
        (void)cuis_call6(CUIS_CHILD_RECEIPT, session, CUIS_RECEIPT_FINISH_LAUNCH, descriptor, 0, 0, 0);
    return result;
}

LONG aes_child_defer(PEXECVE_LAUNCH *request)
{
    request->process_fd = -1;
    return (LONG)aes_gemdos_call4(GEMDOS_PEXECVE, PEXECVE_DEFER_ATTRS, (uintptr_t)request, sizeof(*request), 0);
}
