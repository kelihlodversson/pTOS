# Native GEMDOS calls for the hosted runtime

Arguments are in caller order. WORD and LONG denote 16 and 32 bits. Pointers
use the caller's 32-bit address width. All result records use caller byte
order. Errors are negative GEMDOS values.

## File status

| Opcode | Arguments |
| --- | --- |
| 0x14b Fstat64 | WORD flag, const char *path, STAT *out |
| 0x15d Ffstat64 | WORD fd, STAT *out |
| 0x1ac Ffstat64_32 | LONG fd, STAT *out |
| 0x12e Fsymlink | const char *target, const char *link |
| 0x12f Freadlink | WORD capacity, char *out, const char *link |

Fstat64 follows the final link when flag is zero. A nonzero flag inspects the
link itself. Both descriptor forms query the held open description, including
directories, anonymous pipes and local sockets.
Neither modifies its contents or offset. The result uses the 128-byte FreeMiNT
STAT layout in `include/hosted_runtime.h`. Timestamp fields are signed UTC
seconds and unsigned nanoseconds. Providers can supply UTC and 64-bit sizes
directly. DOS-only timestamps are interpreted as UTC at their original
two-second resolution. STAT block counts are expressed in 512-byte sectors.
Virtio-9P reports a stable inode index for each server QID, shared by path,
descriptor and indexed directory queries. Reserved fields are zero. STAT
mode bits follow FreeMiNT. Link support depends on the XFS provider. Freadlink returns a NUL
terminated buffer or a range error. Enumeration still uses Dreadents.
Frename preserves the provider's mutation rules. Cross-volume moves return
ENSAME (EXDEV in libc). The FAT provider refuses to replace a different
existing entry and leaves both files intact.

## Clock and wait calls

| Opcode | Arguments |
| --- | --- |
| 0x155 Tgettimeofday | timeval32 *tv, timezone32 *tz |
| 0x156 Tsettimeofday | const timeval32 *tv, const timezone32 *tz |
| 0x1c0 Tclock_gettime64 | WORD clock, timespec64 *out |
| 0x1c1 Pwaitword | volatile ULONG *word, ULONG expected, const timespec64 *deadline, WORD clock |
| 0x1c2 Pwakeword | volatile ULONG *word, ULONG count |

Timeval32 contains signed 32-bit seconds and microseconds. Timezone32
contains two signed 32-bit fields for minutes west and DST. Either pointer
can be NULL. The time64 layout is an eight-byte signed seconds field and
two four-byte fields for nanoseconds and zero padding. Realtime uses the
Unix epoch and the GEMDOS date/time clock. Monotonic time uses the scheduler
and Fpoll's 200 Hz tick count from boot. Setting the wall clock only changes
realtime. Tsettimeofday requires effective UID zero and a date from 1980
onward. Its fractional field is stored at millisecond precision and the
realtime clock advances on the GEMDOS timer cadence.

Pwaitword parks a managed caller if the aligned word still equals expected.
Pwakeword releases up to count waiters on the same address in the calling
process. A retained mapping lease protects the waiter's address from reuse
and lets a sibling write split its copy-on-write backing.
A mismatch returns EAGAIN, expiry ETIMEDOUT, and interruption EINTR.
Deadline is absolute in the given clock domain (0 realtime, 1 monotonic).
NULL waits indefinitely. Finite monotonic deadlines round up to a tick.
The implementation uses the single-CPU scheduler's publication protocol.

## Thread pointer and ELF TLS

Pclone at 0x190 accepts an optional aligned thread pointer in its existing V1
`tls` field for same-process threads. The kernel checks the mapping in the
startup transaction. The new thread owns the pointer value. The application
owns the underlying storage and releases it after Pthjoin confirms that the
thread has stopped. Libc can reap detached threads with Pthjoin in its reaper
thread. Exec of a new image resets the pointer. A fork that copies the
calling thread retains its pointer in the new address space.

Psetthreadptr (0x1c3, pointer) binds the current managed thread's pointer.
Pgetthreadptr (0x1c4, pointer result) returns the binding, including zero.
The x32 FS base and ARM TPIDRURO hold the pointer during user execution.
On m68k the compiler helper reads it through Pgetthreadptr. The native
loader checks an executable's PT_TLS template against its readable
PT_LOAD mappings and requires 32-byte program headers for TLS. It supplies
the program headers and load bias to the CRT. The runtime allocates and
initializes TLS before constructors.
For a dynamic executable, ld.so calls the runtime's `__ptos_tls_start`
before preinit and init arrays. The DSO loader rejects module TLS and TLS
dynamic relocations. Executable-local TLS uses offsets resolved at link time.
Typed callbacks entered on a managed THREAD can read that THREAD's TLS.
A callback entered for another process runs with a cleared thread pointer.
