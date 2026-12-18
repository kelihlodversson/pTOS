/* Exercise distinct keypad and navigation identities through the PS/2 decoder. */
#include "../../bios/machine/pc-x86_64/ps2.c"

static KBD_STATE pressed;
static unsigned last_key;
static UBYTE last_legacy;
static BOOL last_down;

void kbd_int_key(unsigned key, BOOL down, UBYTE legacy)
{
    last_key = key;
    last_legacy = legacy;
    last_down = down;
    kbd_set(&pressed,key,down);
}

int main(void)
{
    static const UBYTE scancodes[] = {0x47,0x48,0x49,0x4b,0x4c,0x4d,0x4f,0x50,0x51,0x52,0x53};
    unsigned i;

    for (i = 0; i < sizeof(scancodes); i++) {
        ps2_keyboard_data(scancodes[i]);
        if (last_key != 0x67 + i || last_legacy != scancodes[i] || !last_down) return 1;
        ps2_keyboard_data(scancodes[i] | 0x80);
        if (last_key != 0x67 + i || last_legacy != scancodes[i] || last_down) return 2;
    }

    ps2_keyboard_data(0x48); /* Keypad 8 */
    ps2_keyboard_data(0xe0);
    ps2_keyboard_data(0x48); /* Up arrow */
    if (!kbd_down(&pressed,0x68) || !kbd_down(&pressed,0x48)) return 3;
    ps2_keyboard_data(0xe0);
    ps2_keyboard_data(0xc8);
    if (!kbd_down(&pressed,0x68) || kbd_down(&pressed,0x48)) return 4;
    ps2_keyboard_data(0xc8);
    return kbd_has_keys(&pressed) ? 5 : 0;
}
