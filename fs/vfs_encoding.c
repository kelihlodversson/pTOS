/* Filesystem name conversion. GPL-2.0-or-later.
 * Character mapping from FreeMiNT sys/unicode.c, t_atari2uni, at
 * 6f27d043a6940e0cc5d830a74856bb51c2c373f1. */
#include "emutos.h"
#include "vfs_encoding.h"
#include "gemerror.h"

static const UWORD atari_high[128] = {
    0x00c7, 0x00fc, 0x00e9, 0x00e2, 0x00e4, 0x00e0, 0x00e5, 0x00e7,
    0x00ea, 0x00eb, 0x00e8, 0x00ef, 0x00ee, 0x00ec, 0x00c4, 0x00c5,
    0x00c9, 0x00e6, 0x00c6, 0x00f4, 0x00f6, 0x00f2, 0x00fb, 0x00f9,
    0x00ff, 0x00d6, 0x00dc, 0x00a2, 0x00a3, 0x00a5, 0x00df, 0x0192,
    0x00e1, 0x00ed, 0x00f3, 0x00fa, 0x00f1, 0x00d1, 0x00aa, 0x00ba,
    0x00bf, 0x2310, 0x00ac, 0x00bd, 0x00bc, 0x00a1, 0x00ab, 0x00bb,
    0x00e3, 0x00f5, 0x00d8, 0x00f8, 0x0153, 0x0152, 0x00c0, 0x00c3,
    0x00d5, 0x00a8, 0x00b4, 0x2020, 0x00b6, 0x00a9, 0x00ae, 0x2122,
    0x0133, 0x0132, 0x05d0, 0x05d1, 0x05d2, 0x05d3, 0x05d4, 0x05d5,
    0x05d6, 0x05d7, 0x05d8, 0x05d9, 0x05db, 0x05dc, 0x05de, 0x05e0,
    0x05e1, 0x05e2, 0x05e4, 0x05e6, 0x05e7, 0x05e8, 0x05e9, 0x05ea,
    0x05df, 0x05da, 0x05dd, 0x05e3, 0x05e5, 0x00a7, 0x2038, 0x221e,
    0x03b1, 0x03b2, 0x0393, 0x03c0, 0x03a3, 0x03c3, 0x00b5, 0x03c4,
    0x03a6, 0x03b8, 0x2126, 0x03b4, 0x222e, 0x03c6, 0x2208, 0x220f,
    0x2261, 0x00b1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00f7, 0x2248,
    0x00b0, 0x2022, 0x00b7, 0x221a, 0x207f, 0x00b2, 0x00b3, 0x00af,
};

LONG vfs_atari_to_utf8(const char *input,char *output,ULONG capacity)
{
    ULONG used=0;
    while (*input) {
        UBYTE byte=(UBYTE)*input++;
        UWORD scalar=byte<128 ? byte : atari_high[byte-128];
        unsigned count=scalar<128 ? 1 : scalar<2048 ? 2 : 3;

        if (count>=capacity-used) return ERANGE;
        if (count==3) {
            output[used++]=0xe0 | (scalar>>12);
            output[used++]=0x80 | ((scalar>>6)&63);
        } else if (count==2)
            output[used++]=0xc0 | (scalar>>6);
        output[used++]=count==1 ? scalar : 0x80 | (scalar&63);
    }
    if (used>=capacity) return ERANGE;
    output[used]=0;
    return used;
}

/* The caller has already validated the whole string. No replacement byte
 * may silently make two canonical names address the same short entry. */
LONG vfs_utf8_to_atari(const char *input,char *output,ULONG capacity)
{
    ULONG used=0;
    while (*input) {
        UBYTE byte=(UBYTE)*input++;
        if (byte>=128) {
            unsigned scalar, index;
            if (byte>=0xf0) return EFILNF;
            scalar=byte & (byte>=0xe0 ? 15 : 31);
            scalar=(scalar<<6) | ((UBYTE)*input++ & 63);
            if (byte>=0xe0) scalar=(scalar<<6) | ((UBYTE)*input++ & 63);
            for (index=0; index<128 && atari_high[index]!=scalar; index++) {}
            if (index==128) return EFILNF;
            byte=index+128;
        }
        if (used+1>=capacity) return ERANGE;
        output[used++]=byte;
    }
    if (used>=capacity) return ERANGE;
    output[used]=0;
    return used;
}
