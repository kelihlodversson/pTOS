/* Native 32-bit GEMDOS descriptor ABI. Shared with userspace. */
#ifndef NATIVE_FD_ABI_H
#define NATIVE_FD_ABI_H

#define GEMDOS_FOPEN32  0x1a0
#define GEMDOS_FCLOSE32 0x1a1
#define GEMDOS_FREAD32  0x1a2
#define GEMDOS_FPIPE32  0x1a3
#define GEMDOS_FCREATE32 0x1a4
#define GEMDOS_FWRITE32  0x1a5
#define GEMDOS_FSEEK32   0x1a6
#define GEMDOS_FDUP32    0x1a7
#define GEMDOS_FFORCE32  0x1a8
#define GEMDOS_FCNTL32   0x1a9
#define GEMDOS_FDATIME32 0x1aa
#define GEMDOS_FSYNC32   0x1ab
#define GEMDOS_FFSTAT64_32 0x1ac
#define GEMDOS_FSOCKET32      0x1b0
#define GEMDOS_FSOCKETPAIR32  0x1b1
#define GEMDOS_FACCEPT32      0x1b2
#define GEMDOS_FCONNECT32     0x1b3
#define GEMDOS_FBIND32        0x1b4
#define GEMDOS_FLISTEN32      0x1b5
#define GEMDOS_FRECVMSG32     0x1b6
#define GEMDOS_FSENDMSG32     0x1b7
#define GEMDOS_FRECVFROM32    0x1b8
#define GEMDOS_FSENDTO32      0x1b9
#define GEMDOS_FSETSOCKOPT32  0x1ba
#define GEMDOS_FGETSOCKOPT32  0x1bb
#define GEMDOS_FGETPEERNAME32 0x1bc
#define GEMDOS_FGETSOCKNAME32 0x1bd
#define GEMDOS_FSHUTDOWN32    0x1be

/* Original opcode, packed m68k argument widths and total WORD count. */
#define GEMDOS_NATIVE_FILE_OPS(X) \
    X(GEMDOS_FOPEN32,   0x03d, "lw",  4) \
    X(GEMDOS_FCLOSE32,  0x03e, "l",   3) \
    X(GEMDOS_FREAD32,   0x03f, "lll", 7) \
    X(GEMDOS_FCREATE32, 0x03c, "lw",  4) \
    X(GEMDOS_FWRITE32,  0x040, "lll", 7) \
    X(GEMDOS_FSEEK32,   0x042, "llw", 6) \
    X(GEMDOS_FDUP32,    0x045, "l",   3) \
    X(GEMDOS_FFORCE32,  0x046, "ll",  5) \
    X(GEMDOS_FCNTL32,   0x104, "llw", 6) \
    X(GEMDOS_FDATIME32, 0x057, "llw", 6) \
    X(GEMDOS_FSYNC32,   0x103, "l",   3)

#endif
