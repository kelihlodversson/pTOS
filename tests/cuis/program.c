#include "portab.h"
#include "kbd.h"
#include "fpipe.h"
#include "../x32_probe/exec.h"
/* Real standard-ELF clients, with overlapping lifetimes in distinct spaces. */
#include "config.h"
#include "message_probe.h"
#include "gemerror.h"
#include "../elf_client.h"
#include <unistd.h>
int libaes_object_checks(void);
typedef char object_x32_size[(sizeof(OBJECT) == 24) ? 1 : -1];

/* Deliberately poison unused slots. Session calls must never inspect them. */
static LONG raw(ULONG function, UQUAD handle)
{
    register UQUAD ax __asm__("rax") = ((UQUAD)CUIS_SERVICE_CLASS << 32) | function;
    register UQUAD di __asm__("rdi") = handle;
    register UQUAD si __asm__("rsi") = ~0ULL, dx __asm__("rdx") = ~0ULL;
    register UQUAD r10 __asm__("r10") = ~0ULL, r8 __asm__("r8") = ~0ULL;
    register UQUAD r9 __asm__("r9") = ~0ULL;
    __asm__ volatile ("syscall" : "+a"(ax)
        : "r"(di), "r"(si), "r"(dx), "r"(r10), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory", "cc");
    return (LONG)ax;
}
#undef CHECK
#define CHECK(condition) do { if (!(condition)) return 0x4000 | __LINE__; } while (0)
static int region_checks(LONG window)
{
    LONG x, y, width, height, occluder;
    CHECK(probe_display_lock(probe_session_open(),1,0) == E_OK);
    CHECK(probe_window_region(window, 0, &x, &y, &width, &height) == 1);
    CHECK(x == 0 && y == 30 && width == 100 && height == 90);
    x = 777;
    CHECK(probe_window_region(window, 0, &x, &y, &width, (LONG *)0) == EIMBA);
    CHECK(x == 777);
    CHECK(probe_call6(CUIS_REGION_INFO,window,0,(1ULL << 32) | (uintptr_t)&height,0,0,0) == EIMBA);
    CHECK(x == 777);
    CHECK(probe_call6(CUIS_REGION_INFO,window,0,0x80000000UL,0,0,0) == EIMBA);
    CHECK(probe_call6(CUIS_REGION_INFO,window,1ULL << 32,(uintptr_t)&height,0,0,0) == EINVAL);
    CHECK(probe_window_region(window, 0, &x, &y, &width, &height) == 1);
    CHECK(probe_window_region(window, 1, (LONG *)0, (LONG *)0, (LONG *)0, (LONG *)0) == 0);
    CHECK(probe_display_lock(probe_session_open(),1,0) == E_OK);
    CHECK(probe_display_lock(probe_session_open(),0,0) == E_OK);
    CHECK(probe_display_lock(probe_session_open(),0,0) == E_OK);
    occluder = probe_window_create(0, 40, 20, 10);
    CHECK(occluder >= 0 && probe_window_show(occluder) == E_OK);
    CHECK(probe_display_lock(probe_session_open(),1,0) == E_OK);
    CHECK(probe_window_region(window, 0, &x, &y, &width, &height) == 1);
    CHECK(x == 0 && y == 30 && width == 100 && height == 10);
    CHECK(probe_window_region(window, 1, &x, &y, &width, &height) == 1);
    CHECK(x == 0 && y == 50 && width == 100 && height == 70);
    CHECK(probe_window_region(window, 2, &x, &y, &width, &height) == 1);
    CHECK(x == 20 && y == 40 && width == 80 && height == 10);
    CHECK(probe_window_region(window, 3, &x, &y, &width, &height) == 0);
    CHECK(probe_display_lock(probe_session_open(),0,0) == E_OK);
    CHECK(probe_window_destroy(occluder) == E_OK);
    return 0;
}
static int key_checks(LONG window)
{
    CHECK(probe_window_raise(window) == E_OK);
    {
        KBD_STATE state;
        LONG fd = probe_gemdos(GEMDOS_FOPEN32,(uintptr_t)KBD_PATH,0,0,0);

        CHECK(fd >= 0);
        CHECK(probe_gemdos(GEMDOS_FREAD32,fd,sizeof(state)-1,(uintptr_t)&state,0) == EINVAL);
        CHECK(probe_gemdos(GEMDOS_FREAD32,fd,sizeof(state),(uintptr_t)&state,0) == sizeof(state));
        CHECK(!state.bytes[0] && !kbd_has_keys(&state));
#if CONF_WITH_X86_64_MEMTEST
        CHECK(probe_gemdos(GEMDOS_FREAD32,fd,sizeof(state),0,0) == EIMBA);
        CHECK(probe_gemdos(GEMDOS_FREAD32,fd,sizeof(state),(uintptr_t)&state,0) == sizeof(state));
        CHECK(!state.bytes[0] && kbd_down(&state,0x25));
        CHECK(probe_gemdos(GEMDOS_FREAD32,fd,sizeof(state),(uintptr_t)&state,0) == sizeof(state));
        CHECK(!state.bytes[0] && !kbd_has_keys(&state));
#endif
        CHECK(probe_gemdos(GEMDOS_FCNTL32,fd,GEMDOS_O_NDELAY,GEMDOS_F_SETFL,0) == E_OK);
        CHECK(probe_gemdos(GEMDOS_FREAD32,fd,sizeof(state),(uintptr_t)&state,0) == EAGAIN);
        CHECK(probe_gemdos(GEMDOS_FCLOSE32,fd,0,0,0) == E_OK);
    }
    return 0;
}
static int pointer_checks(void)
{
    LONG session=probe_session_open(), window, x, y, buttons, modifiers;
    CHECK(probe_call6(CUIS_INPUT_STATE,session,(uintptr_t)&x,(uintptr_t)&y,
                     (uintptr_t)&buttons,(uintptr_t)&modifiers,0) == E_OK);
    /* The IRQ moves one pixel right and up. Start outside the target so
     * hover readiness cannot satisfy EVENT_WAIT before the IRQ is armed. */
    window=probe_window_create(x+1,y-1,10,10);
    CHECK(window >= 0 && probe_window_show(window) == E_OK);
    CHECK(probe_event_wait(window,CUIS_EVENT_POINTER,0) == 0);
    CHECK(probe_event_wait(window,0,0) == EINVAL);
    CHECK(probe_event_wait(window,32,0) == EINVAL);
    CHECK(probe_event_wait(window,CUIS_EVENT_POINTER,-2) == EINVAL);
    CHECK(probe_event_wait(window,CUIS_EVENT_POINTER,1) == 0);
#if CONF_WITH_X86_64_MEMTEST
    {
        CUIS_POLL_REQUEST request = {0};
        CUIS_POLL_RESULT event;
        LONG fd;
        CHECK(probe_event_wait(window,CUIS_EVENT_POINTER,-1) == 1);
        CHECK(probe_window_focused(window) == 1);
        request.events = CUIS_READY_BUTTON; request.clicks = 1;
        request.button_mask = request.button_state = 1;
        fd = probe_arm(session,&request);
        CHECK(fd >= 0 && probe_gemdos(0x3f,fd,sizeof(event),0,0) == EIMBA);
        CHECK(probe_poll(fd,request.generation,&event) == CUIS_READY_BUTTON);
        CHECK(event.clicks == 1 && (event.buttons&3) == 1);
        CHECK(probe_call6(CUIS_INPUT_STATE,session,(uintptr_t)&x,(uintptr_t)&y,
                         (uintptr_t)&buttons,(uintptr_t)&modifiers,0) == E_OK && buttons == 0);
    }
#endif
    CHECK(probe_window_destroy(window) == E_OK);
    return 0;
}
static int message_checks(LONG session, LONG window)
{
    PROBE_PACKET packet;
    LONG ready;
    (void)window;
    CHECK(probe_packet_wait(session,0) == CUIS_READY_TIMER);
    CHECK(probe_packet_write(session,session,7,22,33,44) == sizeof(packet));
    CHECK(probe_packet_wait(session,-1) == CUIS_READY_MESSAGE);
    /* Readiness does not consume; rejected output cannot consume bytes. */
    CHECK(probe_packet_read(session,NULL) == EIMBA);
    CHECK(probe_packet_wait(session,-1) == CUIS_READY_MESSAGE);
    CHECK(probe_packet_read(session,&packet) == sizeof(packet));
    CHECK(packet.endpoint == session && packet.word[0] == 7 && packet.word[3] == 44);
    ready = probe_packet_wait(session,1);
    CHECK(ready == CUIS_READY_TIMER);
    return 0;
}
int main(int argc, char **argv, char **envp)
{
    GRECT first = { 0, 0, 20, 20 }, second = { 10, 10, 20, 20 };
    LONG handle, window;
    ULONG owner = 0, parent_window = 0, function;
    char tail[] = { 17, 'c', '0', '0', '0', '0', '0', '0', '0', '0',
                    '0', '0', '0', '0', '0', '0', '0', '0', 0 };
    static const char digits[] = "0123456789abcdef";
    int i, rc;
    (void)envp;
    rc = libaes_object_checks();
    if (rc) return rc;
    CHECK(argc == 1 || argc == 2);
    CHECK(raw(0x7fff, ~0ULL) == EINVFN);
    CHECK(probe_session_query(0) == EACCDN);
    if (argc == 2) {
        for (i = 1; i <= 8; i++) {
            char c = argv[1][i];
            CHECK((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
            owner = (owner << 4) | (c <= '9' ? c - '0' : c - 'a' + 10);
        }
        for (i = 9; i <= 16; i++) {
            char c = argv[1][i];
            CHECK((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
            parent_window = (parent_window << 4) | (c <= '9' ? c - '0' : c - 'a' + 10);
        }
        CHECK(probe_session_query(owner) == EACCDN);
        CHECK(probe_session_close(owner) == EACCDN);
        CHECK(probe_packet_read(owner,NULL) == EACCDN);
        CHECK(probe_packet_write(owner, 0, 1, 2, 3, 4) == EACCDN);
        CHECK(probe_call6(CUIS_ENDPOINT_FD,owner,CUIS_FD_ACQUIRE,0,0,0,0) == EACCDN);
        CHECK(probe_event_wait(parent_window, CUIS_EVENT_POINTER, 0) == EACCDN);
        CHECK(probe_event_wait(parent_window, CUIS_EVENT_POINTER, 0) == EACCDN);
        CHECK(probe_call6(CUIS_INPUT_STATE,owner,0,0,0,0,0) == EACCDN);
    }
    handle = probe_message_session_open();
    CHECK(handle >= 0 && probe_session_open() == handle);
    if (argc == 2) {
        /* GEM appl_write needs no receiver handshake or permission API. */
        CHECK(probe_packet_write(owner, handle, 1, 2, 3, 4) == sizeof(PROBE_PACKET));
    }
    CHECK(raw(CUIS_SESSION_START, ~0ULL) == EINVAL && probe_session_open() == handle);
    CHECK(raw(CUIS_SESSION_QUERY, (1ULL << 32) | (ULONG)handle) == EINVAL);
    CHECK(raw(CUIS_SESSION_END, (1ULL << 32) | (ULONG)handle) == EINVAL);
    CHECK(raw(CUIS_SESSION_END, ~0ULL) == EINVAL);
    CHECK(probe_session_query(-1) == EINVAL);
    CHECK(raw(CUIS_SESSION_QUERY, handle) == E_OK);
    {
        static const ULONG retired[] = {10,11,12,13,14,16,17,18,19,21,22,23,25,28,29,52,
            20,24,32,43,44,45
        };
        ULONG retired_index;
        for (retired_index=0;retired_index<sizeof(retired)/sizeof(retired[0]);retired_index++)
            CHECK(probe_call6(retired[retired_index],handle,0,0,0,0,0) == EINVFN);
    }
    if (argc == 2 && argv[1][0] == 'u') {
        LONG x, y, w, h;
        CHECK(probe_window_create(0, 0, 1, 1) == EAGAIN);
        CHECK(probe_display_lock(owner,0,0) == EACCDN);
        CHECK(probe_window_focused(parent_window) == EACCDN);
        CHECK(probe_window_region(parent_window, 0, &x, &y, &w, &h) == EACCDN);
        return 77;
    }
    window = probe_window_create_active(-10, 20, 100, 80);
    CHECK(window >= 0);
    CHECK(probe_window_raise(window) == EINVAL);
    CHECK(probe_window_show(window) == E_OK);
    CHECK(probe_window_hide(window) == E_OK);
    CHECK(probe_window_show(window) == E_OK);
    CHECK(probe_window_lower(window) == E_OK);
    CHECK(probe_window_raise(window) == E_OK);
    CHECK(probe_window_configure(window, -20, 30, 120, 90) == E_OK);
    CHECK(probe_window_configure(window, -20, 30, 120, 90) == E_OK);
    CHECK(probe_window_configure(window, 1, 2, 3, 0) == EINVAL);
    CHECK(probe_window_destroy(-1) == EINVAL);
    CHECK(probe_window_create(0x7fffffffL, 0, 1, 1) == EINVAL);
    CHECK(rc_intersect(&first, &second) && second.g_x == 10 && second.g_y == 10 &&
          second.g_w == 10 && second.g_h == 10 && inside(19, 19, &second));
    rc = region_checks(window);
    if (rc) return rc;
    CHECK(probe_window_raise(window) == E_OK);
    CHECK(probe_window_focused(window) == 1);
    CHECK(probe_window_hide(window) == E_OK && probe_window_focused(window) == 0);
    CHECK(probe_window_show(window) == E_OK);
    CHECK(probe_window_raise(window) == E_OK);
    if (argc == 2) {
        CHECK(probe_display_lock(probe_session_open(),1,0) == E_OK);
        CHECK(probe_window_focused(window) == 1);
            CHECK(probe_window_raise(parent_window) == EACCDN);
        for (function = CUIS_WINDOW_SHOW; function <= CUIS_WINDOW_LOWER; function++)
            CHECK(raw(function, parent_window) == EACCDN);
        CHECK(probe_window_destroy(parent_window) == EACCDN);
        CHECK(probe_window_configure(parent_window, 0, 0, 1, 1) == EACCDN);
        CHECK((ULONG)handle != owner && probe_session_query(owner) == EACCDN);
        if (argv[1][0] == 'o') {
            WORD x = 12, y = 34;
            CHECK(objc_offset(NULL, 1, &x, &y) == 0 && x == 12 && y == 34);
        }
        if (argv[1][0] == 'f') __asm__ volatile ("ud2");
        if (argv[1][0] == 'l') _Exit(77);
        return 77;             /* libaes destructor closes the child session */
    }
    for (i = 0; i < 8; i++) tail[2 + i] = digits[((ULONG)handle >> ((7 - i) * 4)) & 15];
    for (i = 0; i < 8; i++) tail[10 + i] = digits[((ULONG)window >> ((7 - i) * 4)) & 15];
    for (i = 0; i < 4; i++) {
        tail[1] = i == 0 ? 'c' : i == 1 ? 'l' : i == 2 ? 'f' : 'o';
        CHECK(x32_exec_argument(0, argv[0], tail + 1, 0) == (tail[1] == 'f' ? 0xffff : 77));
        {
            PROBE_PACKET packet;
            CHECK(probe_packet_read(handle,&packet) == sizeof(packet));
            CHECK(packet.endpoint > handle && packet.word[0] == 1 && packet.word[1] == 2 && packet.word[2] == 3 && packet.word[3] == 4);
            CHECK(probe_packet_wait(handle,0) == CUIS_READY_TIMER);
        }
        CHECK(probe_session_query(handle) == E_OK);
        CHECK(probe_window_focused(window) == 1);
        CHECK(probe_display_lock(probe_session_open(),1,0) == E_OK);
        CHECK(probe_display_lock(probe_session_open(),0,0) == E_OK);
        CHECK(probe_window_configure(window, -10, 20, 100, 80) == E_OK);
    }
    rc = message_checks(handle, window);
    if (rc) return rc;
    rc = key_checks(window);
    if (rc) return rc;
    rc = pointer_checks();
    if (rc) return rc;
    CHECK(probe_display_lock(probe_session_open(),1,0) == E_OK);
    tail[1] = 'u';
    CHECK(x32_exec_argument(0, argv[0], tail + 1, 0) == 77);
    CHECK(probe_display_lock(probe_session_open(),0,0) == E_OK);
    {
        PROBE_PACKET packet;
        CHECK(probe_packet_read(handle,&packet) == sizeof(packet));
        CHECK(packet.endpoint > handle && packet.word[0] == 1 && packet.word[1] == 2 && packet.word[2] == 3 && packet.word[3] == 4);
    }
    CHECK(probe_window_destroy(window) == E_OK);
    CHECK(probe_window_destroy(window) == EACCDN);
    window = probe_window_create(0, 0, 10, 10);
    CHECK(window >= 0);
    CHECK(probe_session_close(handle) == E_OK);
    CHECK(probe_window_destroy(window) == EACCDN);
    CHECK(probe_session_close(handle) == EACCDN);
    CHECK(probe_session_query(handle) == EACCDN);
    CHECK(probe_session_open() > handle);
    CHECK(probe_session_query(handle) == EACCDN);
    CHECK(probe_window_destroy(window) == EACCDN);
    window = probe_window_create_active(0, 0, 10, 10);
    CHECK(window >= 0 && probe_window_show(window) == E_OK);
    CHECK(probe_window_raise(window) == E_OK);
    CHECK(probe_display_lock(probe_session_open(),1,0) == E_OK);
    /* Leave the reopened session to library finalization. */
    {
        static const char pass[] = "x32 libaes objects: PASS\r\nx32 CUIS visibility: PASS\r\nx32 CUIS clipping: PASS\r\nx32 CUIS focus: PASS\r\nx32 CUIS keyboard: PASS\r\nx32 CUIS pointer/events: PASS\r\nx32 CUIS messages: PASS\r\nx32 libaes/CUIS sessions: PASS\r\n";
        CHECK(write(1, pass, sizeof(pass) - 1) == sizeof(pass) - 1);
    }
    return 77;
}
