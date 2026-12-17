/* Native GEM accessory for the console-first virtual machine desktop builds. */
#include <gem.h>
#include "libaes_fnts.h"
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

/* Exercise the typed selector API and the initial CDIS window paint
 * without requiring another round of input from the desktop driver. */
static int native_selector(void)
{
    short handle, button = -1, features;
    char path[128] = "C:\\", name[64] = "New long document.txt";
    char masks[] = "*.TXT\0*\0";
    EVNT ev = {0};
    XFSL_DIALOG *dialog;
    if (!appl_getinfo(AES_WDIALOG,&features,NULL,NULL,NULL) || !(features & 8)) return 0;
    dialog = mt_fslx_open(NULL,-1,-1,&handle,path,sizeof(path),name,sizeof(name),
                          masks,NULL,NULL,SORTBYNAME,GETMULTI,&aes_global);
    if (!dialog || handle <= 0) return 0;
    ev.mwhich = MU_MESAG|MU_TIMER;
    ev.msg[0] = WM_CLOSED; ev.msg[3] = handle;
    if (mt_fslx_evnt(dialog,&ev,path,name,&button,NULL,NULL,NULL,&aes_global) ||
        button || ev.mwhich != MU_TIMER || strcmp(name,"New long document.txt") ||
        strcmp(path,"C:\\")) return 0;
    return mt_fslx_close(dialog,&aes_global);
}

static short native_font_previews;

static void native_font_preview(short x, short y, short *clip, int32_t id,
                                int32_t pt, int32_t ratio, char *sample)
{
    if (id == 0x12345 && pt == 0x000c8000 && ratio == 0x00018000 &&
        clip && x >= clip[0] && x <= clip[2] && y >= clip[1] && y <= clip[3] &&
        !strcmp(sample,"Native preview"))
        ++native_font_previews;
}

static int native_font_selector(void)
{
    FNTS_ITEM font = {.display = native_font_preview, .id = 0x12345, .mono = 1,
                      .full_name = "Custom Regular", .family_name = "Custom",
                      .style_name = "Regular"};
    char full[FNTS_NAME_BYTES+1], family[FNTS_NAME_BYTES+1], style[FNTS_NAME_BYTES+1];
    FNT_DIALOG *dialog;
    EVNT ev = {0};
    short workstation, handle, button, features;
    int32_t font_id, pt, ratio;
    if (!appl_getinfo(AES_WDIALOG,&features,NULL,NULL,NULL) || !(features & 4)) return 0;
#if CONF_WITH_CDIS_SURFACES
    workstation = mt_graf_surface_handle(&aes_global);
#else
    workstation = graf_handle(NULL,NULL,NULL,NULL);
#endif
    dialog = mt_fnts_create(workstation,1,FNTS_BTMP|FNTS_MONO,0,"Native preview",NULL,&aes_global);
    if (!dialog) return 0;
    full[FNTS_NAME_BYTES] = family[FNTS_NAME_BYTES] = style[FNTS_NAME_BYTES] = '!';
    if (!mt_fnts_get_name(dialog,1,full,family,style,&aes_global) ||
        !full[0] || !family[0] || !style[0] || full[FNTS_NAME_BYTES] != '!' ||
        family[FNTS_NAME_BYTES] != '!' || style[FNTS_NAME_BYTES] != '!') return 0;

    handle = mt_fnts_open(dialog,FNTS_RATIO,-1,-1,1,0x000d8000,0x20000,&aes_global);
    if (handle <= 0 || !mt_wind_new(&aes_global)) return 0;
    /* wind_new retires the window while the FNTS descriptor stays reusable. */
    handle = mt_fnts_open(dialog,FNTS_RATIO,-1,-1,1,0x000d8000,0x20000,&aes_global);
    if (handle <= 0) return 0;
    ev.mwhich = MU_MESAG|MU_TIMER; ev.msg[0] = WM_CLOSED; ev.msg[3] = handle;
    if (mt_fnts_evnt(dialog,&ev,&button,NULL,&font_id,&pt,&ratio,&aes_global) ||
        button != FNTS_CANCEL || font_id != 1 || (pt & 0xffff) ||
        ratio != 0x10000 || ev.mwhich != MU_TIMER) return 0;

    if (!mt_fnts_add(dialog,&font,&aes_global) ||
        !mt_fnts_update(dialog,FNTS_RATIO,font.id,0x000c8000,0x00018000,&aes_global) ||
        native_font_previews != 1) return 0;
    mt_fnts_remove(dialog,&aes_global);
    return mt_fnts_delete(dialog,0,&aes_global);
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
    if (!native_font_selector()) {
        RECORD("Native desktop accessory: FAIL (font selector)\r\n");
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
