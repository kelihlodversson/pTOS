/* Filesystem name conversion. GPL-2.0-or-later.
 * Character mapping from FreeMiNT sys/unicode.c, t_atari2uni, at
 * 6f27d043a6940e0cc5d830a74856bb51c2c373f1. */
#include "emutos.h"
#include "vfs_encoding.h"
#include "gemerror.h"

#include "../lib/pt-libc/include/mint/atari_charset.h"

LONG vfs_atari_to_utf8(const char *input,char *output,ULONG capacity)
{
    ULONG used=0;
    while (*input) {
        UBYTE byte=(UBYTE)*input++;
        UWORD scalar=byte<128 ? byte : ptos_atari_high[byte-128];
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
            for (index=0; index<128 && ptos_atari_high[index]!=scalar; index++) {}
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
