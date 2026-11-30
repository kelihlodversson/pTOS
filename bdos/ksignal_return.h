#ifndef KSIGNAL_RETURN_H
#define KSIGNAL_RETURN_H

#include "ksignal.h"

#if CONF_WITH_SIGNALS
#include "syscall_return.h"

/* At an outer user return, with an authenticated free-standing register
 * image and after syscall cleanup. Return TRUE to enter the handler. */
BOOL ksignal_deliver(const SYSCALL_USER_IMAGE *image,
                     VADDR *handler, VADDR *stack, VADDR *bridge, ULONG *signal);
/* Kernel-owned restoration is restricted to the immutable trampoline.
 * Psigreturn from C longjmp instead unwinds the signal state in place. */
BOOL ksignal_restore(VADDR pc, SYSCALL_USER_IMAGE *image);
#endif
#endif
