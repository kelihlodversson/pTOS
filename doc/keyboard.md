# Keyboard input

CUIS routes physical keyboard input to the focused input context. Native
applications can read `V:/dev/kbd` directly or use the extended AES event
API. GEM applications can continue using `evnt_keybd` and `MU_KEYBD`.
The physical BIOS console and terminal input remain available through
their existing interfaces.

## Device records

Open `KBD_PATH` read-only after creating a CUIS session. The descriptor
usually binds to the implicit session. Before reading or registering
chords, an application can pass a `uint32_t` owned session handle to
`KBD_BIND_SESSION`. Separate opens have separate queues. Use one reader
thread per open file description. The descriptor belongs to its opening
process and is excluded from descriptor inheritance.

Each `KBD_STATE` contains 32 bytes. Bit (n) is bit (nmod 8) in
byte n / 8, numbered from the least significant bit. Byte zero
contains flags. Bytes 1–16 store Atari physical scancodes and bytes
17–31 store native extensions. A physical key identity k maps to
record bit 8+k. Key zero, unused Atari scancodes and unassigned
extension slots are reserved. The extension identities in [kbd.h](../include/kbd.h)
start at 128 for right Ctrl, right Alt and the two Meta keys. Further
assignments cover PC function and navigation keys, keypad keys, locks,
menu, media keys and international keys. Hardware support varies.
On PS/2, USB HID and virtio keyboards, the numeric keypad digits and decimal
point use Atari identities `0x67`–`0x71`, independently of the navigation cluster.
Alt with arrow keys, Insert or Home remains keyboard input. Pointer motion
and button events come through the pointer input path.

| Flags byte | Meaning |
| --- | --- |
| 0x00 | Ordinary focused state. An empty payload releases all previously visible keys. |
| 0x01 | Global state. A nonempty payload starts the exact registered chord. An empty payload confirms its physical release. |
| 0x02 | Cancel ordinary state and discard its pending actions and repeats. |
| 0x03 | Cancel the active global candidate. |

Keep a separate previous payload for each stream. For a state snapshot,
makes are new bits absent from the previous bitmap and breaks are old
bits absent from the new bitmap. Consume and ignore an entire record if
any flag bit 2–7 is set or if a CANCEL record carries a nonzero payload.
CANCEL invalidates its class without generating physical breaks.

The queue contains complete changed snapshots. An open queues its initial
state. On transfer to a different context, CUIS queues an ordinary
CANCEL for the old context after its pending records and an initial
ordinary snapshot for the new context. Keys physically held at transfer,
including modifiers, stay excluded from the new context until they have
been released and pressed again. The same context can switch surfaces
without a keyboard reset.

Use read buffers whose length is a multiple of 32. Reads return complete
records only. An empty nonblocking read returns `EAGAIN`. A blocking read
waits for the first available record and can return fewer than requested.
Session retirement prevents further delivery. Once pending records are
consumed, the descriptor reports hangup.

If the reader falls behind, CUIS drops its undelivered backlog and signals
`POLLERR` until the reader acknowledges it through `EOVERFLOW`. If a read
already copied records, it returns those bytes and leaves the error pending.
`EOVERFLOW` invalidates both client caches and any outstanding action or
repeat. The next four records are ordinary CANCEL, global CANCEL, current
ordinary state and current global state. Consume both CANCELs idempotently.
Use the snapshots to restore visible state without generating a new press
or enabling shortcut confirmation. The ordinary snapshot honors focus
exclusions and suppression. The global snapshot contains only an active
authorized chord, if any. Subsequent changes follow the four recovery
records. Another overflow invalidates any unread remainder and restarts the
sequence. Lost transient transitions cannot be reconstructed.

After reading a record, a layout engine can use `KBD_GET_CAPS` to obtain
the latched Caps Lock state captured with the most recently read ordinary
snapshot. Pass a writable `uint32_t`. Reading a new snapshot replaces the
previous value. This keeps layout translation ordered through focus changes
and overflow, while the record itself continues to carry physical bits.

## Global shortcuts

`KBD_REGISTER_GLOBAL` and `KBD_UNREGISTER_GLOBAL` take a `KBD_STATE`
with byte zero clear. The default policy permits chords containing
Ctrl or Meta and at least one nonmodifier. Unassigned keys and reserved
reset combinations are rejected. Live registrations cannot duplicate an
exact pattern. A reader can register up to eight chords. An administrator
can use `KBD_GLOBAL_POLICY` with a `uint32_t` mask of `KBD_ALLOW_CTRL`
and `KBD_ALLOW_META`. Zero disables registration and revokes existing
chords. Policy changes revoke ineligible chords and cancel any active
candidate affected. The kernel configuration can disable this feature
entirely. Registrations expire with the description or CUIS session.

An exact match on a genuine physical make activates immediately. An
active ordinary bitmap is cancelled before the global make, including
when both records go to the same reader. A new make supersedes the
previous candidate with a global CANCEL before activating any replacement.
The first physical release of a chord member confirms it. Focused input
stays suppressed until all its keys are released or a subsequent genuine
make re-evaluates the exact match. Release-only changes never activate a
shorter subset or reveal suppressed keys to the focused context. Focus
transfers do not activate or complete a global chord.

The application should commit a shortcut action only upon genuine
completion. The same provisional handling works for local chords using
ordinary DOWN, UP and CANCEL events.

## Native AES and GEM

Request `MU_KEYBD_EXT` and read `EVNT_MULTI_OUTPUT.keyboard`. Each result
has exactly one primary flag, `AES_KEY_DOWN`, `AES_KEY_UP` or
`AES_KEY_CANCEL`. `AES_KEY_REPEAT` qualifies a generated DOWN.
`AES_KEY_GLOBAL` selects the independent registered-shortcut stream.
Ordinary DOWN and UP expose the physical identity, snapshot-derived
modifiers and the translated GEM key where applicable. Ordinary CANCEL
has no individual key identity. Global events carry the chord bitmap
with zero metadata and have no individual key or GEM character. A global
stream reset after overflow can carry an empty chord if no candidate had
been reported.

Within one ordinary snapshot, AES delivers releases first, then makes,
in ascending physical key identity within each group. Translation uses
the new snapshot's modifiers. On dual-layout keyboards, pressing Left Shift
or Alt while the other is already visible completes the layout shortcut.
Releasing another modifier or restoring both keys together leaves the selected
layout in effect. Repeats translate using the current
modifiers and the console's Kbrate configuration, in 50 Hz units, while
the most recent repeatable key is held. A focus reset or overflow stops
repeat. Initial and recovery state is observable through
`mt_evnt_key_state` without consuming queued AES results. Recovery can
restore held keys to this cache without arming repeat or producing an
UP for a key whose DOWN was cancelled. A state query can return
`EAGAIN` if queued AES events must be consumed to make room.

Use `mt_evnt_key_global` to register a shortcut on the reader used by
AES. Each wait delivers at most one keyboard result, alongside any
other ready classes. If both keyboard masks are requested, the extended
stream takes precedence. Legacy waits consume the same stream and filter
it to traditional cooked keys and repeats. The classic AES trap layout
and the `AES_LEGACY_API` source compatibility switch are unchanged.
LibAES includes the keyboard descriptor in the GUI poll, with its repeat
deadline and the caller's original timer. If CUIS readiness disappears before
commit, the wait re-arms using those same deadlines. CUIS input-state queries and
pointer events continue to report physical modifiers. When a pointer
event and keyboard event arrive together, the shared GEM modifier output
uses the pointer snapshot. The extended keyboard result carries its own
focus-scoped modifiers.

Games and SDL ports can use `MU_KEYBD_EXT` for ordered events or
`mt_evnt_key_state` for polling multiple simultaneous keys. Direct device
consumers supply their own layout, repeat and chord policy. ParaMAC maps
physical identities into its guest KeyMap and uses state-only recovery.
ParaTOS uses the classic libaes adapters. Its pTOS host interface
delegates console BIOS I/O and does not expose a guest IKBD keyboard
vector. OrthoTOS retains the native BIOS facilities and uses the legacy
AES wrappers for GEM input.
