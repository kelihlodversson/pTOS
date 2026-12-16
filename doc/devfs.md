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
lowercase name in devfs. For example, `CON:`, `AUX:`, and `PRN:` resolve
to `con`, `aux`, and `prn`. `NUL:` resolves to `null`. Single-letter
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
