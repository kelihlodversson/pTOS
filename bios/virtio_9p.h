/*
 * virtio_9p.h - virtio-9p (9P2000.L) transport/protocol client for the
 * QEMU virt-arm/virt-m68k boards
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */
#ifndef VIRTIO_9P_H
#define VIRTIO_9P_H

#include "portab.h"

#if CONF_WITH_VIRTIO_9P

#define V9P_QTDIR 0x80 /* qid.type bit identifying directories */

/* A 9P qid: a stable per-file/directory identity the server hands back
 * from root()/Twalk/Tlopen/... - not a GEMDOS concept, opaque to callers
 * outside this driver. */
typedef struct
{
    UBYTE type;
    ULONG version;
    UQUAD path;
} QID9P;

/* Probes for a virtio-9p device on the virtio-mmio transport, negotiates
 * the 9P2000.L dialect via Tversion, and attaches (Tattach) to get the
 * persistent root fid v9p_root_fid() returns. No effect if no matching
 * device is found. Called once from bios/bios.c, after blkdev_init() and
 * before v9p_xfs_init() registers the host drive through XFS.
 */
void virtio_9p_init(void);
void v9p_xfs_init(void);

/* TRUE once virtio_9p_init() has found a device, completed Tversion, and
 * successfully attached (Tattach) - i.e. the fid-level API below is safe
 * to use. */
BOOL virtio_9p_present(void);

/* The fid Tattach established at init; never Tclunk'd, lives for the
 * driver's whole lifetime. The XFS root callback
 * Twalks from this fid (0 components) to get its own, independently
 * releasable fid. */
ULONG v9p_root_fid(void);

/* Clones 'fromfid' via a Twalk of 'nwname' components ('wname', a plain
 * array of NUL-terminated strings - v9p_walk() encodes them onto the
 * wire, the caller keeps ownership), allocating a fresh fid from the
 * internal pool for the result. On success, '*outfid' is the new fid
 * (the caller owns it - release it with v9p_clunk()) and '*outqid' (if
 * non-NULL) is its qid. 'nwname' must be 0..16 (9P2000.L's own per-call
 * component cap, V9P_MAXWELEM) - chain further calls for a longer path.
 * On failure, no fid is allocated. */
LONG v9p_walk(ULONG fromfid, WORD nwname, const char *const *wname,
              ULONG *outfid, QID9P *outqid);

/* Tclunk consumes the caller's fid. A validated Rclunk/Rlerror releases its
 * pool slot; a transport/malformed-reply failure quarantines that fid until
 * connection reset, preventing ambiguous remote identity reuse. Returns the
 * error in either case; no automatic retry or retained PROCESS is involved. */
LONG v9p_clunk(ULONG fid);

/* Opens 'fid' for I/O (Tlopen) with Linux-style open(2) flags. GEMDOS
 * RO_MODE/WO_MODE/RW_MODE use the same values as Linux access modes. */
LONG v9p_lopen(ULONG fid, ULONG flags);
LONG v9p_readlink(ULONG fid, char *out, int capacity);

/* Reads up to 'count' bytes at 'offset' from 'fid' (already Tlopen'd)
 * into 'buf'. Internally caps 'count' to whatever fits in one Tread/Rread
 * round trip given the negotiated msize - the caller loops (adjusting
 * 'offset') for a request larger than that. Returns the number of bytes
 * actually read (0 at EOF), or a negative gemerror.h code. */
LONG v9p_read(ULONG fid, UQUAD offset, ULONG count, UBYTE *buf);

/* Fields of Rgetattr used by GEMDOS file and directory calls. */
typedef struct
{
    QID9P qid;
    UQUAD valid;        /* fields the server populated */
    ULONG mode;         /* Linux-style st_mode bits (permissions + type) */
    ULONG uid, gid;
    UQUAD nlink, rdev, size, blksize, blocks;
    UQUAD atime_sec, mtime_sec, ctime_sec; /* seconds since the Unix epoch, UTC */
    UQUAD atime_nsec, mtime_nsec, ctime_nsec;
} P9GETATTR;

/* Bits for the fields published in a directory XATTR. */
#define V9P_ATTR_MODE  0x001
#define V9P_ATTR_NLINK 0x002
#define V9P_ATTR_UID   0x004
#define V9P_ATTR_GID   0x008
#define V9P_ATTR_RDEV  0x010
#define V9P_ATTR_ATIME 0x020
#define V9P_ATTR_MTIME 0x040
#define V9P_ATTR_CTIME 0x080
#define V9P_ATTR_INO   0x100
#define V9P_ATTR_SIZE  0x200
#define V9P_ATTR_BLOCKS 0x400

/* Fetches attributes for 'fid' (Tgetattr, requesting P9_GETATTR_BASIC).
 * Returns E_OK with '*out' filled, or a negative gemerror.h code. */
LONG v9p_getattr(ULONG fid, P9GETATTR *out);

/* Reads exactly one directory entry (Treaddir) from 'dir_fid', starting
 * at the opaque 9P offset '*offset' (0 to start a fresh listing) and
 * advancing '*offset' to the next entry's own offset on success - the
 * caller keeps that 64-bit offset across calls. 'name' receives the
 * complete UTF-8 name. An undersized buffer returns ERANGE and every
 * output, including the offset, keeps its old value on error;
 * '*is_dir' (if non-NULL) reports whether the entry's own qid is a
 * directory (qid.type's QTDIR bit) - this is the authoritative source
 * directory entry type. Returns E_OK, ENMFIL once the
 * directory is exhausted at or after '*offset', or a negative gemerror.h
 * code. */
LONG v9p_readdir_one(ULONG dir_fid, UQUAD *offset, char *name, int namelen,
                      QID9P *outqid, BOOL *is_dir);

/* Linux's AT_REMOVEDIR, for v9p_unlinkat()'s 'flags' - confirmed against
 * include/uapi/linux/fcntl.h. */
#define V9P_AT_REMOVEDIR  0x200UL

/* Creates 'name' inside the directory 'fid' names and opens it for I/O in
 * one round trip (Tlcreate). Like Tlopen, 'flags' are Linux-style open(2)
 * flags. Unlike v9p_walk(), this does NOT allocate a new fid: 'fid' stops
 * being usable as a directory fid and becomes the new file's fid instead
 * - callers must pass a throwaway dup (a 0-component v9p_walk()) of the
 * directory fid they still need afterwards, never the directory cookie's
 * own fid. */
LONG v9p_lcreate(ULONG fid, const char *name, ULONG flags, ULONG mode, QID9P *outqid);

/* Writes 'count' bytes from 'buf' at 'offset' to 'fid' (already
 * Tlopen'd/v9p_lcreate()'d). Internally caps 'count' to whatever fits in
 * one Twrite/Rwrite round trip given the negotiated msize - the caller
 * loops (adjusting 'offset') for a request larger than that. Returns the
 * number of bytes actually written, or a negative gemerror.h code. */
LONG v9p_write(ULONG fid, UQUAD offset, ULONG count, const UBYTE *buf);

/* Creates a subdirectory 'name' inside the directory 'dfid' names
 * (Tmkdir) - unlike v9p_lcreate(), 'dfid' remains a valid directory fid
 * afterwards, since Tmkdir never repurposes it. */
LONG v9p_mkdir(ULONG dfid, const char *name, ULONG mode, QID9P *outqid);

/* Removes 'name' from the directory 'dfid' names (Tunlinkat) - pass
 * V9P_AT_REMOVEDIR in 'flags' for an (empty) subdirectory, 0 for a plain
 * file. */
LONG v9p_unlinkat(ULONG dfid, const char *name, ULONG flags);

/* Renames/moves 'oldname' (inside the directory 'olddfid' names) to
 * 'newname' (inside the directory 'newdfid' names) - Trenameat. The two
 * directories may be the same fid for a plain same-directory rename. */
LONG v9p_renameat(ULONG olddfid, const char *oldname, ULONG newdfid, const char *newname);

/* Rstatfs fields used by Dfree and Dpathconf. */
typedef struct
{
    ULONG bsize;
    UQUAD blocks;
    UQUAD bfree;
    ULONG namelen;
} P9STATFS;

/* Fetches filesystem-level free-space info for the filesystem containing
 * 'fid' (Tstatfs). Returns E_OK with '*out' filled, or a negative
 * gemerror.h code. */
LONG v9p_statfs(ULONG fid, P9STATFS *out);

#endif /* CONF_WITH_VIRTIO_9P */

#endif /* VIRTIO_9P_H */
