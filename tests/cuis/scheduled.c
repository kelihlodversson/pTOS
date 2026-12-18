#include "../x32_probe/exec.h"
/* Isolated native clients exercise scheduling through active byte streams. */
#include "message_probe.h"
#include "kbd.h"
#include "gemerror.h"
#include "../elf_client.h"
#include <string.h>
#include <unistd.h>
#undef CHECK
#define CHECK(c) do { if (!(c)) return 0x5000 | __LINE__; } while (0)
static volatile ULONG private_state;
static void yield_peer(void)
{
    register UQUAD ax __asm__("rax") = (1ULL << 32) | 0xff;
    __asm__ volatile ("syscall" : "+a"(ax) : : "rcx","r11","memory","cc");
}
static LONG wait_syscall(UQUAD function, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD cookie)
{
    UQUAD actual;
    register UQUAD ax __asm__("rax") = function;
    register UQUAD fourth __asm__("r10") = d, fifth __asm__("r8") = 0, sixth __asm__("r9") = 0;
    __asm__ volatile ("movq %[cookie], %%xmm7; syscall; movq %%xmm7, %[actual]"
        : "+a"(ax), [actual] "=r"(actual)
        : "D"(a),"S"(b),"d"(c),"r"(fourth),"r"(fifth),"r"(sixth),[cookie] "r"(cookie)
        : "rcx","r11","xmm7","memory","cc");
    return actual == cookie ? (LONG)ax : EIMBA;
}

static LONG wait_cookie(LONG session, UQUAD cookie)
{
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT event;
    PTOS_POLLFD pollfd;
    LONG fd, result;

    request.events = CUIS_READY_MESSAGE;
    request.minimum = sizeof(PROBE_PACKET);
    fd = probe_arm(session,&request);
    if (fd < 0) return fd;
    pollfd = (PTOS_POLLFD){fd,PTOS_POLLIN,0};
    result = wait_syscall((1ULL << 32) | GEMDOS_FPOLL_TIME64,(uintptr_t)&pollfd,1,0xffffffffUL,0xffffffffUL,cookie);
    return result > 0 ? probe_commit(fd,request.generation,&pollfd,&event) : result;
}
int main(int argc, char **argv, char **envp)
{
    LONG session, peer, window, result;
    PROBE_PACKET packet;
    CUIS_PEER_STATE state;
    CUIS_ENDPOINT_METADATA metadata = { .fields = CUIS_META_LABEL, .label_length = 8 };
    ULONG i, expected;
    BOOL first;
    static const char label_a[] = "SCHED-A ", label_b[] = "SCHED-B ";
    (void)envp;
    CHECK(argc == 2);
    session = probe_message_session_open(); CHECK(session >= 0);
    if (argv[1][0] == 'n') {
        CHECK(probe_packet_wait(session,5) == CUIS_READY_TIMER); return 0;
    }
    first = argv[1][0] == 'a';
    memcpy(metadata.label,first ? label_a : label_b,8);
    CHECK(probe_call6(CUIS_ENDPOINT_PUBLISH,session,(uintptr_t)&metadata,0,0,0,0) == E_OK);
    do {
        result = probe_call6(CUIS_PEER_QUERY,session,(uintptr_t)(first ? label_b : label_a),
                            CUIS_PEER_BY_LABEL,(uintptr_t)&state,8,0);
        if (result == EFILNF) yield_peer();
    } while (result == EFILNF);
    CHECK(result == E_OK);
    peer = (LONG)state.endpoint;
    CHECK(peer >= 0 && peer != session);
    private_state = expected = first ? 0x12345678UL : 0x87654321UL;
    for (i = 0; i < 64; i++) {
        if (!first) CHECK(probe_packet_write(peer,session,i,2,3,4) == sizeof(packet));
        CHECK(wait_cookie(session,((UQUAD)expected << 32) | i) == CUIS_READY_MESSAGE);
        CHECK(private_state == expected && probe_session_open() == session);
        CHECK(probe_packet_read(session,&packet) == sizeof(packet));
        CHECK(packet.endpoint == peer && packet.word[0] == i && packet.word[1] == 2 && packet.word[2] == 3 && packet.word[3] == 4);
        if (first) CHECK(probe_packet_write(peer,session,i,2,3,4) == sizeof(packet));
    }
    window = probe_window_create_active(0,0,10,10); CHECK(window >= 0);
    if (first) {
        KBD_STATE keyboard;
        LONG key_fd;
        CHECK(probe_window_show(window) == E_OK);
        key_fd = probe_gemdos(GEMDOS_FOPEN32,(uintptr_t)KBD_PATH,0,0,0);
        CHECK(key_fd >= 0);
        CHECK(probe_gemdos(GEMDOS_FREAD32,key_fd,sizeof(keyboard),(uintptr_t)&keyboard,0) == sizeof(keyboard));
        CHECK(!keyboard.bytes[0] && !kbd_has_keys(&keyboard));
        CHECK(probe_packet_write(peer,session,65,0,0,0) == sizeof(packet));
        CHECK(probe_gemdos(GEMDOS_FREAD32,key_fd,sizeof(keyboard),(uintptr_t)&keyboard,0) == sizeof(keyboard));
        CHECK(keyboard.bytes[0] == KBD_CANCEL && !kbd_has_keys(&keyboard));
        CHECK(probe_gemdos(GEMDOS_FCLOSE32,key_fd,0,0,0) == E_OK);
        CHECK(probe_packet_write(peer,session,66,0,0,0) == sizeof(packet));
    } else {
        CHECK(probe_packet_wait(session,-1) == CUIS_READY_MESSAGE);
        CHECK(probe_packet_read(session,&packet) == sizeof(packet) && packet.word[0] == 65);
        CHECK(probe_window_show(window) == E_OK);
        CHECK(probe_packet_wait(session,-1) == CUIS_READY_MESSAGE);
        CHECK(probe_packet_read(session,&packet) == sizeof(packet) && packet.word[0] == 66);
    }
    CHECK(probe_window_destroy(window) == E_OK);
    if (first) CHECK(x32_exec_argument(0, argv[0], "n", 0) == 0);
    CHECK(probe_packet_wait(session,first ? 10 : 15) == CUIS_READY_TIMER);
    CHECK(private_state == expected);
    if (!first && argv[1][1] == '1') __asm__ volatile ("ud2");
    if (!first && argv[1][1] == '2') _Exit(77);
    return 0;
}
