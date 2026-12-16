/* Unix98 PTY endpoints for devfs. GPL-2.0-or-later. */
#ifndef PTOS_PTY_XFS_H
#define PTOS_PTY_XFS_H

#include "xfs.h"

typedef struct pty_pair PTY_PAIR;

PTY_PAIR *pty_lookup(unsigned number);
PTY_PAIR *pty_next(unsigned start);
unsigned pty_number(const PTY_PAIR *pair);
BOOL pty_live(const PTY_PAIR *pair);
LONG pty_hold(PTY_PAIR *pair);
void pty_release(PTY_PAIR *pair);

extern const DEVDRV pty_master_device, pty_slave_device;
long _cdecl pty_user_transfer(FILEPTR *, BOOL write, ULONG address, LONG len);
long pty_ready(const FILEPTR *, UWORD events);
LONG pty_bios_output(FILEPTR *, UBYTE byte, BOOL status);
LONG pty_bios_input_status(const FILEPTR *);
LONG pty_bios_read(FILEPTR *, UBYTE *);
struct ptos_winsize;
BOOL pty_console_winsize(struct ptos_winsize *);
long _cdecl pty_ioctl_spec(const FILEPTR *, UWORD command, XFS_IOCTL_SPEC *);
long _cdecl pty_ioctl(FILEPTR *, UWORD command, void *buffer, ULONG size);
#if CONF_WITH_SIGNALS
struct kproc;
LONG pty_launch_session(struct kproc *process);
void pty_session_hangup(UQUAD session);
#endif

#endif
