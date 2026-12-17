/* An ordinary GEM application alongside the resident libaes EmuDesk. */
#define AES_LEGACY_API
#include <stddef.h>
#include <gem.h>
#include "../elf_client.h"
#include <unistd.h>
#include "window_paint.h"
extern short _app;
#define VERIFY(c) do { if (!(c)) { record("FAIL",__LINE__,0); _Exit(99); } } while (0)
static void record(const char *event, unsigned number, unsigned window)
{
    char text[100], digits[12];
    unsigned used = 0, n, at;
    const char *prefix = "x32 desktop client ";
    while (*prefix) text[used++] = *prefix++;
    while (*event) text[used++] = *event++;
    for (at = 0; at < 2; at++) {
        text[used++] = ' '; n = 0;
        do { digits[n++] = '0'+number%10; number /= 10; } while (number);
        while (n) text[used++] = digits[--n];
        number = window;
    }
    text[used++] = '\r'; text[used++] = '\n';
    write(-2, text, used);  /* AUX: */
}

int main(int argc, char **argv)
{
    short me, window, message[8], events, key, modifiers;
    VERIFY(_app == 1);
    VERIFY((me = appl_init()) > 0 && appl_find("EMUDESK") > 0);
    VERIFY(shel_write(SWM_NEWMSG,NM_APTERM,0,NULL,NULL) == 1);
    if (argc > 1) {
        const char *expected = "param", *actual = argv[1];
        VERIFY(argc == 2);
        while (*expected && *actual == *expected) { actual++; expected++; }
        VERIFY(!*expected && !*actual);
        record("PARAMETERS PASS",me,0);
    }
    VERIFY(select_workstation());
    window = wind_create(NAME|CLOSER|MOVER,600,100,360,220);
    VERIFY(window > 0 && wind_set_str(window,WF_NAME,"Resident GEM application"));
    VERIFY(wind_open(window,600,100+(me&1)*280,360,220));
    record("READY",me,window);
    for (;;) {
        events = evnt_multi(MU_KEYBD|MU_MESAG,0,0,0,0,0,0,0,0,0,0,0,0,0,
                            message,0,NULL,NULL,NULL,&modifiers,&key,NULL);
        VERIFY(events);
        if ((events & MU_MESAG) && message[0] == WM_REDRAW) VERIFY(draw(window));
        if ((events & MU_MESAG) && message[0] == WM_TOPPED) VERIFY(wind_set(window,WF_TOP,0,0,0,0));
        if ((events & MU_MESAG) && message[0] == WM_CLOSED) break;
        if ((events & MU_MESAG) && message[0] == AP_TERM) break;
        if (events & MU_KEYBD) {
            if (!(key & 255))
                record("FUNCTION KEY",(unsigned short)key,(unsigned short)modifiers);
            if ((key & 255) == 'q') break;
            if ((key & 255) == 'f') {
                record("fault READY",me,window);
                __asm__ volatile ("ud2");
            }
        }
    }
    VERIFY(wind_close(window) && wind_delete(window));
    VERIFY(appl_exit());
    record("EXIT",me,37);
    return 37;
}
