/*
 * ps2.c - x86-64 legacy PS/2 keyboard/mouse controller (i8042)
 *
 * Copyright (C) 2025-2026 The pTOS development team.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "config.h"
#ifndef MACHINE_PC_X86_64
#error This file must only be compiled for the pc-x86_64 machine
#endif

#include "portab.h"
#include "io.h"
#include "ps2.h"
#include "ikbd.h"
#include "kbd.h"
#include "bios.h"  /* kbdvecs -- ikbd.h's call_mousevec() macro reads it */
#if CONF_WITH_CUIS
#include "../../../aes/cuis.h"
#endif

#define PS2_DATA    0x60
#define PS2_STATUS  0x64  /* read */
#define PS2_COMMAND 0x64  /* write */

#define PS2_STATUS_OUTPUT_FULL 0x01  /* a byte is waiting at PS2_DATA */
#define PS2_STATUS_INPUT_FULL  0x02  /* the controller hasn't consumed
                                       * the last byte written yet */
#define PS2_STATUS_AUX_DATA    0x20  /* output byte came from the mouse port */

#define PS2_CMD_READ_CONFIG     0x20
#define PS2_CMD_WRITE_CONFIG    0x60
#define PS2_CMD_DISABLE_PORT2   0xA7
#define PS2_CMD_ENABLE_PORT2    0xA8
#define PS2_CMD_DISABLE_PORT1   0xAD
#define PS2_CMD_ENABLE_PORT1    0xAE
#define PS2_CMD_WRITE_PORT2     0xD4  /* next PS2_DATA write goes to the
                                       * aux (mouse) port instead of the
                                       * keyboard port */

/* Configuration byte bits (Intel/IBM PS/2 Hardware Interface Technical
 * Reference, i8042 controller command byte): */
#define PS2_CFG_PORT1_IRQ_ENABLE  0x01
#define PS2_CFG_PORT2_IRQ_ENABLE  0x02
#define PS2_CFG_PORT1_TRANSLATE   0x40

#define MOUSE_CMD_ENABLE_REPORTING 0xF4
#define MOUSE_CMD_SET_DEFAULTS 0xF6
#define MOUSE_CMD_SAMPLE_RATE 0xF3
#define MOUSE_CMD_IDENTIFY 0xF2
#define MOUSE_ACK 0xFA
#define MOUSE_ID_WHEEL 3

static BOOL mouse_has_wheel;

/*
 * Bounded retry counts, not a real elapsed-time timeout: hz_200 isn't
 * ticking yet when this runs (the PIT that drives it is programmed and
 * unmasked only after this returns, see irq.c's own machine_irq_init()),
 * and this is boot-time, one-shot setup, not a latency-sensitive path --
 * a plain iteration bound is the same defensive convention other early,
 * pre-tick x86-64 boot code already uses (e.g. gop.c's own firmware-
 * distrust posture) against a port that never responds (no PS/2
 * controller at all, or a stuck line) hanging boot forever instead of
 * just leaving that one feature unavailable.
 */
#define PS2_POLL_LIMIT 100000

static BOOL wait_input_clear(void)
{
    int i;

    for (i = 0; i < PS2_POLL_LIMIT; i++) {
        if (!(port_inb(PS2_STATUS) & PS2_STATUS_INPUT_FULL))
            return TRUE;
    }
    return FALSE;
}

static BOOL wait_output_full(void)
{
    int i;

    for (i = 0; i < PS2_POLL_LIMIT; i++) {
        if (port_inb(PS2_STATUS) & PS2_STATUS_OUTPUT_FULL)
            return TRUE;
    }
    return FALSE;
}

static void ps2_write_command(UBYTE cmd)
{
    if (wait_input_clear())
        port_outb(PS2_COMMAND, cmd);
}

static void ps2_write_data(UBYTE data)
{
    if (wait_input_clear())
        port_outb(PS2_DATA, data);
}

static UBYTE ps2_read_data(void)
{
    if (!wait_output_full())
        return 0;
    return port_inb(PS2_DATA);
}

static void ps2_write_aux(UBYTE data)
{
    ps2_write_command(PS2_CMD_WRITE_PORT2);
    ps2_write_data(data);
}

static BOOL mouse_command(UBYTE data)
{
    ps2_write_aux(data);
    return wait_output_full() && (port_inb(PS2_STATUS) & PS2_STATUS_AUX_DATA) &&
           port_inb(PS2_DATA) == MOUSE_ACK;
}

static BOOL mouse_rate(UBYTE rate)
{
    return mouse_command(MOUSE_CMD_SAMPLE_RATE) && mouse_command(rate);
}

void x86_64_ps2_init(void)
{
    UBYTE config;

    ps2_write_command(PS2_CMD_DISABLE_PORT1);
    ps2_write_command(PS2_CMD_DISABLE_PORT2);

    /* Flush whatever stale byte (if any) is left over from firmware's own
     * use of the controller before we start relying on the output-full
     * bit meaning "a byte we asked for." Bounded like every other poll
     * in this file: a controller whose status port is stuck reading
     * "output full" (no i8042 at all, or a wedged one) must not hang
     * boot here, before the PIT/PIC setup that follows this call ever
     * runs. */
    {
        int i;
        for (i = 0; i < PS2_POLL_LIMIT
                     && (port_inb(PS2_STATUS) & PS2_STATUS_OUTPUT_FULL); i++)
            port_inb(PS2_DATA);
    }

    ps2_write_command(PS2_CMD_READ_CONFIG);
    config = ps2_read_data();
    config |= PS2_CFG_PORT1_IRQ_ENABLE | PS2_CFG_PORT2_IRQ_ENABLE
              | PS2_CFG_PORT1_TRANSLATE;
    ps2_write_command(PS2_CMD_WRITE_CONFIG);
    ps2_write_data(config);

    ps2_write_command(PS2_CMD_ENABLE_PORT2);
    /* Negotiate while the keyboard port is disabled, so replies cannot
     * consume scancodes. Three-byte mice identify as zero as before. */
    if (mouse_command(MOUSE_CMD_SET_DEFAULTS) && mouse_rate(200) &&
        mouse_rate(100) && mouse_rate(80) && mouse_command(MOUSE_CMD_IDENTIFY))
        mouse_has_wheel = ps2_read_data() == MOUSE_ID_WHEEL;
    if (!mouse_has_wheel) (void)mouse_command(MOUSE_CMD_SET_DEFAULTS);
    (void)mouse_command(MOUSE_CMD_ENABLE_REPORTING);
    ps2_write_command(PS2_CMD_ENABLE_PORT1);
}

/*
 * Set 1 also has two "extended" prefix bytes ahead of keys with no place
 * in the original XT layout: 0xe0 for the dedicated arrow-key cluster,
 * Ins/Del/Home/End/PgUp/PgDn and right Ctrl/Alt, 0xe1 for Pause/Break
 * alone. Decode those prefixes here before forwarding key transitions.
 *
 * The 0xe0 byte itself carries no key of its own, but the single byte
 * that follows it does: Set 1 reuses the same low byte for the dedicated
 * cluster as for the numpad-area/left-side key it sits next to (0xe0 0x48
 * for the physical Up arrow is the same 0x48 as numpad-8/KEY_UPARROW;
 * likewise 0x52/KEY_INSERT, 0x53/KEY_DELETE, 0x47/KEY_HOME, and so on).
 * Use the Atari keypad scancodes for the native identities of unprefixed
 * digits and the decimal point. The BIOS console keeps its original
 * mappings, including the Hatari-style keypad parentheses for Page Up/Down.
 *
 * 0xe1 has no such follow-on key: it only ever starts Pause/Break's own
 * fixed six-byte sequence (E1 1D 45 E1 9D C5), which this driver has no
 * use for and no partial-byte meaning to give, so the whole sequence
 * (the five bytes after the 0xe1 itself) is swallowed instead of being
 * forwarded piecemeal as unrelated keys.
 *
 * Print Screen uses two back-to-back extended pairs, E0 2A E0 37
 * on make and E0 B7 E0 AA on break -- not a single E0<byte> pair like
 * every other extended key. Forwarding 0x2a/0xb7 the way an ordinary
 * extended byte is forwarded would misread it as Left Shift (KEY_LSHIFT
 * is 0x2a) toggling modifier state, and forwarding 0x37 would trigger
 * CONF_WITH_EXTENDED_MOUSE's own kbd_int() handling of 0x37 as "mouse
 * button 3" -- so this one sequence is recognized (only when 0x2a/0xb7
 * itself arrived right after an 0xe0, never a bare, unprefixed press of
 * the real Left Shift key) and swallowed whole, second E0 included.
 */
static int ps2_e1_bytes_left;
static BOOL ps2_saw_e0;
static BOOL ps2_prtscn_second_half;
static void ps2_mouse_data(UBYTE byte);

static void ps2_keyboard_data(UBYTE sc)
{
    BOOL extended = ps2_saw_e0;

    ps2_saw_e0 = FALSE;

    if (sc == 0xe0) {
        ps2_saw_e0 = TRUE;
        return;
    }
    if (sc == 0xe1) {
        ps2_e1_bytes_left = 5;
        return;
    }
    if (ps2_e1_bytes_left) {
        ps2_e1_bytes_left--;
        return;
    }
    if (ps2_prtscn_second_half) {
        ps2_prtscn_second_half = FALSE;
        return;
    }
    if (extended && (sc == 0x2a || sc == 0xb7)) {
        ps2_prtscn_second_half = TRUE;
        return;
    }

    /* Keep PC-only identities distinct in the native bitmap while
     * preserving the console's Atari mappings. */
    {
        unsigned key = sc & 0x7f;
        UBYTE legacy = key;

        if (extended) {
            switch (key) {
            case 0x1c: key = KBD_KP_ENTER; legacy = 0x72; break;
            case 0x1d: key = KBD_RIGHT_CONTROL; break;
            case 0x35: key = KBD_KP_DIVIDE; legacy = 0x65; break;
            case 0x38: key = KBD_RIGHT_ALT; break;
            case 0x49: key = KBD_PAGE_UP; legacy = IKBD_KEY_KP_LPAREN; break;
            case 0x4f: key = KBD_END; break;
            case 0x51: key = KBD_PAGE_DOWN; legacy = IKBD_KEY_KP_RPAREN; break;
            case 0x5b: key = KBD_LEFT_META; legacy = 0; break;
            case 0x5c: key = KBD_RIGHT_META; legacy = 0; break;
            case 0x5d: key = KBD_MENU; legacy = 0; break;
            }
        } else {
            switch (key) {
            case 0x37: key = KBD_KP_MULTIPLY; legacy = 0x66; break;
            case 0x45: key = KBD_NUM_LOCK; break;
            case 0x46: key = KBD_SCROLL_LOCK; break;
            case 0x47: key = 0x67; break; /* Keypad 7 */
            case 0x48: key = 0x68; break;
            case 0x49: key = 0x69; break;
            case 0x4b: key = 0x6a; break; /* Keypad 4 */
            case 0x4c: key = 0x6b; break;
            case 0x4d: key = 0x6c; break;
            case 0x4f: key = 0x6d; break; /* Keypad 1 */
            case 0x50: key = 0x6e; break;
            case 0x51: key = 0x6f; break;
            case 0x52: key = 0x70; break; /* Keypad 0 */
            case 0x53: key = 0x71; break; /* Keypad decimal point */
            case 0x57: key = KBD_F11; legacy = IKBD_KEY_HELP; break;
            case 0x58: key = KBD_F12; legacy = IKBD_KEY_UNDO; break;
            }
        }
        kbd_int_key(key,!(sc & 0x80),legacy);
    }
}

static void ps2_service(void)
{
    UBYTE status = port_inb(PS2_STATUS);

    if (!(status & PS2_STATUS_OUTPUT_FULL))
        return;

    if (status & PS2_STATUS_AUX_DATA)
        ps2_mouse_data(port_inb(PS2_DATA));
    else
        ps2_keyboard_data(port_inb(PS2_DATA));
}

void x86_64_ps2_keyboard_irq(void)
{
    ps2_service();
}

/* Convert the controller's Y-up axes and button bits to the IKBD
 * packet used by the rest of the input stack. A fourth byte is read only
 * when the controller identified a wheel mouse. */
static unsigned int mouse_byte_index;
static UBYTE mouse_bytes[4];

static SBYTE mouse_delta(WORD value)
{
    return value > 127 ? 127 : value < -128 ? -128 : value;
}

static void ps2_mouse_data(UBYTE byte)
{
    SBYTE packet[3];
    WORD dx, dy;
    if (!mouse_byte_index && !(byte & 8)) return;
    mouse_bytes[mouse_byte_index++] = byte;
    if (mouse_byte_index != (mouse_has_wheel ? 4U : 3U)) return;
    mouse_byte_index = 0;

    dx = mouse_bytes[1] - ((mouse_bytes[0] & 0x10) ? 256 : 0);
    dy = mouse_bytes[2] - ((mouse_bytes[0] & 0x20) ? 256 : 0);
    packet[0] = 0xf8 | ((mouse_bytes[0] & 1) << 1) | ((mouse_bytes[0] & 2) >> 1);
    packet[1] = mouse_delta(dx);
    packet[2] = mouse_delta(-dy);
#if CONF_WITH_CUIS
    if (mouse_has_wheel) {
        cuis_mouse_packet_wheel(packet,(SBYTE)mouse_bytes[3]);
        return;
    }
#endif
    call_mousevec(packet);
}

void x86_64_ps2_mouse_irq(void)
{
    ps2_service();
}
