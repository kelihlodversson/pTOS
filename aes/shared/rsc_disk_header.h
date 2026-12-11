/* Big-endian RSHDR decoding shared by disk loading and classic relocation. */
#ifndef PTOS_RSC_DISK_HEADER_H
#define PTOS_RSC_DISK_HEADER_H

#include "portab.h"
#include "rsdefs.h"

#define D_RSH_VRSN          0
#define D_RSH_OBJECT        2
#define D_RSH_TEDINFO       4
#define D_RSH_ICONBLK       6
#define D_RSH_BITBLK        8
#define D_RSH_FRSTR         10
#define D_RSH_STRING        12
#define D_RSH_IMDATA        14
#define D_RSH_FRIMG         16
#define D_RSH_TRINDEX       18
#define D_RSH_NOBS          20
#define D_RSH_NTREE         22
#define D_RSH_NTED          24
#define D_RSH_NIB           26
#define D_RSH_NBB           28
#define D_RSH_NSTRING       30
#define D_RSH_NIMAGES       32
#define D_RSH_RSSIZE        34

static inline UWORD rsc_header_uword(const UBYTE *bytes, unsigned offset)
{
    return ((UWORD)bytes[offset] << 8) | bytes[offset + 1];
}

static inline WORD rsc_header_word(const UBYTE *bytes, unsigned offset)
{
    UWORD word = rsc_header_uword(bytes, offset);
    return word <= 32767U ? (WORD)word : (WORD)((LONG)word - 65536L);
}

static inline void rsc_disk_header(const UBYTE *bytes, RSHDR *hdr)
{
    hdr->rsh_vrsn = rsc_header_uword(bytes, D_RSH_VRSN);
    hdr->rsh_object = rsc_header_uword(bytes, D_RSH_OBJECT);
    hdr->rsh_tedinfo = rsc_header_uword(bytes, D_RSH_TEDINFO);
    hdr->rsh_iconblk = rsc_header_uword(bytes, D_RSH_ICONBLK);
    hdr->rsh_bitblk = rsc_header_uword(bytes, D_RSH_BITBLK);
    hdr->rsh_frstr = rsc_header_uword(bytes, D_RSH_FRSTR);
    hdr->rsh_string = rsc_header_uword(bytes, D_RSH_STRING);
    hdr->rsh_imdata = rsc_header_uword(bytes, D_RSH_IMDATA);
    hdr->rsh_frimg = rsc_header_uword(bytes, D_RSH_FRIMG);
    hdr->rsh_trindex = rsc_header_uword(bytes, D_RSH_TRINDEX);
    hdr->rsh_nobs = rsc_header_word(bytes, D_RSH_NOBS);
    hdr->rsh_ntree = rsc_header_word(bytes, D_RSH_NTREE);
    hdr->rsh_nted = rsc_header_word(bytes, D_RSH_NTED);
    hdr->rsh_nib = rsc_header_word(bytes, D_RSH_NIB);
    hdr->rsh_nbb = rsc_header_word(bytes, D_RSH_NBB);
    hdr->rsh_nstring = rsc_header_word(bytes, D_RSH_NSTRING);
    hdr->rsh_nimages = rsc_header_word(bytes, D_RSH_NIMAGES);
    hdr->rsh_rssize = rsc_header_uword(bytes, D_RSH_RSSIZE);
}

#endif
