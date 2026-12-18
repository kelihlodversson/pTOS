/*
 * virtio_input_keytbl.c - evdev KEY_* to Atari IKBD scancode table
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */
#include "config.h"

#if CONF_WITH_VIRTIO_INPUT

#include "portab.h"
#include "string.h"
#include "ikbd.h"
#include "virtio_input_keytbl.h"

UBYTE virtio_input_keytbl[VIRTIO_INPUT_KEYTBL_SIZE];

/* evdev KEY_* codes 1 (KEY_ESC) through 68 (KEY_F10) number the entire
 * main alphanumeric block -- letters, digits, punctuation, Tab, Enter,
 * Backspace, Space, both Shifts, Ctrl, Alt, Caps Lock, F1-F10 -- using
 * the exact same IBM PC XT Scan Code Set 1 numbering the Atari ST's own
 * IKBD scancodes are built on (confirmed against bios/keyb_us.h's
 * keytbl_us_norm[], which is indexed by Atari scancode: e.g. index 30 is
 * 'a', and evdev's KEY_A is also 30). So this range is a straight
 * identity mapping; only keys outside it need an explicit override. */
#define VIRTIO_INPUT_KEYTBL_IDENTITY_MAX 68

void virtio_input_keytbl_init(void)
{
    WORD i;

    memset(virtio_input_keytbl, 0, sizeof(virtio_input_keytbl));

    for (i = 1; i <= VIRTIO_INPUT_KEYTBL_IDENTITY_MAX; i++)
        virtio_input_keytbl[i] = (UBYTE)i;

    /* Atari keypad scancodes distinguish digits from navigation keys.
     * The multiply key uses 0x66 because 0x37 denotes an IKBD middle-click. */
    virtio_input_keytbl[55] = 0x66;   /* Multiply */
    virtio_input_keytbl[71] = 0x67;   /* 7 */
    virtio_input_keytbl[72] = 0x68;
    virtio_input_keytbl[73] = 0x69;
    virtio_input_keytbl[74] = 0x4a;   /* Minus */
    virtio_input_keytbl[75] = 0x6a;   /* 4 */
    virtio_input_keytbl[76] = 0x6b;
    virtio_input_keytbl[77] = 0x6c;
    virtio_input_keytbl[78] = 0x4e;   /* Plus */
    virtio_input_keytbl[79] = 0x6d;   /* 1 */
    virtio_input_keytbl[80] = 0x6e;
    virtio_input_keytbl[81] = 0x6f;
    virtio_input_keytbl[82] = 0x70;   /* 0 */
    virtio_input_keytbl[83] = 0x71;   /* Decimal */
    virtio_input_keytbl[96] = 0x72;   /* Enter */
    virtio_input_keytbl[98] = 0x65;   /* Divide */

    /* Match the PS/2 and USB mappings for PC function keys. */
    virtio_input_keytbl[87] = IKBD_KEY_HELP;  /* KEY_F11 -> Help */
    virtio_input_keytbl[88] = IKBD_KEY_UNDO;  /* KEY_F12 -> Undo */

    /* Navigation cluster: evdev numbers these from the AT "E0-prefixed"
     * extended set, which doesn't line up with the identity block above.
     * Atari's IKBD has its own fixed scancodes for these keys. */
    virtio_input_keytbl[102] = 0x47;   /* KEY_HOME   -> KEY_HOME    */
    virtio_input_keytbl[103] = 0x48;   /* KEY_UP     -> KEY_UPARROW */
    virtio_input_keytbl[104] = IKBD_KEY_KP_LPAREN;  /* KEY_PAGEUP */
    virtio_input_keytbl[105] = 0x4b;   /* KEY_LEFT   -> KEY_LTARROW */
    virtio_input_keytbl[106] = 0x4d;   /* KEY_RIGHT  -> KEY_RTARROW */
    virtio_input_keytbl[108] = 0x50;   /* KEY_DOWN   -> KEY_DNARROW */
    virtio_input_keytbl[109] = IKBD_KEY_KP_RPAREN;  /* KEY_PAGEDOWN */
    virtio_input_keytbl[110] = 0x52;   /* KEY_INSERT -> KEY_INSERT  */
    virtio_input_keytbl[111] = 0x53;   /* KEY_DELETE -> KEY_DELETE  */

    /* The ST keyboard has one physical Ctrl and one Alt key; map both
     * evdev left/right variants onto them (the identity loop above
     * already covered KEY_LEFTCTRL==29 and KEY_LEFTALT==56). */
    virtio_input_keytbl[97]  = 0x1d;   /* KEY_RIGHTCTRL -> KEY_CTRL */
    virtio_input_keytbl[100] = 0x38;   /* KEY_RIGHTALT  -> KEY_ALT  */

    /* Native-only keys such as Meta and media keys are mapped separately
     * by virtio_input_handle_key(). */
}

#endif /* CONF_WITH_VIRTIO_INPUT */
