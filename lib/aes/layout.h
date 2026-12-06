/* Private workstation metrics shared by caller-local GEM form adapters. */
#ifndef LIBAES_LAYOUT_H
#define LIBAES_LAYOUT_H
#include "portab.h"
#include "aesglobal.h"
#include "libvdi_display.h"
typedef struct {
    WORD width, height, wchar, hchar, hbox;
} LAYOUT_METRICS;
BOOL aes_cell_metrics(const VDI_DISPLAY_METRICS *display, LAYOUT_METRICS *metrics, WORD *wbox);
BOOL aes_layout_metrics(LAYOUT_METRICS *metrics, AESGLOBAL *global);
BOOL aes_frame_metrics(WORD *wbox, WORD *hbox, WORD *width, WORD *height, AESGLOBAL *global);
#endif
