/* Exercise USB boot keyboard keypad makes and breaks through the HID decoder. */
#include "../../usb/udd_keyboard.c"

/* Sanitizers may retain the registration table. The fixture never probes
 * a device or performs USB transfers. */
long usb_disable_asynch(long disable) { __builtin_abort(); }
long usb_maxpacket(struct usb_device *dev, unsigned long pipe) { __builtin_abort(); }
long usb_set_protocol(struct usb_device *dev, long ifnum, long protocol) { __builtin_abort(); }
long usb_set_idle(struct usb_device *dev, long ifnum, long duration, long report_id) { __builtin_abort(); }
LONG usb_submit_async_int_msg(struct usb_async_int_msg *msg) { __builtin_abort(); }
LONG usb_cancel_async_int_msg(struct usb_async_int_msg *msg) { __builtin_abort(); }
int kprintf(const char *format, ...) { __builtin_abort(); }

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
    static const UBYTE keypad[] = {0x6d,0x6e,0x6f,0x6a,0x6b,0x6c,0x67,0x68,0x69,0x70,0x71};
    unsigned i;

    for (i = 0; i < sizeof(keypad); i++) {
        usb_key(0x59 + i,TRUE);
        if (last_key != keypad[i] || last_legacy != keypad[i] || !last_down) return 1;
        usb_key(0x59 + i,FALSE);
        if (last_key != keypad[i] || last_legacy != keypad[i] || last_down) return 2;
    }

    kbd_data.report[2] = 0x60; /* Keypad 8 */
    kbd_data.report[3] = 0x52; /* Up arrow */
    keyboard_report_complete(NULL,0,8);
    if (!kbd_down(&pressed,0x68) || !kbd_down(&pressed,0x48)) return 3;
    kbd_data.report[3] = 0;
    keyboard_report_complete(NULL,0,8);
    if (!kbd_down(&pressed,0x68) || kbd_down(&pressed,0x48)) return 4;
    kbd_data.report[2] = 0;
    keyboard_report_complete(NULL,0,8);
    return kbd_has_keys(&pressed) ? 5 : 0;
}
