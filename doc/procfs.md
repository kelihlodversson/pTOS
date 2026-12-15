# Process information filesystem

pt/OS exposes a read-only filesystem at `V:/proc` when the `V:` volume
directory is enabled. Its layout follows FreeMiNT's kernel information
filesystem, including numeric PID directories and the `self` alias.

| Path relative to `V:/proc` | Contents |
| --- | --- |
| `version` | The pt/OS version string followed by a newline. |
| `uptime` | Seconds since boot with two fractional digits. |
| `meminfo` | `MemTotal` and `MemFree` for the kernel's managed physical memory, in KiB. |
| `<pid>/status` | `Name`, `Pid` and `Identity`. The name is the loaded-image basename. The identity is a 16-digit hexadecimal process number. |
| `<pid>/threads/<tid>/status` | `Tid`, `Pid` and `State`. Scheduler states include `running`, `runnable`, `blocked`, `suspended` and `unmanaged`. |

`self` resolves to the calling process at path lookup. Within that
process's `threads` directory, `self` resolves to the calling managed
thread. Both aliases can be combined in `self/threads/self/status`.
Access to `threads/self` through another process's PID fails.

The kernel exposes published, live user processes in its current UID 0
credential domain. Thread directories contain executing identities, including
threads parked by the scheduler. Directory iteration uses an identity cursor,
so entries can appear or disappear between reads. An opened directory cannot
switch to a replacement process or thread. Reads from an open regular file
use the text generated at open time, so partial reads and seeks stay coherent
even after the process or thread exits. Open the path again to refresh it.

The `Ssystem` selectors `S_PROCNAME` and `S_PROCIDENT` retain their existing
ABI, including access to retained retired process identities through
`S_PROCIDENT`. LibAES reads the native loaded-image basename from procfs
and falls back to `S_PROCNAME` on systems without it. AES display labels
can be changed independently of the executable basename. `Pinfo` still
provides the runtime-record ABI and the calling TID operation.
