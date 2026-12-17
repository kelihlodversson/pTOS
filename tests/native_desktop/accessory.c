/* Native GEM accessory for the console-first virtual machine desktop builds. */
#include <gem.h>
#include "aesopcodes.h"
#include "../../aes/gemsuper.h"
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

/* Exercise the native AESPB envelope and the initial CDIS window paint
 * without requiring another round of input from the desktop driver. */
static int native_selector(void)
{
    short control[] = {FSLX_OPEN,6,1,6,1}, out[4], features;
    char path[128] = "C:\\", name[64] = "New long document.txt";
    char masks[] = "*.TXT\0*\0";
    short in[] = {-1,-1,sizeof(path),sizeof(name),SORTBYNAME,GETMULTI};
    intptr_t args[] = {0,(intptr_t)path,(intptr_t)name,(intptr_t)masks,0,0};
    intptr_t result[2] = {0,0};
    AESPB pb = {control,&aes_global,in,out,args,result};
    EVNT ev = {0};
    XFSL_DIALOG *dialog;
    if (!appl_getinfo(AES_WDIALOG,&features,NULL,NULL,NULL) || !(features & 8)) return 0;
    control[3] = 5;
    if (!aes(&pb)) return 0;
    control[3] = 6;
    if (aes(&pb) || !result[0] || out[0] <= 0) return 0;
    dialog = (XFSL_DIALOG *)result[0];
    ev.mwhich = MU_MESAG|MU_TIMER;
    ev.msg[0] = WM_CLOSED; ev.msg[3] = out[0];
    control[0] = FSLX_EVNT; control[1] = 0; control[2] = control[3] = 4;
    args[0] = result[0]; args[1] = (intptr_t)&ev;
    args[2] = (intptr_t)path; args[3] = (intptr_t)name;
    if (aes(&pb) || out[0] || out[1] || ev.mwhich != MU_TIMER ||
        strcmp(name,"New long document.txt") || strcmp(path,"C:\\")) return 0;
    return mt_fslx_close(dialog,&aes_global);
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

    if (!native_selector()) {
        RECORD("Native desktop accessory: FAIL (file selector)\r\n");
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
