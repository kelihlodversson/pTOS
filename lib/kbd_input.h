/* Userspace keyboard state and Atari compatibility for GEM. */
#ifndef PTOS_KBD_INPUT_H
#define PTOS_KBD_INPUT_H

#include "portab.h"
#include "aes_key_event.h"
#include "cuis_wait.h"
#include "fpipe.h"

#define KBD_INPUT_EVENTS (2 * KBD_KEY_LIMIT)

typedef struct {
    LONG fd;
    KBD_STATE state[2], armed, reported_chord;
    unsigned recovery, head, count, repeating;
    BOOL initialized, global_armed, caps, switched, dual;
    int dead, alt_number;
    UWORD repeat_logical, repeat_mode;
    UQUAD repeat_at;
    AES_KEY_EVENT events[KBD_INPUT_EVENTS];
} KBD_INPUT;

static inline LONG kbd_input_open(KBD_INPUT *input, cuis_gemdos_call call, LONG session)
{
    ULONG handle = session;
    LONG fd, result;

    fd = (LONG)call(GEMDOS_FOPEN32,(uintptr_t)KBD_PATH,GEMDOS_O_NDELAY,0,0);
    if (fd < 0) return fd;
    result = (LONG)call(GEMDOS_FCNTL32,fd,(uintptr_t)&handle,KBD_BIND_SESSION,0);
    if (result < 0) {
        (void)call(GEMDOS_FCLOSE32,fd,0,0,0);
        return result;
    }
    __builtin_memset(input,0,sizeof(*input));
    input->fd = fd;
    input->dead = input->alt_number = -1;
    return E_OK;
}
LONG kbd_input_read(KBD_INPUT *input, cuis_gemdos_call call, UQUAD now);
BOOL kbd_input_next(KBD_INPUT *input, BOOL extended, AES_KEY_EVENT *event);
void kbd_input_repeat(KBD_INPUT *input, UQUAD now);
UWORD kbd_input_modifiers(const KBD_INPUT *input);
LONG kbd_input_clock(cuis_gemdos_call call, LONG wait_fd, UQUAD *now);
QUAD kbd_input_timeout(const KBD_INPUT *input, UQUAD now);

#endif
