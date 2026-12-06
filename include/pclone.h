/* pTOS process-clone GEMDOS extension. */
#ifndef PCLONE_H
#define PCLONE_H

/* Pclone is configuration-gated. Functional shared-VM PROCESS/THREAD startup
 * additionally requires a supported managed scheduler context. This number
 * is in the GEMDOS namespace (trap #1), not XBIOS. */
#define GEMDOS_PCLONE 0x190

/* Pwaitpid(pid, PTOS_WAIT_EXIT_WORD, NULL) claims one exact child and
 * returns its complete unsigned Pterm word. The default MiNT encoding is
 * unchanged. A positive PID is required. */
#define PTOS_WAIT_EXIT_WORD 0x4000

/* Pclone receives the structure address and its size as separate arguments.
 * Future fields are appended. Pointer members use the application's native
 * 32-bit ABI, including on x32; they are not kernel-width integers. */
#include <stdint.h>

#define CLONE_VM                    (1U << 0) /* share ASPACE; new PROCESS unless SAME_PROCESS */
#define CLONE_SAME_PROCESS          (1U << 1) /* requires VM; resource-copy bits invalid */
#define CLONE_COPY_STANDARD_HANDLES (1U << 2)
#define CLONE_COPY_CWD              (1U << 3)
#define CLONE_COPY_ALL_HANDLES      (1U << 4) /* independent table of the new PROCESS */
/* Explicit entry in a private snapshot. Success returns the new PID, allowing
 * exact waits without cross-ASPACE copyouts. PID/TID pointers must be NULL.
 * Exclusive with VM/SAME_PROCESS. Bare flags=0 keeps its historical result. */
#define CLONE_PRIVATE_PID           (1U << 6)
/* With PRIVATE_PID, transfer two adjacent Mbindalloc blocks to the child.
 * Append struct ptos_clone_blocks after the full v1 prefix. On failure the
 * caller still owns both. Supported on m68k with private clone and mmap. */
#define CLONE_MOVE_BLOCKS           (1U << 7)
/* With COPY_ALL_HANDLES, also omit FD_CLOEXEC bindings when taking the
 * snapshot. FD_CLOFORK still applies. Used to launch a fresh image. */
#define CLONE_CLOSE_ON_EXEC         (1U << 8)
/* With VM and a new PROCESS, retain access to existing mappings and give
 * the child its own allocation scope for Malloc and Mmap. The kernel
 * reclaims that scope when its last owner exits, including fault exit. */
#define CLONE_SCOPED_VM             (1U << 9)
#define PTOS_CLONE_FLAG_MASK        (31U | CLONE_PRIVATE_PID | CLONE_MOVE_BLOCKS | CLONE_CLOSE_ON_EXEC | CLONE_SCOPED_VM)
struct ptos_clone_blocks {
    uint32_t base, companion;
};
#define PTOS_CLONE_ARGS_MIN_SIZE    28U
#define PTOS_CLONE_ARGS_PID_SIZE    32U

/* By default success returns a positive int32_t TID. child_pid is an independent PID,
 * optional even for NEW_PROCESS. Sizes 28..31 omit child_pid; >=32 includes it.
 * Unknown tail bytes are ignored after range arithmetic validation. No version
 * field. Unknown flags/non-NULL TLS fail EINVAL; unmanaged/unavailable
 * policies fail EINVFN after argument validation, without output/publication.
 * Outputs are native-aligned writable words, disjoint from each other and the
 * startup stack, entry page and trusted return-bridge page. These are initial
 * snapshots, not exit stores. ALL_HANDLES supersedes STANDARD_HANDLES and
 * gives the child its own bindings to the same open files, at the same
 * descriptor numbers. It requires PROCESS-local descriptor support and
 * starts shared-VM children with no selected DTA or search state. A private
 * snapshot inherits an independent DTA/search context. The child can select a
 * writable DTA with Fsetdta. CWD is independently selectable.
 * The void entry's normal return terminates that THREAD with status zero. */
/* The native m68k entry frame carries the argument on the stack, including
 * when the executable uses register arguments for its internal calls. */
#if defined(__m68k__) && defined(__FASTCALL__)
typedef void (__attribute__((__cdecl__)) *ptos_clone_entry)(void *);
#else
typedef void (*ptos_clone_entry)(void *);
#endif

struct ptos_clone_args {
    uint32_t flags;             /* CLONE_* policy bits */
    ptos_clone_entry entry;
    void *argument;
    void *stack_base;
    uint32_t stack_size;
    void *tls;                 /* reserved: must be NULL; TLS is independent follow-up #908 */
    int32_t *child_tid;
    int32_t *child_pid;         /* optional append-only output, present at size >= 32 */
};

#endif
