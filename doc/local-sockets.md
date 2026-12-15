# Local sockets

pt/OS implements local stream and sequenced-packet sockets on XFS open file
descriptions. GEMDOS retains the FreeMiNT trap numbers 0x160 through 0x16e.
The native entries occupy 0x1b0 through 0x1be. The legacy m68k stack uses
WORD handles and LONG scalar arguments. The native stack uses LONGs for
both. ARM and x32 carry equivalent arguments in registers. Socket addresses have a native
16-bit family followed by up to 128 pathname bytes. All user pointers and
lengths in the six-field FreeMiNT message header and its iovecs are 32-bit.
Legacy Fsocketpair copies out two GEMDOS WORD handles. Native Fsocketpair
copies out two signed LONG descriptors.

The implementation follows FreeMiNT's default close-on-exec policy for
Fsocket, Fsocketpair and Faccept. Fcntl can change inheritance and
O_NDELAY. A stream blocking connect waits for accept. A nonblocking stream
connect returns EINPROGRESS after entering the queue. Poll for write readiness
and read SO_ERROR to distinguish acceptance from rejection. A sequenced-packet
connect completes on admission to the listen queue. Its peer can accept later
and read any packets that were sent before the connector closed. A full listen queue
returns ETIMEDOUT. The backlog is limited to 16. SO_PEERCRED reports the
PID and effective UID and GID of the PROCESS that called connect or listen,
or created a socketpair. The connection retains that credential snapshot.

The pt/OS `PTOS_SO_PEERIDENTITY` option returns the peer's `PROCESS_IDENTITY`
captured at the same point. Its non-recycled process number distinguishes
connections across PID reuse. The snapshot remains available after the
peer closes and does not retain the peer's PROCESS or any wait rights.

Bind creates an exclusive XFS pathname marker. Its open filesystem object
identifies the endpoint, so neither a copied marker nor the replacement
of an unlinked pathname can grant access to the old endpoint. Closing a
listener drops pending connections. Its marker persists until unlink.
Existing connections survive unlink. Bind and connect use normal XFS path,
share, and access checks. RAMFS and FAT supply the object identities for
pathname binding. The marker appears as a regular directory entry, as on
FreeMiNT.

A local address whose first pathname byte is zero selects the abstract
namespace. Supply the actual address length, including the family and leading
zero. The remaining bytes form a non-empty name and can contain zero bytes.
Names compare by exact bytes and length. They have no filesystem entry and are
released when the last descriptor for the bound socket closes.

Each endpoint accepts up to 16 queued chunks and 16 KiB of payload.
SO_SNDBUF and SO_RCVBUF accept a LONG and clamp the requested size to
4–16 KiB. SOCK_SEQPACKET preserves message boundaries, supports records up to
16 KiB and discards an unread suffix on a consuming short receive. A record
larger than the configured capacity of either peer returns EMSGSIZE.
For a sequenced-packet peek, `PTOS_MSG_FULLLEN` returns the complete head
record length, even when copying only a prefix. A zero-capacity peek
copies no record bytes. With `PTOS_MSG_RESULT` on Frecvmsg, MSG_EOR
distinguishes a zero-length packet from end of file.
On a consuming sequenced-packet receive, `PTOS_MSG_NODISCARD` returns
EMSGSIZE if either buffer is too small. It leaves the entire packet
and its descriptors queued and copies no payload bytes.
SOCK_STREAM permits partial transfers. Poll and nonblocking operations
report backpressure. A write-half shutdown preserves queued data for the
reader. A read-half shutdown discards its receive queue. Broken writes
return EPIPE and deliver SIGPIPE where signals are enabled, unless the
caller uses MSG_NOSIGNAL.

## Descriptor passing

The FreeMiNT kernel does not implement descriptor passing through its
historical access-rights fields. For that ABI, pt/OS retains the FreeMiNT
behavior unless the caller sets bit 28 (MINT_MSG_RIGHTS). With that flag
the fields describe a native-endian descriptor array and a byte count.
The legacy traps use WORD elements and the native traps use LONG elements.
Bit 29 (MINT_MSG_RESULT) on Frecvmsg enables a seventh output
LONG for MSG_EOR, MSG_TRUNC and MSG_CTRUNC. Bit 30
(MSG_CMSG_CLOEXEC) publishes received descriptors close-on-exec in the
same transaction.

The pt/libc BSD API translates SCM_RIGHTS records to this format and
reports truncation through msg_flags. It combines multiple input
SCM_RIGHTS records into one batch of up to 16 descriptors. The kernel
pins the exact open descriptions. It installs new numbers in the
receiver's PROCESS table without changing the open offsets. Failure
to allocate the full receiver batch leaves the message queued. A
short control buffer installs the fitting prefix, discards excess
rights and sets MSG_CTRUNC. Peeking reports pending rights as truncated
without installing them. Plain Fread discards controls associated with
the bytes it consumes. A stream control accompanies the first byte
of its chunk. A sequenced-packet control accompanies the entire packet.

Transfer is restricted to regular-file XFS descriptions with backing
support, including anonymous or unlinked RAMFS objects. Sockets and
private or unsupported descriptions return EOPNOTSUPP. The restriction
prevents descriptor cycles. A shared file mapping retains its backing
after the last descriptor closes.

## Compatibility and scope

ParaTOS translates the guest m68k trap layout to the native pt/OS ABI,
including nested iovecs, address fields, descriptor words and option
scalars. OrthoTOS's native PRGs use the kernel's m68k traps directly.

AF_UNIX SOCK_DGRAM and networking families are
outside this implementation. Unsupported socket types return
ESOCKTNOSUPPORT and unsupported families return EAFNOSUPPORT.
