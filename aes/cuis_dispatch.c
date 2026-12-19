/* Shared CUIS syscall dispatch. SPDX-License-Identifier: GPL-2.0-or-later */
#include "emutos.h"
#include "cuis.h"
#include "fpoll_kernel.h"
#include "gemerror.h"
#include "../bdos/kproc.h"
#include "../bdos/cdis_service.h"
#include "../bios/ikbd.h"

LONG cuis_dispatch(ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f)
{
    LONG result = (fn == CUIS_SURFACE_STATUS ||
         fn == CUIS_SURFACE_BEGIN || fn == CUIS_SURFACE_END) ?
            cuis_surface_service(fn, a, b, c) :
        fn == CUIS_INPUT_INTERVAL ?
            cuis_input_interval(a, b, c, d, e, f) :
        (fn == CUIS_NOTICE_PEEK || fn == CUIS_NOTICE_PUBLISH) ?
            cuis_notice_service(fn, a, b, c, d, e, f) :
        fn == CUIS_WINDOW_INFO ? cuis_window_info(a, b) :
        fn == CUIS_WINDOW_AT ? cuis_window_at(a, b) :
        fn == CUIS_BACKGROUND ? cuis_background(a, b) :
        fn == CUIS_DISPLAY_INFO ? cuis_display_info(a) :
        fn == CUIS_KEYMAP_LOOKUP ? keyboard_map_lookup(a,b) :
        fn == CUIS_KEY_REPEAT_CONFIG ? keyboard_repeat_config() :
        fn == CUIS_ENDPOINT_FD ? cuis_endpoint_fd(a, b, c) :
        fn == CUIS_ENDPOINT_BARRIER ?
            cuis_endpoint_barrier(a,b,c) :
        fn == CUIS_SHUTDOWN_BATCH ?
            cuis_shutdown_batch(a,b,c,d,e,f) :
        (fn == CUIS_PEER_QUERY || fn == CUIS_PEER_RAISE) ?
            cuis_peer_service(fn,a,b,c,d,e) :
        (fn == CUIS_ENTRY_PUBLISH || fn == CUIS_ENTRY_INFO) ?
            cuis_entry_service(fn,a,b,c,d,e) :
        fn == CUIS_WINDOWS_RESET ? cuis_windows_reset(a,b) :
        fn == CUIS_CHILD_RECEIPT ?
            cuis_child_receipt(a,b,c,d,e,f) :
        fn == CUIS_KEYBOARD_LOCK ? cuis_keyboard_lock(a, b) :
        fn == CUIS_DISPLAY_REDRAW ? cuis_display_redraw(a, b, c, d, e) :
        fn == CUIS_MOUSE_LOCK ? cuis_mouse_lock(a, b, c) :
        fn == CUIS_DISPLAY_LOCK ? cuis_display_lock(a, b, c) :
        fn == CUIS_REGION_INFO ? cuis_region_info(a, b, c) :
        fn == CUIS_INPUT_STATE ? cuis_state_service(a, b, c, d, e, f) :
        fn == CUIS_ENDPOINT_PUBLISH ? cuis_endpoint_publish(a, b) :
        fn == CUIS_POINTER_STYLE ? cuis_pointer_style(a, b, c) :
        fn == CUIS_POINTER_UPDATE ? cuis_pointer_update(a, b, c) :
        fn == CUIS_WINDOW_POINTER_READ ? cuis_window_pointer_read(a, b) :
#if CONF_WITH_CDIS_SURFACES
        fn == CUIS_TRACKING_PREVIEW ? cuis_tracking_preview(a, b, c, d) :
#endif
        fn == CUIS_CONTROL_READ ? cuis_control_service(a,
            b, c, d, e) :
        fn == CUIS_SESSION_START ? cuis_endpoint_start(a, b) :
        fn <= CUIS_SESSION_END ? cuis_service(fn, a) :
        cuis_window_service(fn, a, b, c,
                            d, e);
#if CONF_WITH_CDIS_SURFACES
    cdis_reap_images();
#endif
    fpoll_notify();
    return result;
}

#if !ARCH_X86_64
LONG cuis_user_service(ULONG function, ULONG address)
{
    UQUAD arguments[6];
    if (!kproc_copy_from_user(arguments,address,sizeof(arguments))) return EIMBA;
    return cuis_dispatch(function,arguments[0],arguments[1],arguments[2],
                         arguments[3],arguments[4],arguments[5]);
}
#endif
