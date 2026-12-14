#include "../x32_probe/exec.h"
/* AES4 launch and CH_EXIT through the normal GEM source API. */
#include <mint/basepage.h>
#include <stddef.h>
#include <gem.h>
#include "../elf_client.h"
#include <unistd.h>
#include "cuis.h"
#include "gem_exit.h"
#include "autoconf.h"
#define VERIFY(c) do { if (!(c)) return 0x8b00 | __LINE__; } while (0)
static int32_t process(uint32_t function, uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    register uint64_t ax __asm__("rax") = (1ULL << 32) | function;
    register uint64_t fourth __asm__("r10") = d;
    __asm__ volatile ("syscall" : "+a"(ax) : "D"(a),"S"(b),"d"(c),"r"(fourth)
        : "rcx","r11","memory","cc");
    return (int32_t)ax;
}
static short receive(short *message, unsigned long timeout, AESGLOBAL *global)
{
    return mt_evnt_multi_16(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,
                         message,timeout,NULL,NULL,NULL,NULL,NULL,NULL,global);
}
static int exit_message(short *message, short pid, short code)
{
    return message[0] == CH_EXIT && !message[1] && !message[2] && message[3] == pid &&
           message[4] == code && !message[5] && !message[6] && !message[7];
}
#define ORDER_READY 0x7e30
#define ORDER_GO 0x7e31
int gem_exit_order_child(int argc, char **argv)
{
    short parent = 0, id, message[8] = { ORDER_READY,0,0,0,0,0,0,0 };
    unsigned i, number = 0;
    VERIFY(argc == 3 && argv[1][0] == 'o' && !argv[1][1]);
    for (i = 0; argv[2][i]; i++) {
        VERIFY(argv[2][i] >= '0' && argv[2][i] <= '9' && number <= 3276);
        number = number*10 + argv[2][i]-'0';
    }
    VERIFY(number && number <= 32767); parent = (short)number;
    id = appl_init(); VERIFY(id > 0);
    message[1] = message[3] = id;
    VERIFY(appl_write_16(parent,sizeof(message),message));
    VERIFY(evnt_mesag_16(message) && message[0] == ORDER_GO && message[1] == parent);
    VERIFY(appl_exit());
    return 0x3456;
}
static int ordered_exit_checks(AESGLOBAL *global)
{
    char tail[16] = { 0,'o',' ' }, reverse[5], fast_tail[3] = { 1,'e',0 };
    unsigned number = (unsigned short)global->ap_id, used = 3, digits = 0;
    short first, second, peer, message[8], go[8] = { ORDER_GO,0,0,0,0,0,0,0 };
    do { reverse[digits++] = '0'+number%10; number /= 10; } while (number);
    while (digits) tail[used++] = reverse[--digits];
    tail[0] = used-1;
    first = mt_shel_write(SWM_LAUNCH,GEMAPP,CL_NORMAL,"APPS\\GEMCHILD.PRG",tail,global);
    VERIFY(first > 0 && receive(message,2000,global) == MU_MESAG && message[0] == ORDER_READY);
    peer = message[3];
    VERIFY(peer > 0 && message[1] == peer &&
           mt_appl_find((const char *)(uintptr_t)(0xfffe0000UL | (unsigned short)peer),global) == first);
    second = mt_shel_write(SWM_LAUNCH,GEMAPP,CL_NORMAL,"APPS\\GEMCHILD.PRG",fast_tail,global);
    VERIFY(second > 0 && second != first);
    /* Hold the first child alive until the second has completed. No timer
     * or scheduler ordering assumption decides which PROCESS exits first. */
    VERIFY(process(0x13a,second,0,0,0) == (int32_t)(((uint32_t)second << 16) | 0x78));
    go[1] = global->ap_id;
    VERIFY(mt_appl_write_16(peer,sizeof(go),go,global));
    VERIFY(process(0x13a,first,0,0,0) == (int32_t)(((uint32_t)first << 16) | 0x56));
    /* Both public completions are consumed before either notification read. */
    VERIFY(mt_appl_read_16(APR_NOWAIT,sizeof(message),message,global) && exit_message(message,second,0x5678));
    VERIFY(mt_appl_read_16(APR_NOWAIT,sizeof(message),message,global) && exit_message(message,first,0x3456));
    VERIFY(receive(message,0,global) == MU_TIMER);
    VERIFY(process(0x13a,first,1,0,0) == -33 && process(0x13a,second,1,0,0) == -33);
    {
        static const char marker[] = "x32 GEM reverse completion order and independent reaping: PASS\r\n";
        (void)write(1,marker,sizeof(marker)-1);
    }
    return 0;
}

static int socket_exit_checks(AESGLOBAL *sender)
{
    AESGLOBAL receiver = {0};
    struct AES_MESSAGE_INFO message;
    struct EVNT_MULTI_OPTS options = {.milliseconds = 2000};
    struct EVNT_MULTI_OUTPUT output;
    char tail[3] = {1,'e',0};
    uint8_t bytes[12];
    int32_t events;
    short pid;

    VERIFY(mt_appl_init(&receiver) > 0 && receiver.ap_id != sender->ap_id);
    VERIFY(mt_appl_read(NULL,0,&receiver) < 0);
    VERIFY(mt_appl_write(receiver.ap_id,0x10000,NULL,0,sender) == 0);
    pid = mt_shel_write(SWM_LAUNCH,GEMAPP,CL_NORMAL,"APPS\\GEMCHILD.PRG",tail,&receiver);
    VERIFY(pid > 0 && process(0x13a,pid,0,0,0) == (int32_t)(((uint32_t)pid << 16) | 0x78));
    VERIFY(mt_appl_write(receiver.ap_id,0x10001,NULL,0,sender) == 0);
    events = mt_evnt_multi(MU_MESAG | MU_TIMER,&options,&output,&receiver);
    if (events < 0) return 0x8c00 | (-events & 255);
    if (!(events & MU_MESAG)) return 0x8d00 | events;
    VERIFY(output.message.name == 0x10000 && output.message.sender == sender->ap_id);
    VERIFY(mt_appl_read(NULL,0,&receiver) == 0);
    VERIFY(mt_evnt_mesag(&message,&receiver) == MU_MESAG && message.name == CH_EXIT &&
           message.sender == 0 && message.size == sizeof(bytes));
    VERIFY(mt_appl_read(bytes,sizeof(bytes),&receiver) == sizeof(bytes));
    VERIFY(((bytes[2] << 8) | bytes[3]) == pid && bytes[4] == 0x56 && bytes[5] == 0x78);
    VERIFY(mt_evnt_mesag(&message,&receiver) == MU_MESAG && message.name == 0x10001 &&
           message.sender == sender->ap_id);
    VERIFY(mt_appl_read(NULL,0,&receiver) == 0 && mt_appl_read(NULL,0,&receiver) < 0);
    VERIFY(process(0x13a,pid,1,0,0) == -33 && mt_appl_exit(&receiver));
    return 0;
}

int gem_exit_checks(AESGLOBAL *global)
{
    char tail[3] = { 1,'n',0 };
    static const char accessory_tail[] = { 2,'c','a',0 };
    short message[8], pid, earlier, a, b, c, d;
    unsigned i;
    static const char roles[] = { 'n','e','f','t' };
    static const short results[] = { 0x1234,0x5678,0x0400,-1 };
    static const unsigned short waited[] = { 0x34,0x78,0x0400,0xff };
    VERIFY(appl_getinfo(AES_MESSAGE,&a,&b,&c,&d) == 1 && (a & 0x20) && !b && !c && !d);
    VERIFY(!shel_write(SWM_LAUNCH,0,2,"APPS\\GEMCHILD.PRG",tail));
    VERIFY(!shel_write(SWM_LAUNCH,0,CL_NORMAL,"APPS\\ABSENT.TOS",tail));
    /* GEM.TOS calls appl_init() from a preinitializer for this argument. */
    pid = shel_write(SWM_LAUNCHACC,GEMAPP,CL_NORMAL,"APPS\\GEMSHELL.TOS",accessory_tail);
    VERIFY(pid > 0 && (receive(message,2000,global) & MU_MESAG) && exit_message(message,pid,37));
    VERIFY(process(0x13a,pid,1,0,0) == (int32_t)(((uint32_t)pid << 16) | 37));
    for (i = 0; i < sizeof(roles); i++) {
        tail[1] = roles[i];
        /* Mode 0 infers GEM from the extension; wisgr is ignored. */
        pid = i ? mt_shel_write(SWM_LAUNCH,99,CL_NORMAL,"APPS\\GEMCHILD.APP",tail,global) :
                  shel_write(SWM_LAUNCH,0,CL_NORMAL,"APPS\\GEMCHILD.PRG",tail);
        VERIFY(pid > 0 && pid != process(0x10b,0,0,0,0));
        VERIFY((receive(message,2000,global) & MU_MESAG) && exit_message(message,pid,results[i]));
        /* CH_EXIT does not consume the independent public PROCESS zombie. */
        VERIFY(process(0x13a,pid,1,0,0) == (int32_t)(((uint32_t)pid << 16) | waited[i]));
        VERIFY(process(0x13a,pid,1,0,0) == -33); /* One public reap. */
        VERIFY(receive(message,0,global) == MU_TIMER); /* Exactly one notification. */
    }
    tail[1] = 'n';
    /* An ordinary Pexec child is not observed or reaped by libaes. */
    pid = (short)x32_exec_argument(100, "APPS\\GEMCHILD.PRG", tail + 1, 0);
    VERIFY(pid > 0 && pid != process(0x10b,0,0,0,0));
    VERIFY(receive(message,20,global) == MU_TIMER);
    VERIFY(process(0x13a,pid,0,0,0) == (int32_t)(((uint32_t)pid << 16) | 0x34));
    /* The opposite order retains full normal words and fault encoding too. */
    for (i = 0; i < sizeof(roles); i++) {
        tail[1] = roles[i];
        pid = shel_write(SWM_LAUNCH,0,CL_NORMAL,"APPS\\GEMCHILD.PRG",tail);
        VERIFY(pid > 0 && process(0x13a,pid,0,0,0) == (int32_t)(((uint32_t)pid << 16) | waited[i]));
        VERIFY(process(0x13a,pid,1,0,0) == -33);
        VERIFY(mt_appl_read_16(-1,sizeof(message),message,global) == 1 && exit_message(message,pid,results[i]));
        VERIFY(receive(message,0,global) == MU_TIMER);
    }
    tail[1] = 'n';
    /* A fixed ET_EXEC without relocation tables must keep its link address. */
    pid = shel_write(SWM_LAUNCH,0,CL_NORMAL,"APPS\\FIXED.PRG",tail);
    VERIFY(pid > 0 && (receive(message,2000,global) & MU_MESAG) && exit_message(message,pid,0x2468));
    VERIFY(process(0x13a,pid,1,0,0) == (int32_t)(((uint32_t)pid << 16) | 0x68));
    /* The same fixed executable can run without an AES session as text. */
    pid = shel_write(SWM_LAUNCH,TOSAPP,CL_NORMAL,"APPS\\FIXED.TOS",tail);
    VERIFY(pid > 0 && (receive(message,2000,global) & MU_MESAG) && exit_message(message,pid,0x2468));
    VERIFY(process(0x13a,pid,1,0,0) == (int32_t)(((uint32_t)pid << 16) | 0x68));
    /* Completion/reaping of A before launching B must preserve exit FIFO. */
    tail[1] = 'e';
    earlier = shel_write(SWM_LAUNCH,0,CL_NORMAL,"APPS\\GEMCHILD.PRG",tail);
    VERIFY(earlier > 0 && process(0x13a,earlier,0,0,0) == (int32_t)(((uint32_t)earlier << 16) | 0x78));
    tail[1] = 'n';
    pid = shel_write(SWM_LAUNCH,0,CL_NORMAL,"APPS\\GEMCHILD.PRG",tail);
    VERIFY(pid > 0 && process(0x13a,pid,0,0,0) == (int32_t)(((uint32_t)pid << 16) | 0x34));
    VERIFY(mt_appl_read_16(-1,sizeof(message),message,global) == 1 && exit_message(message,earlier,0x5678));
    VERIFY(mt_appl_read_16(-1,sizeof(message),message,global) == 1 && exit_message(message,pid,0x1234));
    VERIFY(receive(message,0,global) == MU_TIMER);
    VERIFY(ordered_exit_checks(global) == 0);
    return socket_exit_checks(global);
}
