pt/OS
bringing the past into the present

The pt in pt/OS stands for "present tense".

This archive contains a pt/OS build.  pt/OS is an experimental, portable,
TOS-compatible operating system derived from EmuTOS.

For an explanation of pt/OS's purpose, its relationship to EmuTOS, supported
hardware, and test status, see:

doc/ptos.txt
doc/status.txt
doc/native-targets.txt

pt/OS would not be possible without the substantial work of the EmuTOS
contributors.  pt/OS is independently maintained: bugs in this build are the
responsibility of the pt/OS team, not the EmuTOS development team.

Upstream EmuTOS information is available at:
https://github.com/emutos/emutos

For pt/OS source code, build instructions, and issue tracking, visit:
https://github.com/kelihlodversson/pTOS

MMU fork compatibility: pt/OS Pvfork uses private copy-on-write memory,
deliberately differing from FreeMiNT's shared-memory Pvfork. Public
Pfork/Pvfork (CONF_WITH_FORK) are enabled by default on eligible native MMU
builds with eager allocation or demand paging. These are x32, ARMv7 and the
68040 stack-ABI profile outside classic ROM-window builds. A 68030 running
the falcon-aspace build returns EINVFN. See
 doc/freemint-compatibility.txt
for the precise memory and parent-suspension policy.
