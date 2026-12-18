# Native AES messaging

`appl_write(id, name, data, size)` sends one record. `name` is an unsigned
32-bit message identifier. The low 16 bits retain the GEM message namespace.
The payload is an opaque byte sequence, including an empty sequence.
The call returns zero after publication or a negative GEMDOS error.
`EMSGSIZE` indicates an oversized record. `EAGAIN` indicates backpressure.

`evnt_mesag(&message)` returns `MU_MESAG` after filling an
`AES_MESSAGE_INFO`. Its sender is the ID authenticated by the transport.
Sender zero identifies a kernel-generated child completion. The size is the
complete payload length. Repeated observations return the same queue head.

`appl_read(data, capacity)` removes one complete record and returns its
payload length. A zero-byte return consumes an empty message. An empty
queue returns `EAGAIN`. A short buffer returns `EMSGSIZE` and leaves the
record queued. A null destination is valid for an empty record. A failed
copy leaves the record queued. The byte API has no descriptor output.
Descriptors attached to a consumed record are released by the kernel.
If the record last announced by `evnt_mesag` or `evnt_multi` becomes
unavailable, `appl_read` returns `EAGAIN` and leaves the next record queued.

The `mt_` forms take an explicit `AESGLOBAL *`. Two independent
initializations in a PROCESS get distinct IDs and endpoints. An explicit
alias of the same application context shares its queue. The first
receiving THREAD owns the context's socket reads. Other receiving THREADs
receive an access error while that owner is live. When the receiving
THREAD exits, another THREAD can take ownership of the same queued head.
Retiring the AES context closes the endpoint and releases all queued
records. The socket is private to the PROCESS and closes on exec.
Polling, peeking and reading check the original mailbox binding, including
when the descriptor number has since been reused.

## Combined waits

`evnt_multi(flags, opts, out)` returns a delivered event bit mask or a
negative GEMDOS error. Zero requested flags produce a zero result.
`out` is required. `opts` is required for `MU_BUTTON`, `MU_M1`,
`MU_M2`, `MU_TIMER` or `MU_IO`. Each field is read only when its
flag is selected. Rectangle coordinates and dimensions are signed
16-bit GEM values. A rectangle's `leave` field is zero for entry and
one for exit.

`milliseconds` is a signed 64-bit duration. Zero samples readiness and
minus one imposes no deadline. The caller owns the `PTOS_POLLFD` array
and keeps it valid until the wait returns. The implementation uses each
input `fd` and `events` and writes `revents`. Nonzero `revents` contribute
`MU_IO`. The first poll captures each descriptor binding. If a descriptor
is closed and reused during the wait, it reports `PTOS_POLLNVAL`. The
first internal slot is reserved for CUIS. Messaging and keyboard requests
reserve a further slot each for the AES socket and keyboard stream.

Mouse and modifier fields are reported on a successful event return.
The key, click count and message fields are valid with `MU_KEYBD`,
`MU_BUTTON` and `MU_MESAG` respectively. The extended keyboard field is valid with `MU_KEYBD_EXT`. See [Keyboard input](keyboard.md). The message field describes
the record without consuming it. The application can size a destination
after the wait, then read the record without changing the prior result.

## Broadcast and classic GEM

`appl_broadcast` uses the same native framing as `appl_write`. LibAES
enumerates application and accessory endpoints registered at the start
of fanout and excludes the sender. Each enqueue is nonblocking. An
endpoint that exits before its enqueue is skipped. A negative result
means at least one enqueue failed and delivery to other endpoints may
already have occurred. A nonnegative result counts recipients.

The ptOS GEMlib header defaults to the native interface. Define
`AES_LEGACY_API` before including the headers to select the traditional
signatures. The corresponding `_16` functions can also be named directly.
Classic writes retain arbitrary signed-WORD byte lengths. Partial reads
and reads spanning several writes use the context's classic byte buffer.
An opaque classic fragment has native name `AES_LEGACY_BYTES`. Its bytes
are preserved. LibAES also understands canonical WORD messages generated
by the window and menu providers. Classic programs receive only the
16-bit message namespace. When a classic call has buffered a partial
stream, finish reading those bytes through the classic interface before
switching that context to native reads.

Lifecycle controls such as `CH_EXIT` and `AP_TERM` require authenticated
records. The classic adapter checks each assembled message header, even
when it spans writes. Reads of an event's extended payload remain opaque.
After an accessory resets its windows, the adapter drops queued messages
for those windows through the reset's socket serial. Desktop redraws
with window ID zero retain their place in the queue.

`shel_write(7, ...)` calls `appl_broadcast_16` with a 16-byte message.
The classic broadcast excludes the sender and system clients.

## Transport

The AF_UNIX sequenced-packet queue belongs to the registered AES context.
The kernel reserves its abstract address and stamps the sender when
publishing a record. The address identifies a non-recycled session.
The socket header contains the frame version, encoding and a big-endian
32-bit message name. Packet boundaries supply the length. The receiver
uses the serial returned by its peek to consume that exact record.

The AES socket accepts up to 32768 payload bytes per packet and has
limits of 16 records and 65536 payload bytes in total. Completed children
are published into the same queue before a later ordinary write. The
kernel builds the `CH_EXIT` payload from the retained process completion
with six big-endian classic WORDs starting at the third WORD. Consuming
that record has no effect on the independent `Pwait` result.

Protected shutdown records and window notifications use each AES context's
socket. The kernel authenticates shutdown requests, refusals and completion
records and checks the exact queue head before acknowledging consumption.
The CUIS stream calls and the wait descriptor's stream ioctl are retired. The
wait descriptor reports message readiness from the same socket queue.
