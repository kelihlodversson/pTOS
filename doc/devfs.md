# Device filesystem

When the volume directory is enabled, pt/OS mounts its device filesystem at
`V:/dev`. GEMDOS opens these devices with ordinary file descriptors and
reports their types in directory records. The kernel manages the entries.

| Name under `V:/dev` | Type | Device |
| --- | --- | --- |
| `con` | Character | BIOS console |
| `aux` | Character | BIOS auxiliary/serial device |
| `prn` | Character | BIOS printer |
| `null` | Character | Discards writes and returns EOF on reads |
| `disk<N>` | Block | Physical BIOS block unit with number `N` |
| `ptmx` | Character | Unix98 pseudoterminal master allocator |
| `pts/<N>` | Character | Slave endpoint of allocated PTY number `N` |

A bare name of at least two characters followed by `:` resolves to its
lowercase name in devfs. For example, `AUX:` and `PRN:` resolve to `aux`
and `prn`. `CON:` opens the process console when redirected and defaults
to the physical console. `NUL:` resolves to `null`. Single-letter
drive paths retain their existing meaning. Each block node exposes the
contents of one physical unit, including its partition table. Byte access
uses the device's sector size and the GEMDOS byte-offset range. Raw readers
coordinate with filesystem writeback and raw writes require an unmounted
unit. A readable floppy without a usable geometry exposes its boot sector
for inspection and repair.

## Pseudoterminals

1. Open `V:/dev/ptmx` read/write to create a master/slave pair.
2. Use `Fcntl(master, &number, PTOS_TIOCGPTN)` to read the slave number
   into a 32-bit integer.
3. Pass a pointer to a 32-bit zero to `PTOS_TIOCSPTLCK` to unlock the
   slave, then open `V:/dev/pts/<number>`. `PTOS_TIOCGPTLCK` queries
   the current lock. Slave ownership follows the kernel's current UID/GID
   domain.
4. Write terminal input to the master and read terminal output from it.
   A program can use the slave as its standard input and output via
   GEMDOS descriptor redirection.

The definitions in `include/pty_abi.h` specify the pt/OS Fcntl commands
and fixed-width payloads. The slave starts in canonical mode with echo,
erase and line-kill processing, and CR/NL conversion. The termios commands
support canonical and raw input, noncanonical `VMIN`/`VTIME`, and output
CR/LF conversion. The window-size commands share one value across the pair.
`PTOS_TCGETS` can identify a PTY by descriptor. Its stream rejects seeks.
`PTOS_TIOCGPTINFO` returns the number and endpoint flags of a live PTY.
On the master, `PTOS_PTY_SLAVE_OPENED` records that the slave has been opened
at least once, including while the master still has output to drain.
`PTOS_TCSBRK` drains pending writes. The virtual link has no serial break
signal. A master-side termios change can complete while the master still
has unread terminal output.
For `PTOS_TCFLSH` on the master, an input flush clears unread terminal
output. Bytes already accepted by the slave are available to the slave
after a master-side flush.
`F_SETFL` with `O_NDELAY`, the status queries and `Fpoll_time64` work
on both endpoints. On BIOS console nodes, nonblocking input reads queued
characters without invoking the blocking line editor.
Process-group job control and terminal-generated signals
depend on a kernel session and process-group model.

The master sees hangup when the last slave descriptor closes. The slave can
reopen while the master is live and the node is unlocked. Closing the final
master descriptor removes the slave node and hangs up existing slave
descriptors. Open descriptors retain their original pair if a subsequent
allocation reuses the number.

### BIOS console redirection

`Fforce(-1, slave)` assigns the process console used by `Bconin(2)`,
`Bconstat(2)`, `Bconout(2, byte)` and `Bcostat(2)`. Classic GEMDOS and the
32-bit descriptor ABI both accept this destination. The console owns a
reference to the open file and is inherited across fork and exec under the
normal descriptor flags. Standard descriptors 0 through 2 have independent
bindings. A launcher using `PEXECVE_CTTY` gives the child the slave as both
its BIOS console and standard streams.

Save the current console with `Fdup(-1)` and restore it with
`Fforce(-1, saved)`. `Fclose(-1)` releases a redirect and restores the
physical console. Opening `CON:` while redirected duplicates the console's
open file description. The new descriptor honors `FO_NOINHERIT` and
`FO_CLOFORK` independently of the sharing flags. The device path
`V:/dev/con` opens the physical console.

BIOS output to a PTY writes one byte without newline conversion and returns
a byte count or a GEMDOS error. The PTY's termios settings govern incoming
bytes. Set raw mode on the master for programs that do their own echo and
line editing. BIOS input returns one byte, with Atari scan codes for
Backspace, Tab and Delete, and returns `0x0000ff1a` at EOF. BIOS readiness
returns `-1` when ready and zero otherwise. BIOS reads on a blocking
handle wait for a byte, EOF or an interruption regardless of the stream
read timer. The foreground process group and hangup use the same PTY
state as ordinary I/O.

`Ssystem(S_CONSOLE_DIM, ...)` reports the bound PTY's configured rows and
columns. A launcher can update them with `PTOS_TIOCSWINSZ` as its terminal
window changes size.

BIOS device 5 continues to address the physical raw screen. FreeMiNT can
redirect device 5 through its controlling terminal with VT52 quoting. The
process console redirect in pt/OS applies to device 2.
