/* Kernel-private CUIS entry points. */
#ifndef CUIS_KERNEL_H
#define CUIS_KERNEL_H
#include "bdosdefs.h"
#include "cuis_region.h"
#include "../include/cuis.h"
LONG cuis_dispatch(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f);
#if !ARCH_X86_64
LONG cuis_user_service(ULONG function, ULONG address);
#endif
LONG cuis_surface_service(ULONG function, UQUAD session, UQUAD argument, UQUAD detail);
LONG cuis_input_interval(UQUAD session, UQUAD interval, UQUAD set, UQUAD c, UQUAD d, UQUAD e);
LONG cuis_notice_service(ULONG function, UQUAD session, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e);
LONG cuis_window_info(UQUAD identifier, UQUAD output);
LONG cuis_window_at(UQUAD x, UQUAD y);
LONG cuis_background(UQUAD session, UQUAD action);
LONG cuis_display_info(UQUAD output);
LONG cuis_windows_reset(UQUAD session, UQUAD head);
#if CONF_WITH_X86_64_MEMTEST
BOOL cuis_button_history_test(void);
#endif
LONG cuis_keyboard_lock(UQUAD handle, UQUAD acquire);
LONG cuis_display_redraw(UQUAD handle, UQUAD x, UQUAD y, UQUAD width, UQUAD height);
LONG cuis_mouse_lock(UQUAD handle, UQUAD acquire, UQUAD block);
LONG cuis_display_lock(UQUAD handle, UQUAD acquire, UQUAD block);
LONG cuis_region_info(UQUAD target, UQUAD index, UQUAD output);
LONG cuis_endpoint_start(UQUAD mode, UQUAD address);
LONG cuis_service(ULONG function, UQUAD handle);
LONG cuis_window_service(ULONG function, UQUAD a, UQUAD b, UQUAD c,
                         UQUAD d, UQUAD e);
LONG cuis_pointer_style(UQUAD handle, UQUAD form, UQUAD hidden);
LONG cuis_pointer_update(UQUAD handle, UQUAD operation, UQUAD form);
LONG cuis_window_pointer_read(UQUAD window, UQUAD output);
#if CONF_WITH_CDIS_SURFACES
LONG cuis_tracking_preview(UQUAD session, UQUAD fd, UQUAD x, UQUAD y);
#endif
void cuis_pointer_sync(void);
int cuis_keyboard_physical(unsigned key, BOOL down);
BOOL cuis_keyboard_down(unsigned key);
BOOL cuis_pointer_packet(WORD dx, WORD dy, ULONG buttons, LONG *x, LONG *y);
void cuis_mouse_packet(SBYTE *packet);
void cuis_mouse_packet_wheel(SBYTE *packet, WORD wheel);
LONG cuis_control_service(UQUAD handle, UQUAD x, UQUAD y, UQUAD buttons, UQUAD changed);
LONG cuis_endpoint_publish(UQUAD session, UQUAD address);
LONG cuis_entry_service(ULONG function, UQUAD session, UQUAD slot, UQUAD reserved, UQUAD address, UQUAD bytes);
LONG cuis_peer_service(ULONG function, UQUAD session, UQUAD peer, UQUAD key, UQUAD address, UQUAD reserved);
LONG cuis_endpoint_barrier(UQUAD session, UQUAD action, UQUAD token);
LONG cuis_shutdown_batch(UQUAD session, UQUAD command, UQUAD a, UQUAD b, UQUAD c, UQUAD d);
#if CONF_WITH_CUIS_OBSERVER_TEST
ULONG cuis_observer_test_leases(void); /* Prototype ownership diagnostics only. */
#endif
LONG cuis_state_service(UQUAD handle, UQUAD x, UQUAD y, UQUAD buttons, UQUAD modifiers, UQUAD options);
void cuis_process_exit(PD *owner);
void cuis_process_started(PD *owner);
LONG cuis_endpoint_fd(UQUAD session, UQUAD action, UQUAD output);
void cuis_thread_exit(ULONG tid);
#if CONF_WITH_EXEC_REPLACE
void cuis_exec_rekey(PD *old, PD *new); /* Pexec(200) commit */
#endif
LONG cuis_child_receipt(UQUAD session, UQUAD action, UQUAD address, UQUAD bytes, UQUAD packet, UQUAD packet_bytes);
#if CONF_WITH_X86_64_MEMTEST
ULONG cuis_session_count(void);
BOOL cuis_update_active(void);
BOOL cuis_mouse_active(void);
BOOL cuis_focus_active(void);
BOOL cuis_pointer_attached(void);
ULONG cuis_window_count(void);
ULONG cuis_visible_window_count(void);
#endif
#endif
