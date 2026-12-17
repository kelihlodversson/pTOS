/* Private registration access for standard GEM adapters. */
#ifndef LIBAES_APPLICATION_H
#define LIBAES_APPLICATION_H
#include "portab.h"
#include "aesglobal.h"
#include "aes_prg.h"
#include "pexecve.h"
enum {
    AES_FIND_SELF = 0,
    AES_FIND_ID_TO_PID = 0xfffe,
    AES_FIND_PID_TO_ID = 0xffff
};
static inline uintptr_t aes_appl_find_selector(const char *name)
{
    return (uintptr_t)name >> 16;
}
LONG aes_window_messages(LONG session, AESGLOBAL *global);
struct AES_MESSAGE_INFO;
LONG aes_message_socket(LONG session);
LONG aes_message_receiver(LONG session);
LONG aes_message_peek(struct AES_MESSAGE_INFO *message, AESGLOBAL *global);
LONG aes_message_discard(AESGLOBAL *global);
short aes_exchange_open(AESGLOBAL *exchange);
QUAD aes_exchange_clock(AESGLOBAL *exchange);
LONG aes_post_words(LONG session, LONG endpoint, const WORD message[8], BOOL block);
LONG aes_window_messages_poll(LONG session, AESGLOBAL *global);
BOOL aes_resources_reset(AESGLOBAL *global);
void aes_fslx_reset(AESGLOBAL *global);
void aes_windows_reset(AESGLOBAL *global);
void aes_request_window_redraw(short id, AESGLOBAL *global);
#if CONF_WITH_AES_OPAQUE_MOVES
void aes_note_window_redraw(const WORD message[8], AESGLOBAL *global);
#endif
BOOL aes_begin_message_redraw(const WORD message[8], AESGLOBAL *global);
void aes_resume_message_redraw(AESGLOBAL *global);
BOOL aes_message_redraw_pending(AESGLOBAL *global);
BOOL aes_retry_message_redraw(WORD message[8], AESGLOBAL *global, BOOL bind);
LONG aes_read_event_message(WORD message[8], AESGLOBAL *global, BOOL polling);
BOOL aes_end_legacy_redraw(AESGLOBAL *global);
LONG aes_windows_reset_policy(AESGLOBAL *global, BOOL polling, LONG token, UQUAD head);
BOOL aes_windows_pending(AESGLOBAL *global);
BOOL aes_controls_listening(AESGLOBAL *global);
BOOL aes_controls_repeating(AESGLOBAL *global);
BOOL aes_frames_registered(AESGLOBAL *global);
BOOL aes_frames_listening(AESGLOBAL *global);
BOOL aes_frames_suspended(AESGLOBAL *global);
BOOL aes_frames_wait_display(AESGLOBAL *global);
BOOL aes_frames_suspend(AESGLOBAL *global);
void aes_frames_resume(AESGLOBAL *global);
BOOL aes_frames_dialog(BOOL begin, AESGLOBAL *global);
LONG aes_application_session(AESGLOBAL *global);
short aes_appl_init(AESGLOBAL *global, const AES_PRG_LAUNCH *prg);
LONG aes_child_messages(LONG session);
LONG aes_child_launch(LONG session, PEXECVE_LAUNCH *request, BOOL console, BOOL observed);
LONG aes_child_defer(PEXECVE_LAUNCH *request);
#endif
