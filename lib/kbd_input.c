/* Userspace snapshot decoding, layout and repeat. SPDX-License-Identifier: GPL-2.0-or-later */
#include "kbd_input.h"
#include "cuisbind.h"
#ifdef LIBAES_CONTEXTS
#include "aes/transport.h"
#define keyboard_service cuis_call6
#else
#define keyboard_service cuis_native_call
#endif
#include "biosdefs.h"
#include "fpipe.h"

static LONG lookup(unsigned key, unsigned table)
{
    return keyboard_service(CUIS_KEYMAP_LOOKUP,key,table,0,0,0,0);
}

static UWORD modifiers(const KBD_STATE *state)
{
    UWORD result = 0;
    if (kbd_down(state,0x2a)) result |= MODE_LSHIFT;
    if (kbd_down(state,0x36)) result |= MODE_RSHIFT;
    if (kbd_down(state,0x1d) || kbd_down(state,KBD_RIGHT_CONTROL)) result |= MODE_CTRL;
    if (kbd_down(state,0x38) || kbd_down(state,KBD_RIGHT_ALT)) result |= MODE_ALT;
    if (kbd_down(state,KBD_LEFT_META) || kbd_down(state,KBD_RIGHT_META)) result |= AES_KEY_META;
    return result;
}

UWORD kbd_input_modifiers(const KBD_INPUT *input)
{
    return modifiers(&input->state[0]) | (input->caps ? MODE_CAPS : 0);
}

static BOOL modifier_key(unsigned key)
{
    return key == 0x2a || key == 0x36 || key == 0x1d || key == 0x38 ||
        key == 0x3a || (key >= KBD_RIGHT_CONTROL && key <= KBD_RIGHT_META);
}

static unsigned legacy_scan(unsigned physical)
{
    switch (physical) {
    case KBD_F11: return 0x62;
    case KBD_F12: return 0x61;
    case KBD_END: return 0x4f;
    case KBD_PAGE_UP: return 0x63;
    case KBD_PAGE_DOWN: return 0x64;
    case KBD_KP_ENTER: return 0x72;
    case KBD_KP_DIVIDE: return 0x65;
    case KBD_KP_MULTIPLY: return 0x66;
    default: return physical < 128 ? physical : 0;
    }
}

static UWORD translate(KBD_INPUT *input, unsigned key, UWORD mode, BOOL press)
{
    unsigned scan = legacy_scan(key);
    unsigned table = mode & (MODE_LSHIFT | MODE_RSHIFT) ? 1 : mode & MODE_CAPS ? 2 : 0;
    LONG ascii, alternate;

    if (!scan || modifier_key(key)) return 0;
    if (scan == 0x01 || scan == 0x0e || scan == 0x0f || scan == 0x61)
        return (scan << 8) | (UBYTE)lookup(scan,0);
    if (scan == 0x1c || scan == 0x72)
        return (scan << 8) | (mode & MODE_CTRL ? 10 : (UBYTE)lookup(scan,0));
    if (mode & MODE_ALT) {
        if (scan >= 0x02 && scan <= 0x0d) return (scan + 0x76) << 8;
        if (scan >= 0x67 && scan <= 0x70) {
            if (press) {
                unsigned digit = (unsigned char)"\7\10\11\4\5\6\1\2\3\0"[scan - 0x67];
                unsigned value = input->alt_number < 0 ? 0 : input->alt_number;
                input->alt_number = (value * 10 + digit) & 255;
            }
            return 0;
        }
    } else if ((mode & (MODE_LSHIFT | MODE_RSHIFT)) && scan >= 0x3b && scan <= 0x44) {
        return (scan + 0x19) << 8;
    }

    ascii = lookup(scan,table + (!(mode & MODE_ALT) && input->switched ? 3 : 0));
    if (mode & MODE_ALT) {
        if (!input->dual) {
            alternate = lookup(scan,table + 3);
            if (alternate >= 0) ascii = alternate;
        }
        if ((ascii >= 'A' && ascii <= 'Z') || (ascii >= 'a' && ascii <= 'z')) ascii = 0;
    }
    if (ascii < 0) ascii = 0;
    if (mode & MODE_CTRL) {
        if (ascii == '-') ascii = 0x1f;
        else if (ascii == '2') ascii = 0;
        else if (ascii == '6') ascii = 0x1e;
        switch (scan) {
        case 0x47: scan = 0x77; break;
        case 0x4b: scan = 0x73; break;
        case 0x4d: scan = 0x74; break;
        default: ascii &= 0x1f; break;
        }
    } else if (input->dead >= 0 && press) {
        ascii = lookup(ascii,7 + input->dead);
        input->dead = -1;
    } else if (ascii >= 1 && ascii <= 7) {
        if (press) input->dead = ascii - 1;
        return 0;
    }
    return (scan << 8) | (UBYTE)ascii;
}

static UWORD repeat_config(void)
{
    LONG config = keyboard_service(CUIS_KEY_REPEAT_CONFIG,0,0,0,0,0,0);
    return config > 0 ? (UWORD)config : 0;
}

static void enqueue(KBD_INPUT *input, UWORD flags, unsigned key, UWORD mode,
                    UWORD logical, const KBD_STATE *chord)
{
    AES_KEY_EVENT *event = &input->events[(input->head + input->count++) % KBD_INPUT_EVENTS];
    *event = (AES_KEY_EVENT){.flags = flags, .physical = key, .modifiers = mode, .logical = logical};
    if (chord) {
        event->chord = *chord;
        event->chord.bytes[0] = 0;
    }
}

static void cancel(KBD_INPUT *input, unsigned stream)
{
    if (stream) {
        enqueue(input,AES_KEY_CANCEL | AES_KEY_GLOBAL,0,modifiers(&input->state[1]),
                0,&input->state[1]);
        input->global_armed = FALSE;
    } else {
        enqueue(input,AES_KEY_CANCEL,0,0,0,NULL);
        input->armed = (KBD_STATE){0};
        input->repeating = 0;
        input->dead = input->alt_number = -1;
    }
    input->state[stream] = (KBD_STATE){0};
}

static void ordinary_change(KBD_INPUT *input, const KBD_STATE *old, UQUAD now)
{
    const KBD_STATE *state = &input->state[0];
    unsigned key;
    UWORD mode, old_mode;

    mode = kbd_input_modifiers(input);
    old_mode = modifiers(old) & MODE_SCA;
    /* Completing Left Shift+Alt takes a new make while the other modifier
     * is already visible. Both modifiers can reappear together when
     * shortcut suppression ends. A release can also reveal the chord. */
    if (input->dual && (mode & MODE_SCA) == (MODE_LSHIFT | MODE_ALT) &&
        (old_mode == MODE_LSHIFT || old_mode == MODE_ALT)) input->switched = !input->switched;
    /* Use the new snapshot's modifiers for all transitions. Deliver releases
     * first, then makes, in physical-key order within each group. */
    for (key = 1; key < KBD_KEY_LIMIT; key++) {
        UWORD logical;
        if (!kbd_down(&input->armed,key) || kbd_down(state,key)) continue;
        kbd_set(&input->armed,key,FALSE);
        if (input->repeating == key) input->repeating = 0;
        logical = translate(input,key,mode,FALSE);
        if ((key == 0x38 || key == KBD_RIGHT_ALT) && !(mode & MODE_ALT) && input->alt_number >= 0) {
            /* The classic Alt-numpad character commits on genuine Alt-up. */
            logical = 0xb800 | input->alt_number;
            input->alt_number = -1;
            input->repeating = 0;
        }
        enqueue(input,AES_KEY_UP,key,mode,logical,NULL);
    }
    for (key = 1; key < KBD_KEY_LIMIT; key++) {
        UWORD logical, delay;
        if (!kbd_down(state,key) || kbd_down(old,key)) continue;
        kbd_set(&input->armed,key,TRUE);
        logical = translate(input,key,mode,TRUE);
        enqueue(input,AES_KEY_DOWN,key,mode,logical,NULL);
        if (modifier_key(key)) continue;
        delay = logical ? repeat_config() >> 8 : 0;
        input->repeating = delay ? key : 0;
        input->repeat_logical = logical;
        input->repeat_mode = mode;
        input->repeat_at = now + delay * 4UL;
    }
}

static void consume(KBD_INPUT *input, const KBD_STATE *record, UQUAD now)
{
    unsigned stream = !!(record->bytes[0] & KBD_GLOBAL);
    KBD_STATE old = input->state[stream];

    if (!kbd_valid_record(record)) return;
    if (input->recovery) {
        if (!(record->bytes[0] & KBD_CANCEL)) input->state[stream] = *record;
        input->recovery--;
        return;
    }
    if (record->bytes[0] & KBD_CANCEL) {
        cancel(input,stream);
        return;
    }

    input->state[stream] = *record;
    if (stream) {
        if (kbd_has_keys(record)) {
            input->global_armed = TRUE;
            enqueue(input,AES_KEY_DOWN | AES_KEY_GLOBAL,0,modifiers(record),0,record);
        } else if (input->global_armed) {
            input->global_armed = FALSE;
            enqueue(input,AES_KEY_UP | AES_KEY_GLOBAL,0,modifiers(&old),0,&old);
        }
    } else if (input->initialized) ordinary_change(input,&old,now);
    else {
        input->dual = lookup(0,6) > 0;
        input->initialized = TRUE;
    }
}

LONG kbd_input_read(KBD_INPUT *input, cuis_gemdos_call call, UQUAD now)
{
    KBD_STATE record;
    unsigned n;

    /* One snapshot can change every physical key. Backpressure leaves the
     * remaining records in the kernel queue, with its overflow contract. */
    for (n = 0; n < 64 && input->count <= KBD_INPUT_EVENTS - KBD_KEY_LIMIT; n++) {
        LONG bytes = (LONG)call(GEMDOS_FREAD32,input->fd,sizeof(record),(uintptr_t)&record,0);
        if (bytes == sizeof(record)) {
            if (!record.bytes[0]) {
                ULONG caps;
                LONG result = (LONG)call(GEMDOS_FCNTL32,input->fd,(uintptr_t)&caps,KBD_GET_CAPS,0);
                if (result < 0) return result;
                input->caps = caps != 0;
            }
            consume(input,&record,now);
        } else if (bytes == EOVERFLOW) {
            input->head = input->count = 0;
            cancel(input,0);
            input->state[1] = input->reported_chord;
            cancel(input,1);
            if (!input->initialized) input->dual = lookup(0,6) > 0;
            input->initialized = TRUE;
            input->recovery = 4;
        } else return bytes == EAGAIN ? E_OK : bytes < 0 ? bytes : EIHNDL;
    }
    return EAGAIN;
}

BOOL kbd_input_next(KBD_INPUT *input, BOOL extended, AES_KEY_EVENT *event)
{
    while (input->count) {
        *event = input->events[input->head];
        input->head = (input->head + 1) % KBD_INPUT_EVENTS;
        input->count--;
        if (extended) {
            if (event->flags & AES_KEY_GLOBAL)
                input->reported_chord = event->flags & AES_KEY_DOWN ? event->chord : (KBD_STATE){0};
            return TRUE;
        }
        if (!(event->flags & AES_KEY_GLOBAL) && event->logical &&
            ((event->flags & AES_KEY_DOWN) ||
             ((event->flags & AES_KEY_UP) && (event->physical == 0x38 ||
                                              event->physical == KBD_RIGHT_ALT))))
            return TRUE;
    }
    return FALSE;
}

void kbd_input_repeat(KBD_INPUT *input, UQUAD now)
{
    UWORD mode, logical, interval;

    if (!input->repeating || now - input->repeat_at >= (1ULL << 63) || input->count) return;
    mode = kbd_input_modifiers(input);
    if (mode != input->repeat_mode) {
        input->repeat_logical = translate(input,input->repeating,mode,FALSE);
        input->repeat_mode = mode;
    }
    logical = input->repeat_logical;
    interval = repeat_config() & 255;
    input->repeat_at = now + interval * 4UL;
    if (!interval) input->repeating = 0;
    else if (logical)
        enqueue(input,AES_KEY_DOWN | AES_KEY_REPEAT,input->repeating,mode,logical,NULL);
}

LONG kbd_input_clock(cuis_gemdos_call call, LONG wait_fd, UQUAD *now)
{
    return (LONG)call(GEMDOS_FCNTL32,wait_fd,(uintptr_t)now,CUIS_FD_CLOCK64,0);
}

QUAD kbd_input_timeout(const KBD_INPUT *input, UQUAD now)
{
    UQUAD delta;
    if (input->count) return 0;
    if (!input->repeating) return -1;
    delta = input->repeat_at - now;
    return delta < (1ULL << 63) ? (QUAD)delta * 5 : 0;
}
