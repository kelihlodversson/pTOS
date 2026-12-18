#include "../x32_probe/exec.h"
#include "autoconf.h"
/* Standard GEM source calls, with raw process/queue probes kept test-only. */
#include <gem.h>
#include "cuis.h"
#include "gemerror.h"
#include "../elf_client.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "gem_shell.h"
#include "gem_buffer.h"
#include "gem_metadata.h"
#include "gem_launch.h"
#include "gem_exit.h"
#include "gem_chain.h"
#include "gem_argv.h"
#include "gem_lifecycle.h"
#include "gem_explicit.h"
#include "process_identity.h"
#include "../../lib/aes/app_context.h"
#define GEM_TEST_CHECK(c) do { if (!(c)) return 0x7000 | __LINE__; } while (0)
static LONG raw(ULONG cls, ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f)
{
    register UQUAD ax __asm__("rax") = ((UQUAD)cls << 32) | fn;
    register UQUAD fourth __asm__("r10") = d, fifth __asm__("r8") = e, sixth __asm__("r9") = f;
    __asm__ volatile ("syscall" : "+a"(ax) : "D"(a), "S"(b), "d"(c), "r"(fourth), "r"(fifth), "r"(sixth)
        : "rcx", "r11", "memory", "cc");
    return (LONG)ax;
}
#define PROC(fn,a,b,c,d) raw(1,fn,a,b,c,d,0,0)
#include "native_probe.h"
#include "cuis_poll.h"
#include "fpoll_abi.h"
#include "fpipe.h"
#include "native_fd_abi.h"
#include "pclone.h"
#include "threadcalls.h"
#include "wait_admission_test.h"

typedef enum { PEER_FOREIGN, PEER_ARM, PEER_REPLACE } ENDPOINT_ACTION;
typedef struct {
    LONG fd;
    ENDPOINT_ACTION action;
    UQUAD generation;
#if CONF_WITH_CUIS_WAIT_TEST
    LONG poller;
#endif
} ENDPOINT_PEER;

#if CONF_WITH_CUIS_WAIT_TEST
static int endpoint_poll_admitted(LONG tid)
{
    ULONG start = (ULONG)PROC(0x154,10,0x4ba,0,0); /* Ssystem(S_GETLVAL, hz_200) */
    LONG state;

    /* Before the peer exits or the poll fails, the parent's sole eligible
     * blocked operation is Fpoll_time64, after pinning its input bindings. */
    do {
        state = PROC(GEMDOS_PCLONE,tid,KSCHED_TEST_WAIT_ADMISSION,0,0);
        if (state)
            return state == 1;
        PROC(0xff,0,0,0,0); /* Syield */
    } while ((ULONG)((ULONG)PROC(0x154,10,0x4ba,0,0) - start) < 200);
    return 0;
}
#endif

static void endpoint_peer(void *arg)
{
    ENDPOINT_PEER *peer = arg;
    LONG status;

    if (peer->action == PEER_ARM) {
        CUIS_POLL_REQUEST request = {0};
        request.size = sizeof(request);
        request.events = CUIS_READY_MESSAGE;
        request.minimum = 1;
        status = PROC(0x104,peer->fd,(uintptr_t)&request,CUIS_FD_ARM,0);
        peer->generation = request.generation;
#if CONF_WITH_CUIS_WAIT_TEST
    } else if (peer->action == PEER_REPLACE) {
        status = (endpoint_poll_admitted(peer->poller) &&
                  PROC(0x3e,peer->fd,0,0,0) == 0 &&
                  PROC(0x45,1,0,0,0) == peer->fd) ? 0 : 1;
#endif
    } else {
        CUIS_POLL_RESULT record;
        PTOS_POLLFD fd = {peer->fd,PTOS_POLLIN,0};
        status = (PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)&fd,1,0,0) == 1 && fd.revents == PTOS_POLLERR &&
            PROC(0x3f,peer->fd,sizeof(record),(uintptr_t)&record,0) == EACCDN &&
            PROC(0x104,peer->fd,(uintptr_t)&peer->generation,CUIS_FD_DISARM,0) == EACCDN) ? 0 : 1;
    }
    PROC(0x4c,status ? 1 : 0,0,0,0);
}

static int endpoint_peer_checks(LONG fd, UQUAD generation, ENDPOINT_ACTION action)
{
    struct ptos_clone_args args = {0};
    uintptr_t stack = PROC(0x48,8192,0,0,0);
    ENDPOINT_PEER peer = {.fd=fd, .action=action, .generation=generation};
    LONG tid = 0, result;
    ULONG status = 1;

    GEM_TEST_CHECK((LONG)stack > 0);
#if CONF_WITH_CUIS_WAIT_TEST
    if (action == PEER_REPLACE) {
        peer.poller = PROC(GEMDOS_PCLONE,0,KSCHED_TEST_WAIT_ADMISSION,0,0);
        GEM_TEST_CHECK(peer.poller > 0);
    }
#endif
    args.flags = CLONE_VM | CLONE_SAME_PROCESS;
    args.entry = endpoint_peer; args.argument = &peer;
    args.stack_base = (void *)stack; args.stack_size = 8192;
    args.child_tid = &tid;
    result = PROC(GEMDOS_PCLONE,(uintptr_t)&args,sizeof(args),0,0);
    GEM_TEST_CHECK(result > 0 && tid > 0);
#if CONF_WITH_CUIS_WAIT_TEST
    if (action == PEER_REPLACE) {
        PTOS_POLLFD pollfd = {fd,PTOS_POLLIN,0};

        /* Give the sibling a turn before Fpoll_time64 publishes its wait. */
        PROC(0xff,0,0,0,0); /* Syield */
        GEM_TEST_CHECK(PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)&pollfd,1,0,2000) == 1 &&
                       pollfd.revents == PTOS_POLLNVAL);
    }
#endif
    GEM_TEST_CHECK(PROC(GEMDOS_PTHJOIN,tid,(uintptr_t)&status,0,0) == 0);
    GEM_TEST_CHECK(PROC(0x49,stack,0,0,0) == 0 && status == 0 && peer.generation);
    return 0;
}

static int endpoint_poll_checks(LONG primary, LONG extra)
{
    LONG fd = raw(CUIS_SERVICE_CLASS,CUIS_ENDPOINT_FD,primary,CUIS_FD_ACQUIRE,0,0,0,0);
    LONG other = raw(CUIS_SERVICE_CLASS,CUIS_ENDPOINT_FD,extra,CUIS_FD_ACQUIRE,0,0,0,0);
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT record;
    PTOS_POLLFD pollfds[3];
    UWORD datime[2] = {0x1234,0x5678};
    UQUAD stale;
    BYTE input[] = {1,2,3}, output[3];
    static const char marker[] = "native x32 CUIS descriptor ARM/poll/COMMIT/retirement: PASS\r\n";
#if CONF_WITH_CUIS_WAIT_TEST
    static const char replaced[] = "native x32 CUIS admitted poll rejects replaced descriptor: PASS\r\n";
#endif

    GEM_TEST_CHECK(fd >= 0 && other >= 0 && fd != other && probe_message_fd(extra) >= 0);
    /* The former byte transfers are reserved in the CUIS dispatch and ioctl tables. */
    GEM_TEST_CHECK(probe_call(30,extra) == EINVFN && probe_call(31,extra) == EINVFN &&
                   PROC(GEMDOS_FCNTL32,other,0,0x4354,0) == EINVFN);
    GEM_TEST_CHECK(PROC(0x57,(uintptr_t)datime,other,0,0) == EINVFN &&
                   datime[0] == 0x1234 && datime[1] == 0x5678);
    GEM_TEST_CHECK(PROC(0x45,other,0,0,0) < 0 && PROC(0x46,0,other,0,0) < 0);

    request.size = sizeof(request);
    request.events = CUIS_READY_MESSAGE | CUIS_READY_TIMER;
    request.minimum = sizeof(input);
    request.milliseconds = 1000;
    request.session = (ULONG)primary + 1;
    GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&request,CUIS_FD_ARM,0) == EIHNDL);
    request.session = (ULONG)extra + 1;
    GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&request,CUIS_FD_ARM,0) == 0);
    GEM_TEST_CHECK(request.generation && request.binding && !request.initial_events);
    {
        int error = endpoint_peer_checks(other,request.generation,PEER_FOREIGN);
        if (error) return error;
    }
    GEM_TEST_CHECK(PROC(0x3f,other,sizeof(record),(uintptr_t)&record,0) == EAGAIN);
    stale = request.generation + 1;
    GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&stale,CUIS_FD_DISARM,0) == 0);

    pollfds[0] = (PTOS_POLLFD){other,PTOS_POLLIN,0};
    pollfds[1] = pollfds[0];
    pollfds[2] = (PTOS_POLLFD){fd,PTOS_POLLIN,0};
    GEM_TEST_CHECK(PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)pollfds,3,0,0) == 0);
    GEM_TEST_CHECK(probe_message_write(primary,extra,input,sizeof(input)) == sizeof(input));
    GEM_TEST_CHECK(PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)pollfds,3,0,0) == 2);
    GEM_TEST_CHECK(pollfds[0].revents == PTOS_POLLIN && pollfds[1].revents == PTOS_POLLIN && !pollfds[2].revents);
    {
        PTOS_BOUND_POLLFD mixed[] = { { pollfds[0], request.binding }, { pollfds[1], 0 },
                                     { pollfds[2], request.binding } };
        GEM_TEST_CHECK(PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)mixed,PTOS_POLL_BINDINGS | 3U,0,0) == 3 &&
                       mixed[0].pollfd.revents == PTOS_POLLIN && mixed[1].pollfd.revents == PTOS_POLLIN &&
                       mixed[2].pollfd.revents == PTOS_POLLNVAL);
    }
    GEM_TEST_CHECK(PROC(0x3f,other,sizeof(record)-1,(uintptr_t)&record,0) < 0);
    GEM_TEST_CHECK(PROC(0x3f,other,sizeof(record),1,0) < 0);
    GEM_TEST_CHECK(PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)pollfds,3,0,0) == 2);
    GEM_TEST_CHECK(PROC(0x3f,other,sizeof(record),(uintptr_t)&record,0) == sizeof(record));
    GEM_TEST_CHECK(record.generation == request.generation && (record.events & CUIS_READY_MESSAGE) && !record.reserved_key && !record.clicks);
    GEM_TEST_CHECK(PROC(0x3f,other,sizeof(record),(uintptr_t)&record,0) == EAGAIN);
    {
        PTOS_SOCKET_RECORD head = {0};

        GEM_TEST_CHECK(probe_message_read(extra,output,sizeof(output),&head,PTOS_MSG_PEEK) == sizeof(output) &&
                       (head.serial_low || head.serial_high) && !memcmp(input,output,sizeof(input)));
        GEM_TEST_CHECK(probe_message_read(extra,(void *)1,sizeof(output),&head,0) == EIMBA);
        GEM_TEST_CHECK(probe_message_read(extra,output,sizeof(output),&head,0) == sizeof(output) &&
                       !memcmp(input,output,sizeof(input)));
        GEM_TEST_CHECK(probe_message_write(primary,extra,input,sizeof(input)) == sizeof(input));
        GEM_TEST_CHECK(probe_message_read(extra,output,sizeof(output),&head,0) == EAGAIN);
        head = (PTOS_SOCKET_RECORD){0};
        GEM_TEST_CHECK(probe_message_read(extra,output,sizeof(output),&head,0) == sizeof(output) &&
                       !memcmp(input,output,sizeof(input)));
    }

    /* A stopped THREAD's uncommitted interest cannot stick to its PROCESS. */
    {
        int error = endpoint_peer_checks(other,0,PEER_ARM);
        if (error) return error;
    }

    request.generation = request.initial_events = 0;
    request.events = CUIS_READY_TIMER;
    request.milliseconds = 0xffffffffUL;
    GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&request,CUIS_FD_ARM,0) == 0 && !request.initial_events);
    GEM_TEST_CHECK(PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)pollfds,1,0,0) == 0);
    GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&request.generation,CUIS_FD_DISARM,0) == 0);

    {
        CUIS_POLL_REQUEST64 wide = {0};
        wide.request.size = sizeof(wide);
        wide.request.events = CUIS_READY_TIMER;
        wide.request.flags = CUIS_POLL_ABSOLUTE_TIMER;
        wide.milliseconds = 0x100000005ULL;
        GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&wide.timer_start,CUIS_FD_CLOCK64,0) == 0);
        GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&wide,CUIS_FD_ARM64,0) == 0 && !wide.request.initial_events);
        GEM_TEST_CHECK(PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)pollfds,1,0,0) == 0);
        GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&wide.request.generation,CUIS_FD_DISARM,0) == 0);
        wide.request.generation = 0;
        wide.timer_start -= wide.milliseconds / 5 + 2;
        GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&wide,CUIS_FD_ARM64,0) == 0 &&
                       wide.request.initial_events == CUIS_READY_TIMER);
        GEM_TEST_CHECK(PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)pollfds,1,0,0) == 1);
        GEM_TEST_CHECK(PROC(0x3f,other,sizeof(record),(uintptr_t)&record,0) == sizeof(record) &&
                       record.generation == wide.request.generation && record.events == CUIS_READY_TIMER);
    }

    request.generation = request.initial_events = 0;
    request.events = CUIS_READY_TIMER;
    request.milliseconds = 15;
    GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&request,CUIS_FD_ARM,0) == 0);
    GEM_TEST_CHECK(PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)pollfds,1,0xffffffffUL,0xffffffffUL) == 1);
    GEM_TEST_CHECK(PROC(0x3f,other,sizeof(record),(uintptr_t)&record,0) == sizeof(record) &&
                   record.generation == request.generation && record.events == CUIS_READY_TIMER);

#if CONF_WITH_CUIS_WAIT_TEST
    /* A sibling invalidates this pinned binding and reuses its number while
     * the registering THREAD is blocked in Fpoll_time64. */
    request.generation = request.initial_events = 0;
    request.events = CUIS_READY_MESSAGE;
    GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&request,CUIS_FD_ARM,0) == 0);
    {
        int error = endpoint_peer_checks(other,request.generation,PEER_REPLACE);
        PTOS_BOUND_POLLFD superseded = { { other, PTOS_POLLIN, 0 }, request.binding };
        if (error) return error;
        /* An indefinite poll starting after reuse must reject the old binding. */
        GEM_TEST_CHECK(PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)&superseded,PTOS_POLL_BINDINGS | 1U,
                           0xffffffffUL,0xffffffffUL) == 1 && superseded.pollfd.revents == PTOS_POLLNVAL);
    }
    write(1,replaced,sizeof(replaced)-1);
#endif
    GEM_TEST_CHECK(raw(CUIS_SERVICE_CLASS,CUIS_ENDPOINT_FD,extra,CUIS_FD_RELEASE,0,0,0,0) == 0);
    GEM_TEST_CHECK(PROC(0x3e,other,0,0,0) == 0);

    /* Both ready bits must survive one COMMIT. */
    other = raw(CUIS_SERVICE_CLASS,CUIS_ENDPOINT_FD,extra,CUIS_FD_ACQUIRE,0,0,0,0);
    GEM_TEST_CHECK(other >= 0);
    request.generation = request.initial_events = 0;
    request.events = CUIS_READY_MESSAGE | CUIS_READY_TIMER;
    request.milliseconds = 0;
    GEM_TEST_CHECK(probe_message_write(primary,extra,input,sizeof(input)) == sizeof(input));
    {
        CUIS_POLL_REQUEST primary_timer = {0};
        CUIS_POLL_COMMIT commit;

        primary_timer.size = sizeof(primary_timer);
        primary_timer.events = CUIS_READY_TIMER;
        GEM_TEST_CHECK(PROC(0x104,fd,(uintptr_t)&primary_timer,CUIS_FD_ARM,0) == 0);
        GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&request,CUIS_FD_ARM,0) == 0 &&
                       request.initial_events == request.events);
        commit.generation = primary_timer.generation;
        commit.output = (uintptr_t)&record;
        record.events = 0;
        GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&commit,CUIS_FD_COMMIT,0) == EACCDN && !record.events);
        GEM_TEST_CHECK(PROC(0x104,fd,(uintptr_t)&commit,CUIS_FD_COMMIT,0) == sizeof(record) &&
                       record.events == CUIS_READY_TIMER && record.generation == primary_timer.generation);
        commit.generation = request.generation;
        commit.output = 1;
        GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&commit,CUIS_FD_COMMIT,0) == EIMBA);
        commit.output = (uintptr_t)&record;
        GEM_TEST_CHECK(PROC(0x104,other,(uintptr_t)&commit,CUIS_FD_COMMIT,0) == sizeof(record) &&
                       record.events == request.events && record.generation == request.generation);
    }
    GEM_TEST_CHECK(probe_message_read(extra,output,sizeof(output),&(PTOS_SOCKET_RECORD){0},0) == sizeof(output));
    write(1,marker,sizeof(marker)-1);
    return 0;
}
/* Public native GUI endpoint operations in one real PROCESS/address space. */
static int two_client_identity(short *idp, LONG pid)
{
    short id=*idp;
    LONG primary, extra, peer, after, seen=0;
    PTOS_SOCKET_RECORD message = {0};
    PROCESS_IDENTITY process={0,0,0,0}, again={0,0,0,0};
    CUIS_PEER_STATE a,b;
    CUIS_ENTRY_STATE entry;
    WORD data[8]={700,32766,0,123,456,0,0,0}, out[8];
    static const char desk_entry[] = "Second client";
    const CUIS_ENDPOINT_METADATA metadata = {
        .fields = CUIS_META_LABEL | CUIS_META_TAG, .tag = APP_APPLICATION,
        .label_length = 8, .label = "SECOND  "
    };
    short type,found,mode=APP_FIRST; char name[9]; int visits=0;
    primary=raw(CUIS_SERVICE_CLASS,CUIS_SESSION_START,0,0,0,0,0,0);
    GEM_TEST_CHECK(raw(CUIS_SERVICE_CLASS,CUIS_SESSION_START,CUIS_SESSION_NEW,4,0,0,0,0)==EIMBA);
    {
        const ULONG limit = 65536;
        LONG *descriptors = malloc(limit * sizeof(*descriptors));
        ULONG count = 0, ticks;
        LONG fd = 0, session;

        GEM_TEST_CHECK(descriptors);
        while (count < limit) {
            fd = PROC(GEMDOS_FDUP32,1,0,0,0);
            if (fd < 0)
                break;
            descriptors[count++] = fd;
            if (fd == (LONG)limit - 1)
                break;
        }
        GEM_TEST_CHECK(fd == (LONG)limit - 1 && PROC(0x45,1,0,0,0) == ENHNDL);
        session = raw(CUIS_SERVICE_CLASS,CUIS_SESSION_START,CUIS_SESSION_NEW,(uintptr_t)&metadata,0,0,0,0);
        GEM_TEST_CHECK(session >= 0);
        fd = raw(CUIS_SERVICE_CLASS,CUIS_ENDPOINT_FD,session,CUIS_FD_ACQUIRE,0,0,0,0);
        GEM_TEST_CHECK(fd >= (LONG)limit && PROC(GEMDOS_FCNTL32,fd,(uintptr_t)&ticks,CUIS_FD_CLOCK,0) == E_OK);
        GEM_TEST_CHECK(raw(CUIS_SERVICE_CLASS,CUIS_ENDPOINT_FD,session,CUIS_FD_RELEASE,0,0,0,0) == E_OK);
        GEM_TEST_CHECK(raw(CUIS_SERVICE_CLASS,CUIS_SESSION_END,session,0,0,0,0,0) == E_OK);
        while (count) GEM_TEST_CHECK(PROC(GEMDOS_FCLOSE32,descriptors[--count],0,0,0) == E_OK);
        free(descriptors);
        GEM_TEST_CHECK(appl_find("SECOND") == -1);
    }
    extra=raw(CUIS_SERVICE_CLASS,CUIS_SESSION_START,CUIS_SESSION_NEW,(uintptr_t)&metadata,0,0,0,0);
    GEM_TEST_CHECK(primary>=0 && extra>primary);
    {
        int status = endpoint_poll_checks(primary,extra);
        if (status) return status;
    }
    GEM_TEST_CHECK(PROC(0x154,(WORD)-8,(uintptr_t)&process,sizeof(process),0)==0 && process.pid==pid);
    GEM_TEST_CHECK(raw(CUIS_SERVICE_CLASS,CUIS_PEER_QUERY,primary,primary,CUIS_PEER_BY_ENDPOINT,(uintptr_t)&a,0,0)==E_OK);
    GEM_TEST_CHECK(raw(CUIS_SERVICE_CLASS,CUIS_PEER_QUERY,extra,extra,CUIS_PEER_BY_ENDPOINT,(uintptr_t)&b,0,0)==E_OK);
    GEM_TEST_CHECK(a.client_id==(ULONG)id && b.client_id!=a.client_id &&
                   a.process_low==b.process_low && a.process_high==b.process_high &&
                   a.process_low==process.number_low && a.process_high==process.number_high &&
                   b.tag==APP_APPLICATION && b.label_length==8 && !memcmp(b.label,metadata.label,8));
    for(after=-1;;after=peer) {
        CUIS_PEER_STATE entry;
        LONG result=raw(CUIS_SERVICE_CLASS,CUIS_PEER_QUERY,primary,(QUAD)after,CUIS_PEER_AFTER,(uintptr_t)&entry,0,0);

        if(result==EFILNF) break;
        GEM_TEST_CHECK(result==E_OK);
        peer=(LONG)entry.endpoint;
        if(peer==primary) seen|=1;
        if(peer==extra) seen|=2;
    }
    GEM_TEST_CHECK(seen==3 && appl_find((const char *)(uintptr_t)(0xffff0000UL|(UWORD)pid))==id);
    GEM_TEST_CHECK(appl_find("SECOND")== (short)b.client_id);
    while(appl_search(mode,name,&type,&found)) {
        mode=APP_NEXT; GEM_TEST_CHECK(++visits<=32767);
        if(found==id) seen|=4;
        if(found==(short)b.client_id) seen|=8;
    }
    GEM_TEST_CHECK(seen==15);
    GEM_TEST_CHECK(raw(CUIS_SERVICE_CLASS,CUIS_ENTRY_PUBLISH,extra,1,0,
                       (uintptr_t)desk_entry,sizeof(desk_entry),0)==0);
    GEM_TEST_CHECK(raw(CUIS_SERVICE_CLASS,CUIS_ENTRY_INFO,primary,0,0,(uintptr_t)&entry,0,0)==E_OK &&
                   entry.owner==(ULONG)extra && entry.bytes==sizeof(desk_entry) &&
                   !memcmp(entry.data,desk_entry,sizeof(desk_entry)));
    GEM_TEST_CHECK(appl_write_16((short)b.client_id,16,data)==1 && data[1]==32766);
    GEM_TEST_CHECK(probe_message_read(extra,out,16,&message,0)==16 &&
                   message.sender==id && out[1]==32766 && out[3]==123 && out[4]==456);
    GEM_TEST_CHECK(probe_message_write(extra,primary,data,16)==16);
    message = (PTOS_SOCKET_RECORD){0};
    GEM_TEST_CHECK(probe_message_read(primary,out,16,&message,0)==16 &&
                   message.sender==(LONG)b.client_id && out[3]==123);
    /* Queue another record before sender retirement. It keeps its identity. */
    GEM_TEST_CHECK(probe_message_write(extra,primary,data,16)==16);
    {
        LONG fd = raw(CUIS_SERVICE_CLASS,CUIS_ENDPOINT_FD,extra,CUIS_FD_ACQUIRE,0,0,0,0);
        PTOS_POLLFD pollfd = {fd,PTOS_POLLIN,0};
        GEM_TEST_CHECK(fd >= 0 && raw(CUIS_SERVICE_CLASS,CUIS_SESSION_END,extra,0,0,0,0,0) == 0);
        GEM_TEST_CHECK(PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)&pollfd,1,0,0) == 1 && pollfd.revents == PTOS_POLLHUP);
        GEM_TEST_CHECK(PROC(0x3e,fd,0,0,0) == 0);
        GEM_TEST_CHECK(raw(CUIS_SERVICE_CLASS,CUIS_SESSION_QUERY,primary,0,0,0,0,0) == 0);
        GEM_TEST_CHECK(appl_find("SECOND")==-1 &&
                       raw(CUIS_SERVICE_CLASS,CUIS_ENTRY_INFO,primary,0,0,(uintptr_t)&entry,0,0)==EFILNF);
    }
    message = (PTOS_SOCKET_RECORD){0};
    GEM_TEST_CHECK(probe_message_read(primary,out,16,&message,0)==16 &&
                   message.sender==(LONG)b.client_id && out[3]==123);
    GEM_TEST_CHECK(raw(CUIS_SERVICE_CLASS,CUIS_PEER_QUERY,primary,extra,CUIS_PEER_BY_ENDPOINT,(uintptr_t)&b,0,0)==EFILNF);
    GEM_TEST_CHECK(appl_find("SECOND")==-1);
    GEM_TEST_CHECK(PROC(0x154,(WORD)-8,(uintptr_t)&again,sizeof(again),0)==0 &&
                   again.pid==process.pid && again.number_low==process.number_low && again.number_high==process.number_high);
    GEM_TEST_CHECK(appl_find((const char *)(uintptr_t)(0xffff0000UL|(UWORD)pid))==id && appl_yield()==1);
    /* Exercise the opposite retirement order: explicit survives default. */
    extra=raw(CUIS_SERVICE_CLASS,CUIS_SESSION_START,CUIS_SESSION_NEW,0,0,0,0,0);
    GEM_TEST_CHECK(extra>primary && appl_exit()==1);
    peer=raw(CUIS_SERVICE_CLASS,CUIS_SESSION_START,0,0,0,0,0,0);
    GEM_TEST_CHECK(peer>extra && raw(CUIS_SERVICE_CLASS,CUIS_SESSION_QUERY,extra,0,0,0,0,0)==0);
    GEM_TEST_CHECK(raw(CUIS_SERVICE_CLASS,CUIS_SESSION_END,peer,0,0,0,0,0)==0 &&
                   raw(CUIS_SERVICE_CLASS,CUIS_SESSION_END,extra,0,0,0,0,0)==0);
    *idp=appl_init(); GEM_TEST_CHECK(*idp>id);
    { static const char text[]="native same-PROCESS two-client identity/routing/retirement: verified\r\n";
      (void)PROC(0x40,1,sizeof(text)-1,(uintptr_t)text,0); }
    return 0;
}

/* Explicit aliases share a context. A separate initialization owns a new
 * AES identity and receive queue even in the same PROCESS. */
static int context_checks(void)
{
    AESGLOBAL first = { 0 }, alias = { 0 }, second = { 0 };
    struct EVNT_MULTI_OPTS options = {0};
    struct EVNT_MULTI_OUTPUT output;
    struct AES_MESSAGE_INFO message;
    PTOS_POLLFD pipe_ready;
    LONG pipe_fd[2];
    static UBYTE bytes[4353], received[4353];
    ULONG i;
    OBJECT *trees[1] = { NULL };
    void *context;
    LONG session;
    short id;
    first.ap_private = 123;
    id = mt_appl_init(&first);
    GEM_TEST_CHECK(id > 0 && first.ap_3resv && first.ap_private == 123);
    context = first.ap_3resv;
    session = ((AES_APP_CONTEXT *)context)->session;
    alias.ap_3resv = context;
    alias.ap_private = 456;
    alias.ap_ptree = trees;
    alias.ap_rsclen = 17;
    GEM_TEST_CHECK(mt_appl_init(&alias) == id && alias.ap_3resv == context);
    GEM_TEST_CHECK(alias.ap_private == 456 && alias.ap_ptree == trees && alias.ap_rsclen == 17);
    GEM_TEST_CHECK(!first.ap_ptree && !first.ap_rsclen);
    GEM_TEST_CHECK(mt_appl_init(&second) > 0 && second.ap_id != id && second.ap_3resv && second.ap_3resv != context);
    GEM_TEST_CHECK(((AES_APP_CONTEXT *)second.ap_3resv)->session != session);
    {
        const ULONG capacity = PTOS_AES_PACKET_MAX - PTOS_AES_HEADER_SIZE, extent = INT16_MAX;
        UBYTE *large = malloc(capacity + extent), *slice;

        GEM_TEST_CHECK(large);
        slice = large + capacity;
        for (i = 0; i < capacity; i++) large[i] = i % 251;
        GEM_TEST_CHECK(mt_appl_write_16(second.ap_id,7,large,&first));
        GEM_TEST_CHECK(!mt_appl_read_16(APR_NOWAIT,16,slice,&second));
        GEM_TEST_CHECK(mt_appl_write(second.ap_id,123,large,capacity,&first) == E_OK);
        GEM_TEST_CHECK(!mt_appl_read_16(APR_NOWAIT,16,slice,&second));
        GEM_TEST_CHECK(mt_appl_write_16(second.ap_id,9,large + 7,&first));
        GEM_TEST_CHECK(mt_appl_read_16(APR_NOWAIT,16,slice,&second) && !memcmp(slice,large,16));

        GEM_TEST_CHECK(mt_appl_write_16(second.ap_id,extent,large,&first));
        GEM_TEST_CHECK(mt_appl_read_16(APR_NOWAIT,1,slice,&second) && slice[0] == large[0]);
        for (i = 0; i < 2; i++) {
            GEM_TEST_CHECK(mt_appl_write_16(second.ap_id,extent,large,&first));
            GEM_TEST_CHECK(mt_appl_read_16(APR_NOWAIT,extent,slice,&second) &&
                !memcmp(slice,large + 1,extent - 1) && slice[extent - 1] == large[0]);
        }
        GEM_TEST_CHECK(mt_appl_read_16(APR_NOWAIT,extent - 1,slice,&second) && !memcmp(slice,large + 1,extent - 1));
        free(large);
    }
    {
        LONG fd = ((AES_APP_CONTEXT *)second.ap_3resv)->message_fd;
        LONG capacity = 4096, length = sizeof(capacity);

        GEM_TEST_CHECK(raw(1,GEMDOS_FSETSOCKOPT32,fd,PTOS_SOL_SOCKET,PTOS_SO_RCVBUF,
                           (uintptr_t)&capacity,sizeof(capacity),0) == EOPNOTSUPP);
        GEM_TEST_CHECK(raw(1,GEMDOS_FGETSOCKOPT32,fd,PTOS_SOL_SOCKET,PTOS_SO_RCVBUF,
                           (uintptr_t)&capacity,(uintptr_t)&length,0) == E_OK && capacity == 65536);
    }
    for (i = 0; i < sizeof(bytes); i++) bytes[i] = i % 251;
    GEM_TEST_CHECK(mt_appl_write_16(second.ap_id,7,bytes,&first));
    GEM_TEST_CHECK(!mt_appl_read_16(APR_NOWAIT,16,received,&second));
    GEM_TEST_CHECK(mt_appl_write_16(second.ap_id,22,bytes+7,&first));
    GEM_TEST_CHECK(mt_appl_read_16(APR_NOWAIT,16,received,&second));
    GEM_TEST_CHECK(mt_appl_read_16(APR_NOWAIT,13,received+16,&second));
    GEM_TEST_CHECK(!memcmp(bytes,received,29));
    GEM_TEST_CHECK(mt_appl_write_16(second.ap_id,7,bytes,&first));
    GEM_TEST_CHECK(!mt_appl_read_16(APR_NOWAIT,16,received,&second));
    GEM_TEST_CHECK(mt_appl_write_16(second.ap_id,22,bytes+7,&first));
    GEM_TEST_CHECK(mt_appl_read_16(APR_NOWAIT,16,received,&second));
    GEM_TEST_CHECK(mt_appl_read_16(APR_NOWAIT,13,received+16,&second));
    GEM_TEST_CHECK(!memcmp(bytes,received,29));
    GEM_TEST_CHECK(mt_appl_read(NULL,0,&second) == EAGAIN);
    GEM_TEST_CHECK(mt_appl_write(second.ap_id,0x10654321,bytes,sizeof(bytes),&first) == E_OK);
    GEM_TEST_CHECK(PROC(GEMDOS_FPIPE32,(uintptr_t)pipe_fd,0,0,0) == E_OK);
    GEM_TEST_CHECK(PROC(GEMDOS_FWRITE32,pipe_fd[1],1,(uintptr_t)bytes,0) == 1);
    pipe_ready = (PTOS_POLLFD){pipe_fd[0],PTOS_POLLIN,0};
    options.fds = &pipe_ready;
    options.fd_count = 1;
    GEM_TEST_CHECK(mt_evnt_multi(MU_TIMER | MU_MESAG | MU_IO,&options,&output,&second) ==
        (MU_TIMER | MU_MESAG | MU_IO) && pipe_ready.revents == PTOS_POLLIN);
    {
        PTOS_BOUND_POLLFD pinned = {{pipe_fd[0],PTOS_POLLIN | PTOS_POLL_CAPTURE_BINDING,0},0};

        GEM_TEST_CHECK(PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)&pinned,PTOS_POLL_BINDINGS | 1U,0,0) == 1 &&
            pinned.binding && pinned.pollfd.events == (PTOS_POLLIN | PTOS_POLL_EXACT_BINDING) &&
            pinned.pollfd.revents == PTOS_POLLIN);
        GEM_TEST_CHECK(PROC(GEMDOS_FCLOSE32,pipe_fd[0],0,0,0) == E_OK &&
            PROC(GEMDOS_FCLOSE32,pipe_fd[1],0,0,0) == E_OK);
        GEM_TEST_CHECK(PROC(GEMDOS_FPIPE32,(uintptr_t)pipe_fd,0,0,0) == E_OK && pipe_fd[0] == pinned.pollfd.fd);
        GEM_TEST_CHECK(PROC(GEMDOS_FWRITE32,pipe_fd[1],1,(uintptr_t)bytes,0) == 1);
        GEM_TEST_CHECK(PROC(GEMDOS_FPOLL_TIME64,(uintptr_t)&pinned,PTOS_POLL_BINDINGS | 1U,0,0) == 1 &&
            pinned.pollfd.revents == PTOS_POLLNVAL);
        GEM_TEST_CHECK(PROC(GEMDOS_FCLOSE32,pipe_fd[0],0,0,0) == E_OK &&
            PROC(GEMDOS_FCLOSE32,pipe_fd[1],0,0,0) == E_OK);
    }
    GEM_TEST_CHECK(output.message.name == 0x10654321 && output.message.size == sizeof(bytes) && output.message.sender == id);
    {
        PTOS_SOCKET_RECORD wrong = {0};
        AES_APP_CONTEXT *source = first.ap_3resv;

        wrong.binding_low = (ULONG)source->message_binding;
        wrong.binding_high = source->message_binding >> 32;
        GEM_TEST_CHECK(probe_message_read(((AES_APP_CONTEXT *)second.ap_3resv)->session,
                                          received,sizeof(received),&wrong,PTOS_MSG_PEEK) == EIHNDL);
    }
    GEM_TEST_CHECK(mt_appl_read(received,sizeof(received)-1,&second) == EMSGSIZE);
    GEM_TEST_CHECK(mt_evnt_mesag(&message,&second) == MU_MESAG);
    GEM_TEST_CHECK(message.name == output.message.name && message.size == sizeof(bytes) && message.sender == id);
    GEM_TEST_CHECK(mt_appl_read(received,sizeof(received),&second) == (LONG)sizeof(bytes));
    GEM_TEST_CHECK(!memcmp(bytes,received,sizeof(bytes)));
    GEM_TEST_CHECK(mt_appl_write(second.ap_id,CH_EXIT,NULL,0,&first) == E_OK);
    GEM_TEST_CHECK(mt_appl_write(second.ap_id,0x10654323,NULL,0,&first) == E_OK);
    GEM_TEST_CHECK(mt_evnt_mesag(&message,&second) == MU_MESAG && message.name == 0x10654323);
    GEM_TEST_CHECK(mt_appl_read(NULL,0,&second) == 0);

    GEM_TEST_CHECK(mt_shel_write(SWM_NEWMSG,NM_APTERM,0,NULL,NULL,&second));
    GEM_TEST_CHECK(mt_shel_write(SWM_SHUTDOWN,0,SD_COMPLETE,NULL,NULL,&first));
    GEM_TEST_CHECK(mt_evnt_mesag(&message,&second) == MU_MESAG && message.name == AP_TERM && message.size == 16);
    GEM_TEST_CHECK(mt_appl_write(second.ap_id,0x10654324,bytes,3,&first) == E_OK);
    GEM_TEST_CHECK(mt_shel_write(SWM_SHUTDOWN,0,SD_ABORT,NULL,NULL,&first));
    received[0] = 255;
    GEM_TEST_CHECK(mt_appl_read(received,sizeof(received),&second) == EAGAIN && received[0] == 255);
    GEM_TEST_CHECK(mt_evnt_mesag(&message,&second) == MU_MESAG && message.name == 0x10654324 && message.size == 3);
    GEM_TEST_CHECK(mt_appl_read(received,sizeof(received),&second) == 3 && !memcmp(received,bytes,3));

    {
        PTOS_SOCKADDR_UN address;
        UBYTE header[PTOS_AES_HEADER_SIZE];
        PTOS_SOCKET_IOV iov = {(uintptr_t)header,sizeof(header)};
        PTOS_SOCKET_MSG packet = {(uintptr_t)&address,PTOS_AES_SOCKET_ADDR_SIZE,(uintptr_t)&iov,1,0,0};
        LONG fd = ((AES_APP_CONTEXT *)first.ap_3resv)->message_fd;

        ptos_aes_socket_name(&address,((AES_APP_CONTEXT *)second.ap_3resv)->session);
        ptos_aes_message_header(header,0x10654325);
        for (i = 0; i < 16; i++)
            GEM_TEST_CHECK(mt_appl_write(second.ap_id,0x10654325,NULL,0,&first) == E_OK);
        GEM_TEST_CHECK(PROC(GEMDOS_FCNTL32,fd,GEMDOS_O_NDELAY,GEMDOS_F_SETFL,0) == E_OK);
        GEM_TEST_CHECK(PROC(GEMDOS_FSENDMSG32,fd,(uintptr_t)&packet,0,0) == EAGAIN);
        GEM_TEST_CHECK(PROC(GEMDOS_FCNTL32,fd,0,GEMDOS_F_SETFL,0) == E_OK);
        for (i = 0; i < 16; i++) GEM_TEST_CHECK(mt_appl_read(NULL,0,&second) == 0);
    }

    GEM_TEST_CHECK(mt_appl_broadcast(0x10654322,NULL,0,&first) > 0);
    GEM_TEST_CHECK(mt_appl_read(NULL,0,&first) == EAGAIN);
    GEM_TEST_CHECK(mt_appl_yield(&first) && mt_appl_yield(&alias) && mt_appl_yield(&second));
    GEM_TEST_CHECK(gl_apid == -1 && aes_global.ap_id == -1 && !aes_global.ap_3resv);
    GEM_TEST_CHECK(mt_appl_exit(&alias) && !alias.ap_3resv && alias.ap_private == 456);
    GEM_TEST_CHECK(raw(CUIS_SERVICE_CLASS,CUIS_SESSION_QUERY,session,0,0,0,0,0) == EACCDN);
    GEM_TEST_CHECK(mt_evnt_mesag(&message,&second) == MU_MESAG &&
        message.name == 0x10654322 && message.sender == id && message.size == 0);
    GEM_TEST_CHECK(mt_appl_read(NULL,0,&second) == 0 && mt_appl_read(NULL,0,&second) == EAGAIN);
    {
        WORD pair[16] = {1234,0,0,0,0,0,0,0,4321};
        WORD message_words[8];

        GEM_TEST_CHECK(mt_appl_write_16(second.ap_id,sizeof(pair),pair,&second) == 1);
        GEM_TEST_CHECK(mt_appl_read_16(APR_NOWAIT,16,message_words,&second) == 1 && message_words[0] == 1234);
        GEM_TEST_CHECK(mt_evnt_multi_16(MU_MESAG | MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,
                                       message_words,200,NULL,NULL,NULL,NULL,NULL,NULL,&second) == MU_MESAG &&
                       message_words[0] == 4321);
    }
    GEM_TEST_CHECK(mt_appl_yield(&second) && mt_appl_exit(&second));
    return 0;
}

int main(int argc, char **argv, char **envp)
{
    short id, a = 1, b = 2, c = 3, d = 4;
    AESGLOBAL globals = { 0 };
    LONG pid, handle, child, status;
    ULONG w[4], i;
    const char *const environment[] = { "SHELLTEST=value", "PATH=C:\\BAD;C:\\RPATH,C:\\LOOKUP", 0 };
    const char *const no_path[] = { "SHELLTEST=value", 0 };
    (void)envp;
    if (argc > 1 && (argv[1][0] == 'a' || argv[1][0] == 'r'))
        return gem_argv_child(argc,argv,envp);
    /* Exit/fault before AES registration must still notify the shell parent. */
    if (argc > 1 && argv[1][0] == 'o') return gem_exit_order_child(argc,argv);
    if (argc > 1 && argv[1][0] == 'e') return 0x5678;
    if (argc > 1 && argv[1][0] == 't') return -1;
    if (argc > 1 && argv[1][0] == 'f') __asm__ volatile ("ud2");
    GEM_TEST_CHECK(argc >= 1 && aes_global.ap_private == 0);
    if (argc > 1 && argv[1][0] == 'c') {
        GEM_TEST_CHECK(gl_apid > 0 && aes_global.ap_id == gl_apid);
        if (argc == 2 && argv[1][1] == 'a' && !argv[1][2]) {
            short type, client, mode = APP_FIRST;
            char name[9];

            /* shell_preinit() already registered this client. */
            while (appl_search(mode,name,&type,&client)) {
                if (client == gl_apid) {
                    GEM_TEST_CHECK(type == APP_ACCESSORY && appl_exit());
                    return 37;
                }
                mode = APP_NEXT;
            }
            GEM_TEST_CHECK(0);
        }
    } else
        GEM_TEST_CHECK(gl_apid == -1 && aes_global.ap_id == -1);
    pid = PROC(0x10b, 0, 0, 0, 0);
    id = appl_init();
    GEM_TEST_CHECK(id > 0 && appl_find((const char *)(uintptr_t)(0xffff0000UL | (UWORD)pid)) == id && gl_apid == id && aes_global.ap_id == id && aes_global.ap_count == -1);
    globals.ap_3resv = aes_global.ap_3resv;
    GEM_TEST_CHECK(appl_init() == id && mt_appl_init(&globals) == id);
    if (argc > 1 && (argv[1][0] == 'l' || argv[1][0] == 'm'))
        return gem_launch_child(&globals,argc,argv,envp);
    if (argc > 1 && argv[1][0] == 'n') return 0x1234;
    if (argc == 1) {
        GEM_TEST_CHECK(two_client_identity(&id,pid)==0);
        globals.ap_3resv = aes_global.ap_3resv; /* the previous alias was freed by its appl_exit() */
        GEM_TEST_CHECK(mt_appl_init(&globals)==id);
        GEM_TEST_CHECK(menu_register(id+1,"Wrong identity") == -1);
        GEM_TEST_CHECK(menu_register(REG_NEWNAME,"ACCTEST ") == 0);
        GEM_TEST_CHECK(appl_find("ACCTEST ") == id);
        for (i = 0; i < 6; i++) GEM_TEST_CHECK(mt_menu_register(id,"  Accessory",&globals) == (short)i);
        GEM_TEST_CHECK(menu_register(id,"Full") == -1);
        GEM_TEST_CHECK(appl_exit() == 1);
        id = appl_init(); GEM_TEST_CHECK(id > 0);
        globals.ap_3resv = aes_global.ap_3resv;
        GEM_TEST_CHECK(mt_appl_init(&globals) == id);
        GEM_TEST_CHECK(appl_find("ACCTEST ") == -1);
        /* All six old registrations disappeared when the session ended. */
        for (i = 0; i < 6; i++) GEM_TEST_CHECK(menu_register(id,"  Replacement") == (short)i);
        GEM_TEST_CHECK(appl_exit() == 1);
        id = appl_init(); GEM_TEST_CHECK(id > 0);
        globals.ap_3resv = aes_global.ap_3resv;
        GEM_TEST_CHECK(mt_appl_init(&globals) == id);
    }
    aes_global.ap_private = 1234;
    GEM_TEST_CHECK(mt_appl_yield(&globals) == 1 && mt_evnt_timer(1, &globals) == 1);
    GEM_TEST_CHECK(appl_getinfo(32767, &a, &b, &c, &d) == 0 && !(a | b | c | d));
    GEM_TEST_CHECK(gem_shell_checks(&globals,argc > 1,argc > 2) == 0);
    GEM_TEST_CHECK(gem_buffer_checks(&globals,argc > 1) == 0);
    GEM_TEST_CHECK(gem_metadata_checks(&globals,argc > 1) == 0);
    if (argc == 1) GEM_TEST_CHECK(gem_launch_checks(&globals,envp) == 0);
    if (argc == 1) GEM_TEST_CHECK(gem_explicit_checks(&globals) == 0);
    if (argc == 1) GEM_TEST_CHECK(gem_lifecycle_checks() == 0);
    if (argc == 1) {
        int exit_test = gem_exit_checks(&globals);
        if (exit_test) return exit_test;
    }
    if (argc == 1) GEM_TEST_CHECK(gem_argv_checks(&globals,envp) == 0);
    if (argc == 1) GEM_TEST_CHECK(gem_chain_checks(&globals) == 0);
    if (argc > 1) {
        if (argv[1][0] == 'x') _Exit(41);
        return 37; /* Kernel process exit closes an omitted explicit registration. */
    }
    handle = raw(CUIS_SERVICE_CLASS, CUIS_SESSION_START, 0, 0, 0, 0, 0, 0);
    GEM_TEST_CHECK(handle >= 0);
    for (i = 0; i < 3; i++) {
        w[0]=11; w[1]=22; w[2]=33; w[3]=44;
        GEM_TEST_CHECK(probe_message_write(handle,handle,w,sizeof(w)) == sizeof(w));
        {
            const char *const arguments[] = { i == 2 ? "fake-name" : "GEMSHELL.TOS",
                                              i == 1 ? "x" : "c",
                                              i == 2 ? "PATH=C:\\FROM_ARG" : 0, 0 };
            child = x32_exec_vectors(100, "APPS\\GEMSHELL.TOS", arguments,
                                     i == 2 ? no_path : environment);
        }
        GEM_TEST_CHECK(child > 0 && child != pid);
        GEM_TEST_CHECK(evnt_timer(20) == 1 && appl_yield() == 1);
        status = PROC(0x13a, child, 0, 0, 0);
        GEM_TEST_CHECK(status == (LONG)(((ULONG)child << 16) | (i == 1 ? 41 : 37)));
        GEM_TEST_CHECK(gem_buffer_after_child(&globals) == 0);
        GEM_TEST_CHECK(gem_metadata_after_child(&globals) == 0);
        PTOS_SOCKET_RECORD message = {0};
        GEM_TEST_CHECK(probe_message_read(handle,w,sizeof(w),&message,0) == sizeof(w));
        GEM_TEST_CHECK(message.sender == id && w[0] == 11 && w[1] == 22 && w[2] == 33 && w[3] == 44);
        GEM_TEST_CHECK(aes_global.ap_private == 1234 && gl_apid == id && globals.ap_id == id);
    }
    GEM_TEST_CHECK(evnt_timer(0) == 1 && mt_appl_exit(&globals) == 1);
    GEM_TEST_CHECK(gl_apid == id && aes_global.ap_id == id && globals.ap_id == -1);
    aes_global.ap_3resv = NULL; /* The alias was freed by mt_appl_exit. */
    id = appl_init(); GEM_TEST_CHECK(id > 0 && appl_exit() == 1);
    status = context_checks();
    if (status) return status;
    {
        static const char *const files[] = {
            "V:\\ram\\AESBUF.DAT", "V:\\ram\\AESDEF.DAT", "V:\\ram\\AESSCRP.DAT"
        };
        for (i = 0; i < sizeof(files)/sizeof(files[0]); i++) {
            LONG fd = PROC(0x3d,(uintptr_t)files[i],0,0,0);
            GEM_TEST_CHECK(fd >= 0 && PROC(0x42,0,fd,2,0) > 0 && PROC(0x3e,fd,0,0,0) == 0);
            GEM_TEST_CHECK(PROC(0x41,(uintptr_t)files[i],0,0,0) == 0);
        }
    }
    {
        static const char context_marker[] = "x32 AES explicit contexts and shared CUIS boundary: PASS\r\n";
        static const char marker[] = "x32 GEM lifecycle/timers: PASS\r\n";
        static const char buffer_marker[] = "x32 GEM shared shell buffer: PASS\r\n";
        static const char metadata_marker[] = "x32 GEM desktop/clipboard metadata: PASS\r\n";
        static const char launch_marker[] = "x32 GEM parallel shell launch: PASS\r\n";
        static const char chain_marker[] = "x32 GEM chain handoff: PASS\r\n";
        static const char exit_marker[] = "x32 GEM child exit: PASS\r\n";
        static const char shell_marker[] = "x32 GEM shell queries: PASS\r\n";
        static const char accessory_marker[] = "x32 GEM accessory registration: PASS\r\n";
        write(1, marker, sizeof(marker)-1);
        write(1, context_marker, sizeof(context_marker)-1);
        write(1, shell_marker, sizeof(shell_marker)-1);
        write(1, accessory_marker, sizeof(accessory_marker)-1);
        write(1, buffer_marker, sizeof(buffer_marker)-1);
        write(1, metadata_marker, sizeof(metadata_marker)-1);
        write(1, launch_marker, sizeof(launch_marker)-1);
        write(1, exit_marker, sizeof(exit_marker)-1);
        write(1, chain_marker, sizeof(chain_marker)-1);
    }
    return 0;
}
