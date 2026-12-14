/* Native GEM accessory for the console-first virtual machine desktop builds. */
#include <gem.h>
#include <string.h>
#include <unistd.h>
#include "../x32_desktop/window_paint.h"

extern short _app;

#define RECORD(text) ((void)write(-2, text, sizeof(text) - 1))

static int native_messages(short sender)
{
    AESGLOBAL receiver = {0};
    struct AES_MESSAGE_INFO message;
    static uint8_t bytes[4101], output[4101];
    unsigned i;
    int ok;

    if (mt_appl_init(&receiver) <= 0 || receiver.ap_id == sender)
        return 0;
    for (i = 0; i < sizeof(bytes); i++) bytes[i] = (uint8_t)i;
    ok = appl_write(receiver.ap_id,0x11234567,bytes,sizeof(bytes)) == 0 &&
        mt_evnt_mesag(&message,&receiver) == MU_MESAG &&
        message.name == 0x11234567 && message.sender == sender && message.size == sizeof(bytes) &&
        mt_appl_read(output,sizeof(output)-1,&receiver) < 0 &&
        mt_appl_read(output,sizeof(output),&receiver) == sizeof(output) &&
        !memcmp(bytes,output,sizeof(bytes));
    return mt_appl_exit(&receiver) && ok;
}

int main(void)
{
    short id, events, message[8], key = 0;
    short window;

    if (_app != 0) {
        RECORD("Native desktop accessory: FAIL (startup role)\r\n");
        return 1;
    }
    id = appl_init();
    if (id <= 0 || appl_find("EMUDESK") <= 0 ||
        menu_register(id,"Native desktop probe") < 0 || !select_workstation()) {
        RECORD("Native desktop accessory: FAIL (AES registration or workstation)\r\n");
        return 1;
    }
    if (!native_messages(id)) {
        RECORD("Native desktop accessory: FAIL (native AES messaging)\r\n");
        return 1;
    }

    window = wind_create(NAME | CLOSER | MOVER,48,64,200,124);
    if (window <= 0) { RECORD("Native desktop accessory: FAIL (create)\r\n"); return 1; }
    if (!wind_set_str(window,WF_NAME,"Native desktop probe")) { RECORD("Native desktop accessory: FAIL (name)\r\n"); return 1; }
    if (!wind_open(window,48,64,200,124)) { RECORD("Native desktop accessory: FAIL (open)\r\n"); return 1; }
    if (!draw(window)) { RECORD("Native desktop accessory: FAIL (redraw)\r\n"); return 1; }

    RECORD("Native desktop accessory ready\r\n");
    do {
        events = evnt_multi_16(MU_KEYBD | MU_MESAG,0,0,0,0,0,0,0,0,0,0,0,0,0,
                               message,0,NULL,NULL,NULL,NULL,&key,NULL);
        if (!events || ((events & MU_MESAG) && message[0] == WM_REDRAW && !draw(window)))
            goto failed;
    } while (!(events & MU_KEYBD) || (key & 255) != 'a');

    if (!wind_close(window) || !wind_delete(window) || !appl_exit())
        goto failed;
    RECORD("Native desktop accessory and routed input: PASS\r\n");
    return 0;

failed:
    RECORD("Native desktop accessory: FAIL\r\n");
    return 1;
}
