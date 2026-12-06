/* Compile for each user ABI: pointers in the public structure are native. */
#include <stddef.h>
#include "pclone.h"
#include "clone_args.h"

#define ASSERT(name, expr) typedef char assert_##name[(expr) ? 1 : -1]
ASSERT(user_pointer_width, sizeof(void *) == 4);
ASSERT(user_entry_width, sizeof(void (*)(void *)) == 4);
ASSERT(struct_size, sizeof(struct ptos_clone_args) == 32);
ASSERT(wire_size, sizeof(CLONE_USER_V1) == 32);
ASSERT(struct_alignment, __alignof__(struct ptos_clone_args) == __alignof__(uint32_t));
ASSERT(wire_alignment, __alignof__(CLONE_USER_V1) == __alignof__(struct ptos_clone_args));
ASSERT(pointer_alignment, __alignof__(void *) == __alignof__(uint32_t));
#ifdef EXPECTED_ALIGNMENT
ASSERT(target_alignment, __alignof__(struct ptos_clone_args) == EXPECTED_ALIGNMENT);
#endif
ASSERT(entry_type, __builtin_types_compatible_p(__typeof__(((CLONE_ARGS *)0)->entry), void (*)(void *)));
ASSERT(argument_type, __builtin_types_compatible_p(__typeof__(((CLONE_ARGS *)0)->argument), void *));
ASSERT(stack_type, __builtin_types_compatible_p(__typeof__(((CLONE_ARGS *)0)->stack_base), void *));
ASSERT(tls_type, __builtin_types_compatible_p(__typeof__(((CLONE_ARGS *)0)->tls), void *));
ASSERT(pid_type, __builtin_types_compatible_p(__typeof__(((CLONE_ARGS *)0)->child_pid), int32_t *));
ASSERT(tid_type, __builtin_types_compatible_p(__typeof__(((CLONE_ARGS *)0)->child_tid), int32_t *));
#define MATCH(field, offset) ASSERT(offset_##field, offsetof(struct ptos_clone_args, field) == (offset) && offsetof(CLONE_USER_V1, field) == (offset))
MATCH(flags, 0);
MATCH(entry, 4);
MATCH(argument, 8);
MATCH(stack_base, 12);
MATCH(stack_size, 16);
MATCH(tls, 20);
MATCH(child_tid, 24);
MATCH(child_pid, 28);
ASSERT(prefix_size, PTOS_CLONE_ARGS_MIN_SIZE == 28 && PTOS_CLONE_ARGS_MIN_SIZE == offsetof(struct ptos_clone_args,child_pid));
ASSERT(extended_size, PTOS_CLONE_ARGS_PID_SIZE == sizeof(struct ptos_clone_args));
ASSERT(opcode, GEMDOS_PCLONE == 0x190);
ASSERT(flags, CLONE_VM == 1 && CLONE_SAME_PROCESS == 2 && CLONE_COPY_STANDARD_HANDLES == 4 &&
       CLONE_COPY_CWD == 8 && CLONE_COPY_ALL_HANDLES == 16 && CLONE_PRIVATE_PID == 64 &&
       CLONE_MOVE_BLOCKS == 128 && CLONE_CLOSE_ON_EXEC == 256 && CLONE_SCOPED_VM == 512 &&
       PTOS_CLONE_FLAG_MASK == 991 &&
       sizeof(struct ptos_clone_blocks) == 8);
