#ifndef AES_FNTS_PRIVATE_H
#define AES_FNTS_PRIVATE_H
#include "libaes_fnts.h"
#include "aesopcodes.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    FNTS_ITEM item;
    uintptr_t next, guest_code;
#if defined(__m68k__)
    short classic_display;
#endif
} FNTS_RECORD;

typedef struct {
    void *context;
    short (*read)(void *, uintptr_t, FNTS_RECORD *);
    short (*display)(void *, uintptr_t, short, short, const short *, int32_t, int32_t, int32_t, const char *);
} FNTS_BRIDGE;

FNT_DIALOG *aes_fnts_window(short handle, AESGLOBAL *);
BOOL aes_fnts_window_busy(FNT_DIALOG *);
void aes_fnts_window_changed(FNT_DIALOG *, BOOL open, BOOL deleted);
void aes_fnts_reset_windows(AESGLOBAL *);
void aes_fnts_reset(AESGLOBAL *);
FNT_DIALOG *aes_fnts_lookup(FNT_DIALOG *, uint32_t, AESGLOBAL *);
uint32_t aes_fnts_token(FNT_DIALOG *);
short aes_fnts_add(FNT_DIALOG *, uintptr_t, AESGLOBAL *, const FNTS_BRIDGE *);
short aes_fnts_dispatch(short, FNT_DIALOG *, const short *, short *, const intptr_t *,
                        intptr_t *, EVNT *, AESGLOBAL *, const FNTS_BRIDGE *);
short aes_fnts_shape(short, short, unsigned char [4]);

#ifdef __cplusplus
}
#endif
#endif
