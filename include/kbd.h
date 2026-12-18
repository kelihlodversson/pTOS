/* Native /dev/kbd ABI. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_KBD_H
#define PTOS_KBD_H

#include <stdint.h>

#define KBD_PATH "V:/dev/kbd"
#define KBD_GLOBAL 0x01
#define KBD_CANCEL 0x02
#define KBD_KNOWN_FLAGS (KBD_GLOBAL | KBD_CANCEL)
#define KBD_REGISTER_GLOBAL 0x4b01
#define KBD_UNREGISTER_GLOBAL 0x4b02
#define KBD_BIND_SESSION 0x4b03 /* uint32_t CUIS session, before any stream I/O */
#define KBD_GLOBAL_POLICY 0x4b04 /* privileged, uint32_t mask */
#define KBD_GET_CAPS 0x4b05 /* uint32_t lock state of the last ordinary snapshot read */
#define KBD_ALLOW_CTRL 0x01
#define KBD_ALLOW_META 0x02

typedef struct {
    uint8_t bytes[32];
} KBD_STATE;

/* Key identities 1..127 use Atari make scancodes. Each identity k maps to
 * record bit 8+k. Zero and unassigned identities are reserved. */
enum {
    KBD_RIGHT_CONTROL = 128,
    KBD_RIGHT_ALT,
    KBD_LEFT_META,
    KBD_RIGHT_META,
    KBD_F11,
    KBD_F12,
    KBD_END,
    KBD_PAGE_UP,
    KBD_PAGE_DOWN,
    KBD_KP_DIVIDE,
    KBD_KP_ENTER,
    KBD_KP_MULTIPLY,
    KBD_NUM_LOCK,
    KBD_SCROLL_LOCK,
    KBD_MENU,
    KBD_MUTE,
    KBD_VOLUME_DOWN,
    KBD_VOLUME_UP,
    KBD_PLAY_PAUSE,
    KBD_STOP,
    KBD_PREVIOUS,
    KBD_NEXT,
    KBD_INTERNATIONAL_1,
    KBD_INTERNATIONAL_2,
    KBD_INTERNATIONAL_3,
    KBD_LAST_ASSIGNED = KBD_INTERNATIONAL_3,
    KBD_KEY_LIMIT = 248
};

static inline int kbd_down(const KBD_STATE *state, unsigned key)
{
    return key && key < KBD_KEY_LIMIT &&
        (state->bytes[1 + key / 8] & (1u << (key % 8)));
}

static inline void kbd_set(KBD_STATE *state, unsigned key, int down)
{
    if (key && key < KBD_KEY_LIMIT) {
        uint8_t *byte = &state->bytes[1 + key / 8];
        unsigned mask = 1u << (key % 8);

        if (down) *byte |= mask;
        else *byte &= ~mask;
    }
}

static inline int kbd_has_keys(const KBD_STATE *state)
{
    unsigned i;
    for (i = 1; i < sizeof(state->bytes); i++)
        if (state->bytes[i]) return 1;
    return 0;
}

static inline int kbd_valid_record(const KBD_STATE *state)
{
    return !(state->bytes[0] & ~KBD_KNOWN_FLAGS) &&
        (!(state->bytes[0] & KBD_CANCEL) || !kbd_has_keys(state));
}

#endif
