# Directory file descriptors

Include `<mint/mintbind.h>` from the pTOS SDK. All supported kernels use XFS.
`Fopen(path, PTOS_DIR_OPEN)` opens a directory for reading. The last symlink
is resolved using the ordinary drive and current-directory rules. The provider
opens the directory for enumeration and can refuse access. The GEMDOS open
mode is a WORD. The 0x50 sharing-mode encoding follows the historical deny
modes 0x00 through 0x40. Only the read access mode is accepted. Add
`PTOS_DIR_CLOEXEC` (0x80) to close the descriptor on exec. File descriptors
use the usual process table, including `Fcntl(F_GETFD/F_SETFD)`. A duplicate
starts with its close-on-exec flag clear.

`Dreadents(short fd, void *buf, uint32_t size, uint32_t flags)` is GEMDOS
0x198. It returns the number of complete record bytes copied, zero at EOF,
or a negative GEMDOS error. `Fdup` and inherited descriptors share a cursor.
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
block size, three packed local GEMDOS dates/times, mode, DOS attributes,
device, link count, ownership and index. DENT_UTC additionally validates the
three signed 64-bit Unix timestamps from providers such as virtio-9p.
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
long fd = Fopen(path, PTOS_DIR_OPEN);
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

A MiNT directory token represents a PROCESS-owned cursor. A private fork
copies its position, including any pending entry. The five historical entry
points keep the #198 contract. libcmpt opens, rewinds and closes those
cursors through `Dcursor(op, token, path, mode)` (0x199). Both its directory
read wrappers and its DOS search code read entries through 0x198. The
compatibility form uses fd -1, DENT_CURSOR and optionally DENT_STAT. The
caller initializes a ptos_cursor_request at the front of a PTOS_DENT_MAX-byte
buffer with the token and the destination's original GEMDOS name capacity.
The kernel checks capacity before consuming the entry and replaces the
request with one record. ENMFIL reports EOF. Mode 1 supplies the historical
Atari-encoded short name. Mode 0 includes the provider's 32-bit directory
index before the name in the legacy result assembled by libcmpt.

For example, after a successful read of entry A, a private fork leaves
both legacy handles positioned at B. Reading B in the child leaves B as
the parent's next entry, even if the child closes its handle. On an ordinary
inherited directory descriptor, reading B in the child advances the shared
open-file description to C for the parent. Only an explicit rewind or a
fresh open starts enumeration again.

Native programs obtain the MiNT source bindings from pt/libc. On m68k,
OrthoTOS handles the five historical PRG traps through its ordinary
missing-call handler and forwards them to libcmpt. In-kernel boot and font
scans consume the same XFS records as Dreadents.
