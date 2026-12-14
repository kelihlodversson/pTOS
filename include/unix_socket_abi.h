/* FreeMiNT GEMDOS socket ABI and pTOS local socket extensions. */
#ifndef PTOS_UNIX_SOCKET_ABI_H
#define PTOS_UNIX_SOCKET_ABI_H

#define GEMDOS_FSOCKET      0x160
#define GEMDOS_FSOCKETPAIR  0x161
#define GEMDOS_FACCEPT      0x162
#define GEMDOS_FCONNECT     0x163
#define GEMDOS_FBIND        0x164
#define GEMDOS_FLISTEN      0x165
#define GEMDOS_FRECVMSG     0x166
#define GEMDOS_FSENDMSG     0x167
#define GEMDOS_FRECVFROM    0x168
#define GEMDOS_FSENDTO      0x169
#define GEMDOS_FSETSOCKOPT  0x16a
#define GEMDOS_FGETSOCKOPT  0x16b
#define GEMDOS_FGETPEERNAME 0x16c
#define GEMDOS_FGETSOCKNAME 0x16d
#define GEMDOS_FSHUTDOWN    0x16e

/* Call after normalizing to the original socket opcode. */
static inline unsigned gemdos_socket_arg_count(unsigned fn)
{
    switch (fn) {
    case GEMDOS_FSOCKETPAIR: return 4;
    case GEMDOS_FRECVFROM: case GEMDOS_FSENDTO: return 6;
    case GEMDOS_FSETSOCKOPT: case GEMDOS_FGETSOCKOPT: return 5;
    case GEMDOS_FLISTEN: case GEMDOS_FSHUTDOWN: return 2;
    default: return 3;
    }
}

#define PTOS_AF_UNIX 1
#define PTOS_SOCK_STREAM 1
#define PTOS_SOCK_SEQPACKET 5
#define PTOS_UN_PATH 128
#define PTOS_SOCKET_IOV_MAX 1024
#define PTOS_SOCKET_RIGHTS_MAX 16

#define PTOS_MSG_PEEK          0x0002
#define PTOS_MSG_DONTWAIT      0x0080
#define PTOS_MSG_NOSIGNAL      0x4000
/* Optional sequenced AES mailbox metadata after the result flags. */
#define PTOS_MSG_RECORD        0x02000000L
/* On SOCK_SEQPACKET, a peek can return the full length of the head record. */
#define PTOS_MSG_FULLLEN       0x04000000L
/* On a consuming SOCK_SEQPACKET receive, require room for all bytes and rights. */
#define PTOS_MSG_NODISCARD     0x08000000L
#define PTOS_MSG_CMSG_CLOEXEC  0x40000000L
/* Explicit opt-in because FreeMiNT ignores the legacy rights fields. */
#define PTOS_MSG_RIGHTS        0x10000000L
/* pTOS extension: the optional seventh LONG receives MSG_* output flags. */
#define PTOS_MSG_RESULT        0x20000000L
#define PTOS_MSG_CTRUNC        0x0020
#define PTOS_MSG_TRUNC         0x0010
#define PTOS_MSG_EOR           0x0008

#define PTOS_SOL_SOCKET       0xffff
#define PTOS_SO_TYPE          3
#define PTOS_SO_ERROR         4
#define PTOS_SO_SNDBUF        7
#define PTOS_SO_RCVBUF        8
#define PTOS_SO_ACCEPTCONN   30
#define PTOS_SO_PEERCRED     17
/* pTOS extension. Returns PROCESS_IDENTITY from the connection handshake. */
#define PTOS_SO_PEERIDENTITY 0x5054

/* The user ABIs are ILP32, in the caller's byte order. The x86 kernel
 * itself is LP64, so it uses 32-bit addresses even for pointer fields. */
typedef struct {
    UWORD family;
    char path[PTOS_UN_PATH];
} PTOS_SOCKADDR_UN;

typedef struct {
    ULONG base;
    LONG len;
} PTOS_SOCKET_IOV;

typedef struct {
    ULONG name;
    LONG namelen;
    ULONG iov;
    LONG iovlen;
    ULONG rights;
    LONG rightslen;
} PTOS_SOCKET_MSG;

/* Frecvmsg with PTOS_MSG_RECORD | PTOS_MSG_RESULT. A nonzero input binding
 * requires the exact descriptor incarnation and a nonzero serial requires
 * the exact queue head. The kernel supplies the sender and provenance. */
typedef struct {
    PTOS_SOCKET_MSG message;
    LONG result_flags;
    ULONG serial_low, serial_high;
    UWORD sender, provenance;
    ULONG tag, part;
    ULONG tail_low, tail_high;
    ULONG binding_low, binding_high;
} PTOS_SOCKET_RECORD;

#define PTOS_RECORD_APPLICATION 0U
#define PTOS_RECORD_CHILD_EXIT  1U
#define PTOS_RECORD_BATCH_REQUEST 2U
#define PTOS_RECORD_BATCH_REFUSAL 3U
#define PTOS_RECORD_BATCH_COMPLETE 4U

typedef struct {
    LONG pid, uid, gid;
} PTOS_SOCKET_CREDENTIALS;

#endif
