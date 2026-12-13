/* Private GEM lifecycle adaptation over opaque native cohort requests. */
#ifndef LIBAES_LIFECYCLE_H
#define LIBAES_LIFECYCLE_H
#include "portab.h"
#include "aesglobal.h"
void aes_lifecycle_reset(BOOL accessory, AESGLOBAL *global);
BOOL aes_lifecycle_listening(AESGLOBAL *global);
LONG aes_lifecycle_messages(AESGLOBAL *global);
BOOL aes_lifecycle_wait_display(AESGLOBAL *global);
void aes_message_copy(void *destination, const void *source, BOOL classic_stream_be);
LONG aes_lifecycle_read(void *buffer, LONG bytes, AESGLOBAL *global, BOOL polling, BOOL payload);
#include "unix_socket_abi.h"
BOOL aes_lifecycle_record_visible(AESGLOBAL *global, const PTOS_SOCKET_RECORD *record, ULONG name);
LONG aes_lifecycle_record_prepare(AESGLOBAL *global, const PTOS_SOCKET_RECORD *record, ULONG name, BOOL polling);
void aes_lifecycle_record_finish(AESGLOBAL *global, const PTOS_SOCKET_RECORD *record, ULONG name);
WORD aes_lifecycle_write(WORD mode, WORD flags, WORD action, const void *command, AESGLOBAL *global);
#endif
