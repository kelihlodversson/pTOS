/* Private libaes publication protocol for process descriptor completions. */
#ifndef CUIS_PROCESS_RECEIPT_H
#define CUIS_PROCESS_RECEIPT_H

#include "process_completion.h"

#define CUIS_RECEIPT_SLOTS 16U
#define CUIS_RECEIPT_RESERVE_FD 5UL
#define CUIS_RECEIPT_FINISH_LAUNCH 6UL
#define CUIS_RECEIPT_NEXT_COMPLETION 7UL
#define CUIS_RECEIPT_FLUSH 9UL /* Enqueue pending authenticated CH_EXIT records. */
#define CUIS_RECEIPT_OBSERVE 1UL
#define CUIS_RECEIPT_CONSOLE 2UL

typedef struct {
    ULONG slot, generation_low, generation_high, reserved;
    PROCESS_COMPLETION completion;
} __attribute__((aligned(4))) CUIS_PROCESS_RECEIPT;
typedef char CUIS_PROCESS_RECEIPT_LAYOUT[sizeof(CUIS_PROCESS_RECEIPT) == 48 &&
    offsetof(CUIS_PROCESS_RECEIPT,completion) == 16 ? 1 : -1];

#endif
