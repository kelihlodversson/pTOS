/* FreeMiNT GEMDOS anonymous pipe ABI. GPL version 2 or later. */
#ifndef PTOS_FPIPE_H
#define PTOS_FPIPE_H

#define GEMDOS_FPIPE     0x100
#define GEMDOS_F_SETFL   4
#define GEMDOS_FIONREAD  0x4601
#define GEMDOS_FIONWRITE 0x4602
#define GEMDOS_FIOEXCEPT 0x4605
#define GEMDOS_O_NDELAY  0x0100

#if defined(CONF_WITH_FPIPE) && CONF_WITH_FPIPE
LONG xfpipe(UQUAD address, BOOL wide);
#endif

#endif
