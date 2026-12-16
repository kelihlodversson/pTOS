/* Private selector interface shared by the native and classic bindings. */
#ifndef LIBAES_FSLX_H
#define LIBAES_FSLX_H
#include "libaes.h"
#include "aesopcodes.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { FSLX_WINDOW, FSLX_MODAL, FSLX_CLASSIC };

typedef struct {
    uint32_t routine;
    short (*invoke)(void *, uint32_t, const char *, const char *, const XFSL_XATTR *);
    void *context;
} FSLX_CALLBACK;

/* The callback bridge is borrowed for one dispatch, never retained. */
XFSL_DIALOG *aes_fslx_start(const char *title, short x, short y, short *handle,
    char *path, short pathlen, char *name, short namelen, const char *patterns,
    XFSL_FILTER filter, char *paths, short *sort, short flags, short *button,
    short *nfiles, char **pattern, AESGLOBAL *global, FSLX_CALLBACK *bridge, short modal);
short aes_fslx_event(XFSL_DIALOG *, EVNT *, char *, char *, short *, short *,
                     short *, char **, AESGLOBAL *, FSLX_CALLBACK *);
XFSL_DIALOG *aes_fslx_lookup(XFSL_DIALOG *, uint32_t token, AESGLOBAL *);
uint32_t aes_fslx_token(XFSL_DIALOG *);
short aes_fslx_capacity(XFSL_DIALOG *, short path);
#ifdef __cplusplus
}
#endif
#endif
