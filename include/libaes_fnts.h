/* MagiC font selector bindings for native libaes clients. */
#ifndef LIBAES_FNTS_H
#define LIBAES_FNTS_H
#include "libaes.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _fnt_dialog FNT_DIALOG;
typedef struct _fnts_item FNTS_ITEM;
#if defined(__m68k__) && defined(__FASTCALL__)
typedef void (__attribute__((__cdecl__)) *UTXT_FN)(short, short, short *, int32_t, int32_t, int32_t, char *);
#else
typedef void (*UTXT_FN)(short, short, short *, int32_t, int32_t, int32_t, char *);
#endif
struct _fnts_item {
    FNTS_ITEM *next;
    UTXT_FN display;
    int32_t id;
    short index;
    char mono, outline;
    short npts;
    char *full_name, *family_name, *style_name, *pts;
    int32_t reserved[4];
};

enum { FNTS_BTMP = 1, FNTS_OUTL = 2, FNTS_MONO = 4, FNTS_PROP = 8, FNTS_3D = 1 };
enum {
    FNTS_SNAME = 1, FNTS_SSTYLE = 2, FNTS_SSIZE = 4, FNTS_SRATIO = 8,
    FNTS_CHNAME = 0x100, FNTS_CHSTYLE = 0x200, FNTS_CHSIZE = 0x400, FNTS_CHRATIO = 0x800,
    FNTS_RATIO = 0x1000, FNTS_BSET = 0x2000, FNTS_BMARK = 0x4000
};
enum { FNTS_CANCEL = 1, FNTS_OK, FNTS_SET, FNTS_MARK, FNTS_OPT, FNTS_OPTION = FNTS_OPT };
enum { FNTS_NAME_BYTES = 50 };

FNT_DIALOG *mt_fnts_create(short, short, short, short, const char *, const char *, AESGLOBAL *);
short mt_fnts_delete(FNT_DIALOG *, short, AESGLOBAL *);
short mt_fnts_open(FNT_DIALOG *, short, short, short, int32_t, int32_t, int32_t, AESGLOBAL *);
short mt_fnts_close(FNT_DIALOG *, short *, short *, AESGLOBAL *);
short mt_fnts_get_no_styles(FNT_DIALOG *, int32_t, AESGLOBAL *);
int32_t mt_fnts_get_style(FNT_DIALOG *, int32_t, short, AESGLOBAL *);
short mt_fnts_get_name(FNT_DIALOG *, int32_t, char *, char *, char *, AESGLOBAL *);
short mt_fnts_get_info(FNT_DIALOG *, int32_t, short *, short *, AESGLOBAL *);
short mt_fnts_add(FNT_DIALOG *, FNTS_ITEM *, AESGLOBAL *);
void mt_fnts_remove(FNT_DIALOG *, AESGLOBAL *);
short mt_fnts_update(FNT_DIALOG *, short, int32_t, int32_t, int32_t, AESGLOBAL *);
short mt_fnts_evnt(FNT_DIALOG *, EVNT *, short *, short *, int32_t *, int32_t *, int32_t *, AESGLOBAL *);
short mt_fnts_do(FNT_DIALOG *, short, int32_t, int32_t, int32_t, short *, int32_t *, int32_t *, int32_t *, AESGLOBAL *);

#ifdef __cplusplus
}
#endif
#endif
