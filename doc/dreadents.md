# Directory file descriptors

Include `<mint/mintbind.h>` from the pt/OS SDK. All supported kernels use XFS.
`Fopen(path, FO_DIRECTORY)` opens a directory for reading. C callers can use
`open(path, O_RDONLY | O_DIRECTORY)`. pt/libc translates the 32-bit open
flags to the 16-bit GEMDOS mode. The last symlink
is resolved using the ordinary drive and current-directory rules. The provider
opens the directory for enumeration and can refuse access. The GEMDOS open
mode is a WORD. The 0x50 sharing-mode encoding follows the historical deny
modes 0x00 through 0x40. Only the read access mode is accepted. Add
`FO_NOINHERIT` (0x80) to close the descriptor on exec. File descriptors
use the usual process table, including `Fcntl(F_GETFD/F_SETFD)`. A duplicate
starts with both descriptor flags clear. Set `FD_CLOFORK` with `F_SETFD` to
omit a binding from a new process's clone or fork table before allocating a
child cursor. This includes redirected standard descriptors. `FD_CLOEXEC`
applies independently at exec. A staged launcher can pass
`CLONE_COPY_ALL_HANDLES | CLONE_CLOSE_ON_EXEC` to `Pclone` to omit both kinds
of binding before copying directory cursors. Ordinary `Pfork` still inherits
a close-on-exec directory at its current position. Set `FO_CLOFORK` on a directory open to publish
the descriptor with `FD_CLOFORK` already set. Other inherited bindings retain their flags.
When a managed descriptor
table is unavailable, opening with either `FO_CLOFORK` or `FO_NOINHERIT` returns EINVFN.

`Dreadents(short fd, void *buf, uint32_t size, uint32_t flags)` is GEMDOS
0x198. It returns the number of complete record bytes copied, zero at EOF,
or a negative GEMDOS error. Within one process, `Fdup` aliases share a cursor.
When a child inherits descriptors, it gets one independent cursor for each
distinct parent directory description, at the same next entry. This includes
a pending entry, deferred error or EOF. Each child alias refers to its
child-side copy. Failure to copy a provider cursor fails process creation
and leaves the parent's descriptors intact.
Opening the same path again starts an independent cursor. `Fseek(0, fd, 0)`
rewinds and discards any pending entry or error after the provider reports
success. Other offsets and origins return EINVAL. Use `Fclose` to release
the descriptor. The final reference releases the directory and any pending
entry cookie. Overlapping operations on a busy description follow the usual
XFS admission rules.

## Wire layout

The header defined in `<mint/dreadents.h>` has a fixed size of 24 bytes.

| Offset | Type | Field |
| ---: | --- | --- |
| 0 | uint32_t | Total padded record length |
| 4 | uint16_t | Validity flags |
| 6 | uint16_t | Type from the DENT_T_* constants, zero if unknown |
| 8 | uint64_t | Provider object ID, meaningful with DENT_INO |
| 16 | uint16_t | Long-name byte count excluding its NUL |
| 18 | uint16_t | Short-name byte count excluding its NUL, zero when absent |
| 20 | uint32_t | Metadata offset within this record, zero when absent |

All numeric fields use the native byte order of the caller. Native 68k is
big-endian. ARM and x32 are little-endian. Each record length is a multiple
of eight. Applications may pass unaligned buffers. Padding is zero.

The first string is the UTF-8 component. With `DENT_SHORTNAME` (1) the
provider's verified 8.3 alias follows immediately after its NUL, also in
UTF-8. An SFN-only file can have two identical names. An unavailable or
ambiguous alias has zero length. A provider lookup error leaves the entry
available to retry, including with another flag combination.

With `DENT_STAT` (2) an 80-byte `struct ptos_dirstat` follows at the next
eight-byte boundary. Its signed status is the result for this entry. On
success the record carries DENT_STAT, with 64-bit size and block count,
preferred I/O block size in bytes, three packed local GEMDOS dates/times, mode, DOS attributes,
device, link count, ownership and index. DENT_UTC additionally validates the
three signed 64-bit Unix timestamps from providers such as virtio-9p.
The block count is allocated space in 512-byte units on every filesystem.
For example, one allocated 4 KiB cluster counts as eight. A sparse file can
have a large byte length and zero allocated blocks. Legacy `Dxreaddir`
converts the count back to whole filesystem blocks as FreeMiNT does.
Providers supply their supported XATTR fields. An attribute error preserves
the name and reports the error in status, with the remaining payload zero.
Attributes refer to the entry itself, including a final symlink. An ID is
meaningful within its provider and mount lifetime. DENT_INO distinguishes
a supplied zero ID from an unavailable ID.

## Reading and validating a batch

This loop requests both names and metadata. The consumer may use memcpy on
each numeric payload and either read or skip optional fields.

```c
unsigned char buf[4096];
long fd = Fopen(path, FO_DIRECTORY);
if (fd < 0) return fd;
for (;;) {
    long n = Dreadents(fd, buf, sizeof(buf), DENT_SHORTNAME | DENT_STAT);
    if (n <= 0) {
        long closed = Fclose(fd);
        return n < 0 ? n : closed;
    }
    for (size_t pos = 0; pos < (size_t)n; ) {
        struct ptos_dirent h;
        struct ptos_dirstat st;
        const unsigned char *p = buf + pos;
        size_t end;
        if ((size_t)n - pos < sizeof(h)) goto malformed;
        memcpy(&h, p, sizeof(h));
        if (h.reclen > (size_t)n - pos || (h.reclen & 7)) goto malformed;
        end = sizeof(h) + h.namelen + 1;
        if (end > h.reclen || p[end - 1]) goto malformed;
        if (h.shortlen) {
            end += h.shortlen + 1;
            if (end > h.reclen || p[end - 1]) goto malformed;
        }
        if (h.stat_offset != ((end + 7) & ~(size_t)7) ||
            h.stat_offset > h.reclen ||
            h.reclen - h.stat_offset != sizeof(st)) goto malformed;
        memcpy(&st, p + h.stat_offset, sizeof(st));
        visit((const char *)p + sizeof(h), h.shortlen ?
              (const char *)p + sizeof(h) + h.namelen + 1 : NULL, &st);
        pos += h.reclen;
    }
}
malformed:
Fclose(fd);
return -EINVAL;
```

Zero size and a buffer too small for the first pending record return GEMDOS
ERANGE (-64). An invalid fd returns EIHNDL, a regular fd returns EPTHNF,
unsupported flags return EINVAL, and an invalid user range returns EIMBA.
If an error or the next record interrupts a batch, only the complete prefix
counts. A provider error after progress is reported on the next call.
Copyout failure leaves the unreported entry pending. EOF is stable until
rewind. Concurrent directory mutation follows provider enumeration semantics.
A removed medium can return E_CHNG and requires the caller to reopen it.
The API does not pin an entire directory snapshot.

## Historical cursors

The native kernel retires GEMDOS calls 0x128 (Dopendir), 0x129 (Dreaddir),
0x12a (Drewinddir), 0x12b (Dclosedir) and 0x142 (Dxreaddir). An ELF program
issuing those trap numbers directly receives EINVFN. The SDK and OrthoTOS
provide the MiNT interface through libcmpt.

libcmpt uses Fopen with FO_DIRECTORY and FO_NOINHERIT, Dreadents to
read, Fseek to rewind and Fclose to close. FO_SHORTNAME requests the
provider's 8.3 namespace. Native records still carry UTF-8. libcmpt converts
those names back to Atari bytes for MiNT mode 1. Mode 0 includes the original
four-byte directory index before the UTF-8 name.

DENT_SINGLE requests one record. An optional DENT_NAME_LIMIT(n) bounds the
original provider name length, including its terminating NUL and the index
prefix for long names. A small name buffer leaves the record pending.
A MiNT directory handle is the native WORD descriptor zero-extended to a
LONG. It has ordinary fd lifetime and reuse semantics. Callers synchronize
close with other uses of the same fd. The output flag `DENT_PRIMARY_SHORT`
identifies an 8.3 primary name on a descriptor opened with `FO_SHORTNAME`.
libcmpt uses that flag to select the MiNT result layout for each returned entry.

After a successful read of entry A, both processes have B as their next
entry. Reading B, rewinding or closing a handle in the child leaves the
parent at B. This applies to both the historical handles and native directory
descriptors.

Native programs obtain the MiNT source bindings from pt/libc. On m68k,
OrthoTOS handles the five historical PRG traps through its ordinary
missing-call handler and forwards them to libcmpt. In-kernel boot and font
scans consume the same XFS records as Dreadents.
