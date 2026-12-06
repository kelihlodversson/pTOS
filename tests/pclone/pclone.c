/* User-mode Pclone checks through the real GEMDOS trap, not kernel calls. */
#include "../launch.h"
#include "test.h"
#include "../../include/pclone.h"
#include "../../include/fpoll_abi.h"
#include "../../include/threadcalls.h"
#include "../../include/wait_admission_test.h"
#include "../../include/shared_pexec_test.h"
#include "../../include/mman.h"
#include <mint/osbind.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <mint/mintbind.h>
#include <mint/basepage.h>
#if defined(__x86_64__) && defined(TEST_WITH_CUIS)
#include "../../include/cuis.h"
#include "../../include/cuis_poll.h"
#include "../../include/pexecve.h"
#include "../../include/cuis_process_receipt.h"
#include "../../include/process_fd_abi.h"
#endif
#if defined(TEST_WITH_EXEC_REPLACEMENT_TEST)
#include "exec200_probe.h"
#endif

#if defined(__arm__) || defined(__mc68000__) || defined(__x86_64__)
#include "trap.h"
#if defined(TEST_WITH_MULTITHREADING) && defined(TEST_WITH_USER_ASPACE)
#if defined(TEST_WITH_PRIVATE_CLONE_TEST) || defined(TEST_WITH_MMAP)
static long clone_test_sys6(long fn, long a1, long a2, long a3, long a4, long a5, long a6)
{
#if defined(__mc68000__)
    register long d0 __asm__("d0");

    __asm__ volatile (
        "move.l %7,-(%%sp)\n\t"
        "move.l %6,-(%%sp)\n\t"
        "move.l %5,-(%%sp)\n\t"
        "move.l %4,-(%%sp)\n\t"
        "move.l %3,-(%%sp)\n\t"
        "move.l %2,-(%%sp)\n\t"
        "move.w %1,-(%%sp)\n\t"
        "trap #1\n\t"
        "lea 26(%%sp),%%sp"
        : "=d" (d0)
        : "r" ((short)fn), "r" (a1), "r" (a2), "r" (a3), "r" (a4), "r" (a5), "r" (a6)
        : "d1", "d2", "a0", "a1", "a2", "memory", "cc");
    return d0;
#elif defined(__arm__)
    register long r0 __asm__("r0") = fn;
    register long r1 __asm__("r1") = a1;
    register long r2 __asm__("r2") = a2;
    register long r3 __asm__("r3") = a3;
    register long r4 __asm__("r4") = a4;
    register long r5 __asm__("r5") = a5;
    register long r6 __asm__("r6") = a6;

    __asm__ volatile (
        "svc 1"
        : "+r" (r0)
        : "r" (r1), "r" (r2), "r" (r3), "r" (r4), "r" (r5), "r" (r6)
        : "r12", "lr", "memory", "cc");
    return r0;
#elif defined(__x86_64__)
    /* the x32 transport (bios/arch/x86_64/trap.h): RAX = (class 1 << 32) | function, the
     * arguments in RDI, RSI, RDX, R10, R8 and R9, each an unsigned 32-bit value */
    register unsigned long long rax __asm__("rax") = (1ULL << 32) | (unsigned long long)(unsigned long)fn;
    register unsigned long long rdi __asm__("rdi") = (unsigned long)a1;
    register unsigned long long rsi __asm__("rsi") = (unsigned long)a2;
    register unsigned long long rdx __asm__("rdx") = (unsigned long)a3;
    register unsigned long long r10 __asm__("r10") = (unsigned long)a4;
    register unsigned long long r8 __asm__("r8") = (unsigned long)a5;
    register unsigned long long r9 __asm__("r9") = (unsigned long)a6;

    __asm__ volatile (
        "syscall"
        : "+r" (rax)
        : "r" (rdi), "r" (rsi), "r" (rdx), "r" (r10), "r" (r8), "r" (r9)
        : "rcx", "r11", "memory");
    return (long)(int)rax;
#else
    return -32L;
#endif
}

#endif
#if defined(TEST_WITH_PRIVATE_CLONE_TEST)
static volatile struct {
    long parent, tid, root, mode;
    unsigned long cell;
    unsigned char *heap, *mapping, *filemap;
} private_probe;
static unsigned char private_copyout[32] __attribute__((aligned(4096)));
static struct { int32_t pid, tid; } private_outputs __attribute__((aligned(4096)));
static void private_shared_entry(void *argument) { (void)argument; (void)Pterm(75); }
static long private_query(unsigned slot) { return pclone_trap(0,0xc8920100UL+slot); }
#if defined(TEST_WITH_FORK_RETURN_TEST)

static void test_private_continuation(void)
{
    volatile unsigned long local=0x13572468UL;
    long pid,status,parent=Pgetpid(),tid=private_query(3),root=private_query(0);
    int cycle,stage,bad;
    for(stage=1;stage<=7;stage++)
        ptest_assert_msg(pclone_trap(0,0x895f8000UL+stage)==-39L,
                         "private saved-return preparation failure rolls back before publication");
    for(cycle=0;cycle<8;cycle++) {
        private_probe.cell=0x11223344UL;private_probe.heap[17]=0x31;
        private_probe.heap[4096+31]=0x42;local=0x13572468UL;
        if(private_probe.mapping)private_probe.mapping[5]=0x21;
        if(private_probe.filemap)private_probe.filemap[11]=0x35;
        pid=pclone_trap(0,0x895f8000UL);
        if(pid==0) {
            bad=Pgetpid()==parent || Pgetppid()!=parent || private_query(0)==root || private_query(3)==tid;
            if(local!=0x13572468UL || private_probe.cell!=0x11223344UL ||
               private_probe.heap[17]!=0x31 || private_probe.heap[4096+31]!=0x42 ||
               private_probe.heap[8192+45]!=0)bad=1;
            if(private_probe.mapping && (private_probe.mapping[5]!=0x21 || private_probe.mapping[4096+7]))bad=1;
            if(private_probe.filemap && (private_probe.filemap[11]!=0x35 || private_probe.filemap[4096+13]!=0x46))bad=1;
            local=0x24681357UL;private_probe.cell=0x66778899UL;
            private_probe.heap[17]=0x71;private_probe.heap[8192+45]=0x91;
            if(private_probe.mapping)private_probe.mapping[5]=0x41;
            if(private_probe.filemap)private_probe.filemap[11]=0x55;
            /* Nested original-stack fork and canonical late wait. */
            if(cycle==0) {
                long nested=pclone_trap(0,0x895f8000UL);
                if(nested==0) { local=0;private_probe.heap[17]=0xff;Pterm(75); }
                if(nested<=0)bad=1;
                else {
                    long waited=Pwaitpid(nested,0,0);
                    if((waited>>16)!=nested || (waited&65535)!=75 || local!=0x24681357UL ||
                       private_probe.heap[17]!=0x71 || Pwaitpid(nested,1,0)>=0)bad=1;
                }
            }
            Pterm(bad?74:73);
            for(;;) { }
        }
        ptest_assert_msg(pid>0 && pid!=parent,"private saved-return parent receives distinct PID");
        if(pid>0) {
#if !defined(TEST_WITH_PREEMPTION)
            /* Cooperative publication returns before child dispatch. Phase C
             * instead proves nonblocking Pfork with its child/parent file gate;
             * this observation could consume an already completed child. */
            ptest_assert_msg(Pwaitpid(pid,1,0)==0,"private parent returns before child completion");
#endif
            if(cycle&1) (void)Syield(); /* child writes first */
            else { /* parent writes first */
                local=0xaabbccddUL;private_probe.cell=0xaabbccddUL;private_probe.heap[17]=0x61;
                if(private_probe.filemap)private_probe.filemap[11]=0x75;
            }
            status=Pwaitpid(pid,0,0);
            ptest_assert_msg((status>>16)==pid && (status&65535)==73,
                             "child resumes original C trap/stack, private root/data/lazy/file/COW and nested fork");
            ptest_assert_msg(Pwaitpid(pid,1,0)<0,"private saved-return PROCESS reaped exactly once");
            ptest_assert_msg(local==((cycle&1)?0x13572468UL:0xaabbccddUL) &&
                             private_probe.cell==((cycle&1)?0x11223344UL:0xaabbccddUL) &&
                             private_probe.heap[17]==((cycle&1)?0x31:0x61) && !private_probe.heap[8192+45],
                             "independent original stack/global/heap writes in both orders");
            if(private_probe.mapping)ptest_assert_msg(private_probe.mapping[5]==0x21 && !private_probe.mapping[4096+7],
                             "private saved-return anonymous mapping isolation");
            if(private_probe.filemap)ptest_assert_msg(private_probe.filemap[11]==((cycle&1)?0x35:0x75),
                             "private saved-return file backing and COW isolation");
        }
    }
    if(!ptest_failures())conws("native private-VM original-stack syscall-return COW (not Pfork): PASS\r\n");
}
#endif

#if defined(TEST_WITH_PRIVATE_SNAPSHOT)
#include "../../include/private_snapshot_test.h"
static volatile struct {
    unsigned char *peer_stack,*child_stack;
    unsigned long address;
    long creator,parent,root,tid;
    unsigned char *dta,*environment;unsigned char dta_byte,environment_byte;
    int32_t peer_pid;
} captured_probe;
static long captured_query(unsigned long address)
{ return pclone_trap((void *)address,PRIVATE_SNAPSHOT_QUERY); }
static void captured_private_child(void *unused)
{
    volatile unsigned char *page=(volatile unsigned char *)captured_probe.address;
    long expected=PRIVATE_SNAPSHOT_LAZY|PRIVATE_SNAPSHOT_WRITE|PRIVATE_SNAPSHOT_USER;
    int bad=0;
    (void)unused;
    if(Pgetpid()==captured_probe.parent || Pgetppid()!=captured_probe.parent ||
       private_query(0)==captured_probe.root || private_query(3)==captured_probe.tid ||
       captured_query(captured_probe.address)!=expected ||
       (void *)Fgetdta()!=(void *)captured_probe.dta || captured_probe.dta[0]!=captured_probe.dta_byte) bad=1;
    if(captured_probe.environment[0]!=captured_probe.environment_byte ||
        test_launch(0, "C:\\GLOBALCH.TOS", "w")!=23) bad=8;
    captured_probe.environment[0]^=0x33; /* private bytes, not the source env */
    captured_probe.dta[0]^=0x5a; /* private DTA bytes, no search iterator */
    /* This page was demonstrably absent at the fork boundary. The original
     * stack-owning PROCESS has already retired. No source cleanup ticket is
     * valid backing authority for this child's first read/write fault. */
    if(page[0]) bad=2;
    page[0]=0x71;page[17]=0x72;
    Pterm(bad?74:73);
}
static void captured_surviving_peer(void *unused)
{
    long expected=PRIVATE_SNAPSHOT_LAZY|PRIVATE_SNAPSHOT_WRITE|PRIVATE_SNAPSHOT_USER;
    int bad=0,cycle,stage,attempt;
    (void)unused;
    /* Timer dispatch may run this orphan before its creator calls Pterm.
     * Preserve the source-first precondition explicitly before cloning. */
    for(attempt=0;attempt<2000 && Pgetppid()==captured_probe.creator;attempt++)(void)Syield();
    if(Pgetppid()==captured_probe.creator) {bad=1;goto completed;}
    for(cycle=0;cycle<2;cycle++) {
        struct ptos_clone_args args={0};
        volatile unsigned char *page;
        long child,status;
        captured_probe.address=0x7fff1000UL-(unsigned long)cycle*4096UL;
        page=(volatile unsigned char *)captured_probe.address;
        captured_probe.parent=Pgetpid();captured_probe.root=private_query(0);captured_probe.tid=private_query(3);
        if(captured_query(captured_probe.address)!=expected) bad=2;
#if defined(TEST_WITH_FORK_RETURN_TEST)
        {
            /* A saved-return private fork (what Pfork/Pvfork use) of this
             * source, which holds a captured lazy reservation: the child
             * inherits that authority as its own and backs the page itself. */
            long forked=pclone_trap(0,0x895f8000UL);
            if(forked==0) {
                int lazy_bad=captured_query(captured_probe.address)!=expected;
                if(page[0] || page[17]) lazy_bad=1;
                page[0]=0x73;page[17]=0x74;
                if(page[0]!=0x73 || page[17]!=0x74 ||
                   !(captured_query(captured_probe.address)&PRIVATE_SNAPSHOT_PRESENT)) lazy_bad=1;
                Pterm(lazy_bad?74:73);
                for(;;) { }
            }
            if(forked<=0) bad=10;
            else {
                status=Pwaitpid(forked,0,0);
                if((status>>16)!=forked || (status&65535)!=73 || Pwaitpid(forked,1,0)>=0) bad=11;
                if(captured_query(captured_probe.address)!=expected) bad=12; /* parent still lazy */
            }
        }
#endif
        args.flags=CLONE_VM|CLONE_COPY_STANDARD_HANDLES;
        args.entry=captured_private_child;args.stack_base=captured_probe.child_stack;args.stack_size=32768;
        for(stage=1;stage<=24;stage++) {
            (void)pclone_trap(0,0xc8920200UL+(unsigned long)stage);
            child=pclone_trap(&args,0xc8920000UL|sizeof(args));
            (void)pclone_trap(0,0xc8920200UL);
            if(child!=-39L || captured_query(captured_probe.address)!=expected) bad=7;
        }
        child=pclone_trap(&args,0xc8920000UL|sizeof(args));
        if(child<=0) {bad=3;break;}
        if(cycle) page[0]=0x31; /* source writes before child dispatch */
        status=Pwaitpid(child,0,0);
        if((status>>16)!=child || (status&65535)!=73 || Pwaitpid(child,1,0)>=0) bad=4;
        if(captured_query(captured_probe.address)!=(expected|(cycle?PRIVATE_SNAPSHOT_PRESENT:0))) bad=5;
        if(page[0]!=(cycle?0x31:0) || page[17] ||
            (void *)Fgetdta()!=(void *)captured_probe.dta || captured_probe.dta[0]!=captured_probe.dta_byte ||
            captured_probe.environment[0]!=captured_probe.environment_byte) bad=6;
        page[0]=0x32;
    }
completed:
    if(bad) printf("captured snapshot failure %d\r\n",bad);
    conws(bad?"native captured ancestor-stack private snapshot: FAIL\r\n":
               "native captured ancestor-stack private snapshot after source exit, both write orders: PASS\r\n");
    {
        long fd=Fcreate("C:\\CAPDONE.DAT",0),result=bad;
        if(fd>=0) {
            long wrote=Fwrite((short)fd,sizeof(result),&result),closed=Fclose((short)fd);
            if(wrote!=sizeof(result) || closed)printf("captured report fd=%ld wrote=%ld closed=%ld\r\n",fd,wrote,closed);
        }else printf("captured report create=%ld\r\n",fd);
    }
    Pterm(bad?74:73);
}
static void captured_creator(void *unused)
{
    struct ptos_clone_args args={0};
    long tid;
    (void)unused;
    if(Psetlimit(0x100,-1)<65536 || captured_query(0x7fff0000UL)&PRIVATE_SNAPSHOT_PRESENT ||
       captured_query(0x7fff1000UL)&PRIVATE_SNAPSHOT_PRESENT) Pterm(74);
    captured_probe.creator=Pgetpid();captured_probe.peer_pid=0;
    captured_probe.dta=(unsigned char *)Fgetdta();captured_probe.dta_byte=captured_probe.dta[0];
    captured_probe.environment=(unsigned char *)_base->p_env;
    captured_probe.environment_byte=captured_probe.environment[0];
    args.flags=CLONE_VM|CLONE_COPY_STANDARD_HANDLES;
    args.entry=captured_surviving_peer;args.stack_base=captured_probe.peer_stack;args.stack_size=32768;
    args.child_pid=&captured_probe.peer_pid;
    tid=pclone_trap(&args,sizeof(args));
    Pterm(tid>0 && captured_probe.peer_pid>0?73:74);
}
static void test_captured_snapshot(void)
{
    struct ptos_clone_args args={0};
    long first=Malloc(32768),second=Malloc(32768),third=Malloc(32768),child,status;
    unsigned char *stack=first>0?(unsigned char *)first:NULL;
    captured_probe.peer_stack=second>0?(unsigned char *)second:NULL;
    captured_probe.child_stack=third>0?(unsigned char *)third:NULL;
    ptest_assert_msg(stack && captured_probe.peer_stack && captured_probe.child_stack,
                     "captured ancestor-stack snapshot fixture stacks");
    if(!stack || !captured_probe.peer_stack || !captured_probe.child_stack) {
        if(stack) (void)Mfree(stack);
        if(captured_probe.peer_stack) (void)Mfree(captured_probe.peer_stack);
        if(captured_probe.child_stack) (void)Mfree(captured_probe.child_stack);
        return;
    }
    memset(stack,0,32768);memset(captured_probe.peer_stack,0,32768);memset(captured_probe.child_stack,0,32768);
    args.flags=CLONE_VM|CLONE_COPY_STANDARD_HANDLES;args.entry=captured_creator;
    args.stack_base=stack;args.stack_size=32768;
    (void)Fdelete("C:\\CAPDONE.DAT");
    child=pclone_trap(&args,0xc8920000UL|sizeof(args));
    ptest_assert_msg(child>0,"independent captured-stack source publishes");
    if(child>0) {
        status=Pwaitpid(child,0,0);
        ptest_assert_msg((status>>16)==child && (status&65535)==73,
                         "original stack owner exits before the surviving source clones");
        {
            int attempt,complete=0;
            long result=-1;
            /* The orphan is intentionally not this PROCESS's waitable child.
             * Its result fence ends all fault-injection windows before this
             * driver starts the next global allocation-failure fixture. */
            for(attempt=0;attempt<2000;attempt++) {
                long fd=Fopen("C:\\CAPDONE.DAT",0),bytes=0;
                if(fd>=0) {bytes=Fread((short)fd,sizeof(result),&result);(void)Fclose((short)fd);}
                if(bytes==sizeof(result)) {complete=1;break;}
                (void)Syield();
            }
            if(!complete || result)printf("captured result complete=%d result=%lx attempts=%d\r\n",complete,(unsigned long)result,attempt);
            ptest_assert_msg(complete && !result,"orphan completes both snapshot write orders before another fault injector starts");
            ptest_assert_msg(Fdelete("C:\\CAPDONE.DAT")==0,"retire captured-snapshot result fence");
            (void)Syield();
        }
    }
    ptest_assert_msg(!Mfree(stack) && !Mfree(captured_probe.peer_stack) && !Mfree(captured_probe.child_stack),
                     "original caller can release independent fixture stack copies");
}
#endif
static void private_entry(void *argument)
{
    volatile unsigned long local=0x5a5aa5a5UL;
    int bad=0;
    (void)argument;
#if defined(TEST_WITH_PREEMPTION)
    if(private_probe.mode==-1) {
        int attempt;
        for(attempt=0;attempt<2000 && Pgetppid()==private_probe.parent;attempt++)(void)Syield();
    }
#endif
    if(Pgetpid()==private_probe.parent ||
       (private_probe.mode==-1 ? Pgetppid()==private_probe.parent :
                                Pgetppid()!=private_probe.parent) ||
       private_query(0)==private_probe.root || private_query(3)==private_probe.tid) bad=1;
    if(private_probe.cell!=0x11223344UL || private_probe.heap[17]!=0x31 ||
       private_probe.heap[4096+31]!=0x42 || private_probe.heap[8192+45]!=0)bad=2;
    if(private_probe.mapping && (private_probe.mapping[5]!=0x21 || private_probe.mapping[4096+7]!=0))bad=3;
    if (private_outputs.pid!=-1 || private_outputs.tid!=-1) bad=11;
    if (private_probe.filemap && (private_probe.filemap[11]!=0x35 ||
        private_probe.filemap[4096+13]!=0x46)) bad=9;
    /* No preceding user write to these destination pages: the syscall must
     * split anonymous COW itself, not rely on an earlier CPU write fault. */
    if (private_probe.mode != -3 &&
        (Ssystem(-7,(long)private_copyout,sizeof(private_copyout)) < 0 ||
         Ssystem(-7,(long)(private_probe.heap+64),32) < 0 ||
         (private_probe.filemap && Ssystem(-7,(long)(private_probe.filemap+64),32) < 0))) bad=10;
    if (private_probe.mode > 0 || private_probe.mode == -2) {
        struct ptos_clone_args nested={0};
        unsigned char *stack=(unsigned char *)Malloc(32768);
        long child, status;
        if (!stack) bad=5;
        else {
            memset(stack,0,32768);
            nested.flags=CLONE_VM | CLONE_COPY_STANDARD_HANDLES; nested.entry=private_entry;
            nested.stack_base=stack; nested.stack_size=32768;
            private_probe.parent=Pgetpid(); private_probe.tid=private_query(3);
            private_probe.root=private_query(0);
            private_probe.mode=private_probe.mode==-2?-1:private_probe.mode-1;
            child=pclone_trap(&nested,0xc8920000UL|sizeof(nested));
            if (child<=0) bad=6;
            else if (private_probe.mode==-1) {
                /* Exit before the independent descendant starts. Its source
                 * root and stack mappings must survive this PROCESS's death. */
                (void)Pterm(bad?74:73);
            } else {
                status=Pwaitpid(child,0,0);
                if ((status>>16)!=child || (status&65535)!=73 ||
                    Pwaitpid(child,1,0)>=0 || private_probe.cell!=0x11223344UL ||
                    private_probe.heap[17]!=0x31) bad=7;
            }
            if (Mfree(stack)) bad=8;
        }
    }
    if (private_probe.mode==-3) {
        (void)pclone_trap(0,0xc8920301UL);
        private_probe.heap[17]=0xff; /* injected allocation failure must kill only this PROCESS */
        (void)Pterm(74);
    }
    private_probe.cell=0x66778899UL;
    private_probe.heap[17]=0x71; private_probe.heap[4096+31]=0x81; private_probe.heap[8192+45]=0x91;
    if(private_probe.mapping) {private_probe.mapping[5]=0x41;private_probe.mapping[4096+7]=0x51;}
    if(private_probe.filemap) {private_probe.filemap[11]=0x55;private_probe.filemap[4096+13]=0x66;}
    if(local!=0x5a5aa5a5UL)bad=4;
    if (private_probe.mode==-1)
        conws(bad?"native private orphan COW: FAIL\r\n":"native private orphan COW: PASS\r\n");
    (void)Pterm(bad?74:73);
}
static void test_private_aspace(void)
{
    struct ptos_clone_args args={0};
    unsigned char *stack=(unsigned char *)Malloc(32768);
    long heap=Malloc(12288),mapping=-1,filemap=-1,child,status;
    int cycle,stage;
    ptest_begin("independent KASPACE/anonymous COW (not Pfork)");
    ptest_assert_msg(stack && heap>0,"private clone test storage");
    if(!stack || heap<=0) {ptest_pass();return;}
    memset(stack,0,32768);
    args.flags=CLONE_VM | CLONE_COPY_STANDARD_HANDLES; /* private size tag, not production flag semantics */
    args.entry=private_entry;args.stack_base=stack;args.stack_size=32768;
    private_probe.parent=Pgetpid();private_probe.tid=private_query(3);private_probe.root=private_query(0);
    private_probe.heap=(unsigned char *)heap;
#ifdef TEST_WITH_MMAP
    mapping=clone_test_sys6(0x17e,0,8192,3,0x22,-1,0);
    ptest_assert_msg(mapping>0,"private anonymous mmap reservation");
#endif
    private_probe.mapping=mapping>0?(unsigned char *)mapping:0;
#ifdef TEST_WITH_MMAP
    {
        unsigned char *data=(unsigned char *)Malloc(8192);
        long handle=Fcreate("COWFILE.TMP",0);
        ptest_assert_msg(data && handle>=0,"private file mapping fixture");
        if (data && handle>=0) {
            memset(data,0,8192); memset(data+64,0xa5,32); data[11]=0x35;data[4096+13]=0x46;
            ptest_assert_msg(Fwrite(handle,8192,data)==8192,"private file fixture contents");
            filemap=clone_test_sys6(0x17e,0,8192,3,2,handle,0);
            ptest_assert_msg(filemap>0,"private file mapping reservation");
        }
        if (handle>=0) (void)Fclose(handle);
        if (data) (void)Mfree(data);
    }
#endif
    private_probe.filemap=filemap>0?(unsigned char *)filemap:0;
    if(private_probe.filemap)ptest_assert_msg(private_probe.filemap[11]==0x35,"clean file page before clone");
#if defined(TEST_WITH_FORK_RETURN_TEST)
    test_private_continuation();
#endif
#if defined(TEST_WITH_PRIVATE_SNAPSHOT)
    test_captured_snapshot();
#endif
    for(stage=1;stage<=24;stage++) {
        ptest_assert_msg(pclone_trap(0,0xc8920200UL+stage)==0,"arm private clone allocation failure");
        child=pclone_trap(&args,0xc8920000UL|sizeof(args));
        (void)pclone_trap(0,0xc8920200UL);
        ptest_assert_msg(child==-39L,"transactional table/frame metadata failure publishes no child");
    }
    for(cycle=0;cycle<8;cycle++) {
        private_probe.mode=cycle==0?2:(cycle==1?-2:0);
        private_probe.cell=0x11223344UL;
        private_probe.heap[17]=0x31;private_probe.heap[4096+31]=0x42;
        private_outputs.pid=-1; private_outputs.tid=-1; /* populate before clone */
        memset(private_copyout,0xa5,sizeof(private_copyout));
        memset(private_probe.heap+64,0xa5,32);
        if(private_probe.mapping)private_probe.mapping[5]=0x21;
        if(private_probe.filemap)private_probe.filemap[11]=0x35; /* owned dirty page before clone */
        child=pclone_trap(&args,0xc8920000UL|sizeof(args));
        ptest_assert_msg(child>0 && child!=Pgetpid(),"private clone publishes distinct PROCESS");
        if(child<=0)continue;
        if(cycle==0) {
            /* This output page has not been written since private cloning.
             * Ordinary CLONE_VM publication must resolve its COW first. */
            struct ptos_clone_args shared={0};
            unsigned char *shared_stack=(unsigned char *)Malloc(32768);
            long shared_tid;
            ptest_assert_msg(shared_stack!=0,"shared clone output regression stack");
            if(shared_stack) {
                memset(shared_stack,0,32768);
                shared.flags=CLONE_VM | CLONE_COPY_STANDARD_HANDLES;
                shared.entry=private_shared_entry;
                shared.stack_base=shared_stack; shared.stack_size=32768;
                shared.child_pid=&private_outputs.pid; shared.child_tid=&private_outputs.tid;
                shared_tid=pclone_trap(&shared,sizeof(shared));
                ptest_assert_msg(shared_tid>0 && private_outputs.tid==(unsigned long)shared_tid &&
                                 private_outputs.pid>0,"PID/TID copyout resolves untouched image COW");
                if(shared_tid>0) {
                    long reaped=Pwaitpid(private_outputs.pid,0,0);
                    ptest_assert_msg((reaped>>16)==(long)private_outputs.pid &&
                                     (reaped&65535)==75,"shared clone output child completion");
                }
                ptest_assert_msg(Mfree(shared_stack)==0,"shared clone output stack cleanup");
            }
        }
        if(cycle&1){private_probe.cell=0xaabbccddUL;private_probe.heap[17]=0x61;
            if(private_probe.filemap)private_probe.filemap[11]=0x75;}
        status=Pwaitpid(child,0,0);
        if (cycle==1) (void)Syield(); /* existing scheduler retires the orphan */
        ptest_assert_msg((status>>16)==child && (status&65535)==73,"native child validates private root/TID/stack/COW");
        ptest_assert_msg(Pwaitpid(child,1,0)<0,"private PROCESS is publicly reaped once");
        ptest_assert_msg(private_probe.cell==((cycle&1)?0xaabbccddUL:0x11223344UL),"private globals isolated");
        ptest_assert_msg(private_probe.heap[17]==((cycle&1)?0x61:0x31) && private_probe.heap[4096+31]==0x42,
                         "private partial-page writes isolated in either write order");
        ptest_assert_msg(private_probe.heap[8192+45]==0,"lazy heap page independently backed");
        for(stage=0;stage<32;stage++)
            ptest_assert_msg(private_copyout[stage]==0xa5 && private_probe.heap[64+stage]==0xa5 &&
                (!private_probe.filemap || private_probe.filemap[64+stage]==0xa5),
                "syscall copyout splits image/heap/dirty-file COW without changing parent");
        if(private_probe.filemap)ptest_assert_msg(
            private_probe.filemap[11]==((cycle&1)?0x75:0x35) && private_probe.filemap[4096+13]==0x46,
            "clean/lazy file and anonymous COW mixtures isolated");
        if(private_probe.mapping) {
            ptest_assert_msg(private_probe.mapping[5]==0x21 && private_probe.mapping[4096+7]==0,
                             "mmap metadata/lazy backing and COW isolated");
        }
    }
    if(private_probe.filemap)private_probe.filemap[11]=0x35;
    private_probe.mode=-3; private_probe.cell=0x11223344UL;
    private_probe.heap[17]=0x31;
    child=pclone_trap(&args,0xc8920000UL|sizeof(args));
    ptest_assert_msg(child>0,"COW fault failure test child publishes");
    if (child>0) {
        status=Pwaitpid(child,0,0);
        (void)pclone_trap(0,0xc8920300UL);
        ptest_assert_msg((status>>16)==child && (status&65535)==0x900,
                         "COW allocation failure completes child with SIGKILL");
        ptest_assert_msg(Pwaitpid(child,1,0)<0 && private_probe.heap[17]==0x31 &&
                         private_probe.cell==0x11223344UL,"COW failure leaves parent mapping/data valid");
    }
    if(mapping>0)ptest_assert_msg(clone_test_sys6(0x17f,mapping,8192,0,0,0,0)==0,"private mmap cleanup");
    if(filemap>0)ptest_assert_msg(clone_test_sys6(0x17f,filemap,8192,0,0,0,0)==0,"private file mapping cleanup");
#ifdef TEST_WITH_MMAP
    ptest_assert_msg(Fdelete("COWFILE.TMP")==0,"private backing fixture closes exactly once");
#endif
    ptest_assert_msg(Mfree((void *)heap)==0 && Mfree(stack)==0,"private parent memory released");
    ptest_pass();
    if(!ptest_failures())conws("native independent KASPACE/COW entry probe (not Pfork): PASS\r\n");
}
#endif
static volatile int entry_ran;
static void child_entry(void *argument) { (void)argument; entry_ran = 1; }
#endif
#endif

#if defined(TEST_WITH_MULTITHREADING) && (defined(__arm__) || defined(__mc68000__) || defined(__x86_64__))
/* These are actual user continuations; Pclone cannot pass by just constructing
 * kernel identities. A blocked PROCESS wait must dispatch the child. */
long clone_registers(unsigned long seed);
#if defined(__mc68000__)
long clone_fpu_registers(unsigned long seed);
long clone_fpu_initial(void);
unsigned long clone_fpu_observed, clone_fpu_expected_iar;
#endif
static long has_fpu;
#if defined(TEST_WITH_FORK_RETURN_TEST)
long fork_return_native(void *, unsigned long);
volatile unsigned long fork_return_bad, fork_return_child_pid;
volatile unsigned long fork_return_use_fpu, fork_return_expected_iar, fork_return_expected_fpsr;
volatile unsigned long fork_return_child_sp, fork_return_parent_sp, fork_return_child_tid;
static void test_saved_return(void)
{
    unsigned char *stack = malloc(8192);
    long pid, status, pages[8], baseline, parent_tid;
    int stage, cycle;
    ptest_begin("shared-VM syscall return (not Pfork)");
    ptest_assert_msg(stack != NULL,"allocate shared-VM saved-return test stack");
    if (!stack) { ptest_pass(); return; }
#if defined(__mc68000__)
    {
        long cpu = 0;
        (void)Ssystem(S_GETCOOKIE,0x5f435055L,&cpu);
        if (cpu != 40) {
            ptest_assert_msg(fork_return_native(stack + 4096, 0) == -32L,
                             "unvalidated m68k saved-return CPU remains unsupported");
            free(stack); ptest_pass(); return;
        }
    }
    (void)Ssystem(S_GETCOOKIE,0x5f465055L,(long *)&fork_return_use_fpu);
#endif
    memset(stack, 0, 8192);
    Prusage(pages); baseline = pages[4];
    parent_tid = fork_return_native(stack + 4096, 0xfffe);
    ptest_assert_msg(parent_tid > 0,"native parent has managed THREAD identity");
    for (stage = 1; stage <= 7; stage++) {
        fork_return_bad = fork_return_child_pid = 0;
        pid = fork_return_native(stack + 4096, stage);
        ptest_assert_msg(pid == -39L,"saved-return preparation rollback returns ENSMEM");
        ptest_assert_msg(!fork_return_bad && !fork_return_child_pid,"failed preparation never executes child");
    }
    for (cycle = 0; cycle < 8; cycle++) {
        fork_return_bad = fork_return_child_pid = 0;
        pid = fork_return_native(stack + 4096, 0);
        ptest_assert_msg(pid > 0 && pid != Pgetpid(),"saved return parent gets distinct child PID");
        ptest_assert_msg(!fork_return_bad && fork_return_child_pid == (unsigned long)pid,
                         "child executed after same originating trap with preserved user state");
        ptest_assert_msg(fork_return_child_tid > 0 && fork_return_child_tid != (unsigned long)parent_tid,
                         "saved return creates a distinct native THREAD/TID");
        ptest_assert_msg(fork_return_child_sp == fork_return_parent_sp,
                         "shared-VM proof retains original user SP");
        if (pid > 0) {
            status = Pwaitpid(pid, 0, 0);
            ptest_assert_msg((status >> 16) == pid && (status & 65535) == 73,
                             "saved-return child exits and is publicly reaped once");
            ptest_assert_msg(Pwaitpid(pid, 1, 0) < 0,"saved-return child cannot be reaped twice");
        }
    }
#if defined(TEST_WITH_PRIVATE_CLONE_TEST)
    for (cycle = 0; cycle < 8; cycle++) {
        fork_return_bad = fork_return_child_pid = 0;
        pid = fork_return_native(stack + 4096, 0x8000);
        ptest_assert_msg(pid > 0 && !fork_return_bad && !fork_return_child_pid,
                         "private register continuation parent returns before child writes");
        if (pid > 0) {
            status = Pwaitpid(pid,0,0);
            ptest_assert_msg((status >> 16) == pid && (status & 65535) == 73,
                             "private same-trap child integer/condition/FPU register image preserved");
            ptest_assert_msg(!fork_return_bad && !fork_return_child_pid,
                             "private register child writes cannot change parent report");
        }
    }
    if (!ptest_failures()) conws("native private-VM syscall-return registers (not Pfork): PASS\r\n");
#endif
    Prusage(pages);
    ptest_assert_msg(pages[4] == baseline,"saved-return repeated rollback/exit restores mapped pages");
    free(stack);
    ptest_pass();
    if (!ptest_failures()) conws("native shared-VM syscall-return probe (not Pfork): PASS\r\n");
}
#endif
static unsigned long stack_trim;
static unsigned char *runnable_stacks[3];
#define RUNNABLE_STACK_SIZE 32768UL
static volatile struct clone_probe {
    long pid, parent, steps, error;
    unsigned long local;
    int mode;
    volatile long gate, done, child_pid, child_tid;
} probe __attribute__((aligned(4)));
static void probe_increment(volatile long *counter)
{
#if defined(TEST_WITH_PREEMPTION) && defined(__mc68000__)
    long observed,next;
    /* Phase C is 040-only here. CAS is indivisible, requires no USER lock
     * across an IRQ/cancellation, and these prewarmed cells are aligned/RW. */
    __asm__ volatile (
        ".chip 68020\n\t"
        "1: move.l (%3),%0\n\t"
        "move.l %0,%1\n\t"
        "addq.l #1,%1\n\t"
        "cas.l %0,%1,(%3)\n\t"
        "bne 1b"
        : "=&d"(observed),"=&d"(next),"+m"(*counter) : "a"(counter) : "cc","memory");
#elif defined(TEST_WITH_PREEMPTION)
    (void)__sync_fetch_and_add(counter,1);
#else
    (*counter)++;
#endif
}
#if defined(__x86_64__) || (defined(__arm__) && defined(__ARM_NEON))
extern long clone_irq_registers(void);
#elif defined(__mc68000__)
extern long clone_irq_registers(long fpu);
#endif
static void runnable_entry(void *argument)
{
    volatile struct clone_probe *p = argument;
    volatile unsigned long local = 0x13579bdfUL;
    int i;
#if defined(__mc68000__)
    if (has_fpu && clone_fpu_initial()) p->error |= 1;
#endif
#if defined(__x86_64__) || (defined(__arm__) && defined(__ARM_NEON))
    if (clone_irq_registers()) p->error |= 8;
#elif defined(__mc68000__)
    if (clone_irq_registers(has_fpu)) p->error |= 8;
#endif
    p->pid = Pgetpid();
    p->local = (unsigned long)&local;
    for (i = 0; i < 12; i++) {
        if (local != 0x13579bdfUL) p->error = 1;
        probe_increment(&p->steps);
#if defined(__arm__) || defined(__mc68000__)
        if (clone_registers((unsigned long)&local)) p->error |= 2;
#else
        (void)Syield(); /* x32 GP/FPU probes remain in the native MEMTEST */
#endif
#if defined(__mc68000__)
        if (has_fpu) {
            long error = clone_fpu_registers((unsigned long)&local);
            if (error) p->error |= 4 | (error << 4);
        }
#endif
    }
    if (p->mode == 1) {
        Pterm(23);
        p->error |= 8; /* A successful THREAD termination cannot return. */
    }
    if (p->mode == 3) {
        Pterm0();
        p->error |= 8;
    }
    if (p->mode == 2) *(volatile unsigned long *)0x80001000UL = 1;
}
static long launch_entry(void (*entry)(void *), unsigned flags, unsigned char *stack, int32_t *pid, int32_t *tid)
{
    struct ptos_clone_args args = {0};
    args.flags = flags;
    args.entry = entry;
    args.argument = (void *)&probe;
    args.stack_base = stack;
    args.stack_size = RUNNABLE_STACK_SIZE - stack_trim;
    args.child_pid = pid; args.child_tid = tid;
    return pclone_trap(&args, sizeof(args));
}
static long launch_probe(unsigned flags, int stack, int32_t *pid, int32_t *tid)
{
    return launch_entry(runnable_entry, flags, runnable_stacks[stack], pid, tid);
}
static void survivor_entry(void *argument)
{
    volatile struct clone_probe *p = argument;
    int i;
    for (i = 0; i < 8; i++) (void)Syield();
    p->done = 1;
    Pterm(31);
}
static void leader_entry(void *argument)
{
    volatile struct clone_probe *p = argument;
    int32_t pid = -1, tid = -1;
    long result = launch_entry(survivor_entry,CLONE_VM|CLONE_SAME_PROCESS,runnable_stacks[2],&pid,&tid);
    if (result <= 0 || pid != Pgetpid()) p->error = 1;
    p->child_tid = tid;
    /* Both identities are live here, before leader-first exit. */
    if (trap_1_wlw(0x31,0L,0) != -36L) p->error = 1;
    Pterm(17);
}
static void orphan_entry(void *argument)
{
    volatile struct clone_probe *p = argument;
    while (!p->gate) (void)Syield();
    p->done = 1;
}
static void retiring_parent(void *argument)
{
    volatile struct clone_probe *p = argument;
    int32_t pid = -1, tid = -1;
    if (launch_entry(orphan_entry,CLONE_VM,runnable_stacks[2],&pid,&tid) <= 0) p->error = 1;
    p->child_pid = pid;
}
static void gated_entry(void *argument)
{
    volatile struct clone_probe *p = argument;
    while (!p->gate) (void)Syield();
    probe_increment(&p->done);
}
/* Twelve live continuations exceed the bootstrap arena on every MMU target.
 * The trace tests actual cooperative dispatch, not a modeled ready queue. */
#define SCHEDULE_PEERS 12
#define SCHEDULE_ROUNDS 4
static struct {
    unsigned char *stack[SCHEDULE_PEERS];
    int32_t pid[SCHEDULE_PEERS], tid[SCHEDULE_PEERS];
    volatile int trace[SCHEDULE_PEERS*SCHEDULE_ROUNDS], used, error;
#if defined(TEST_WITH_PREEMPTION)
    volatile int gate, progress[SCHEDULE_PEERS];
#endif
} schedule_probe;
static void schedule_entry(void *argument)
{
    volatile unsigned long local = 0x13572468UL;
    int index, round;
    (void)argument;
    for (index=0; index<SCHEDULE_PEERS; index++)
        if ((unsigned long)&local >= (unsigned long)schedule_probe.stack[index] &&
            (unsigned long)&local < (unsigned long)(schedule_probe.stack[index]+RUNNABLE_STACK_SIZE)) break;
    if (index==SCHEDULE_PEERS) { schedule_probe.error=1; return; }
#if defined(TEST_WITH_PREEMPTION)
    while (!schedule_probe.gate) (void)Syield();
#endif
    for (round=0; round<SCHEDULE_ROUNDS; round++) {
        if (Pgetpid()!=schedule_probe.pid[index] || local!=0x13572468UL ||
            schedule_probe.used>=SCHEDULE_PEERS*SCHEDULE_ROUNDS) { schedule_probe.error=1; return; }
#if defined(TEST_WITH_PREEMPTION)
        /* A timer can interrupt between observing the selected execution and
         * its first USER store. Each worker owns its own progress cell. The
         * feature-off test below retains the strict cooperative FIFO trace. */
        schedule_probe.progress[index]=round+1;
#else
        schedule_probe.trace[schedule_probe.used++]=index;
#endif
        (void)Syield();
    }
}
static void test_scheduler_growth(void)
{
    int cycle, i, j;
    long result;
    for (i=0;i<SCHEDULE_PEERS;i++) {
        schedule_probe.stack[i]=(unsigned char *)Malloc(RUNNABLE_STACK_SIZE);
        ptest_assert_msg((long)schedule_probe.stack[i]>0,"fairness user stack allocation");
        if ((long)schedule_probe.stack[i]<=0) return;
    }
    for (cycle=0;cycle<2;cycle++) {
        schedule_probe.used=schedule_probe.error=0;
#if defined(TEST_WITH_PREEMPTION)
        schedule_probe.gate=0;
        for(i=0;i<SCHEDULE_PEERS;i++)schedule_probe.progress[i]=0;
#endif
        for (i=0;i<SCHEDULE_PEERS;i++) {
            result=launch_entry(schedule_entry,CLONE_VM|(i&1?CLONE_SAME_PROCESS:0),schedule_probe.stack[i],
                                &schedule_probe.pid[i],&schedule_probe.tid[i]);
            ptest_assert_msg(result>0 && result==schedule_probe.tid[i],"mixed PROCESS/THREAD admission beyond arena");
            if (result<=0) return;
            ptest_assert_msg((schedule_probe.pid[i]==Pgetpid())==(i&1),"scheduler preserves shared/distinct PID policy");
            for (j=0;j<i;j++) ptest_assert_msg(schedule_probe.tid[i]!=schedule_probe.tid[j],"unique live scheduler TIDs");
#if defined(TEST_WITH_PREEMPTION)
            for(j=0;j<=i;j++)
                ptest_assert_msg(!schedule_probe.progress[j],"no worker advances before admission gate opens");
#else
            ptest_assert_msg(!schedule_probe.used,"no dispatch before publication returns");
#endif
        }
#if defined(TEST_WITH_PREEMPTION)
        schedule_probe.gate=1;
#endif
        /* Block the parent; all twelve peers must progress in FIFO RR order
         * when cooperative, or finish independently with timer dispatch. */
        for (i=0;i<SCHEDULE_PEERS;i+=2) {
            result=Pwaitpid(schedule_probe.pid[i],0,0);
            ptest_assert_msg((result>>16)==schedule_probe.pid[i] && !(result&65535),"independent PROCESS completion after fair dispatch");
        }
        (void)Syield(); (void)Syield();
#if defined(TEST_WITH_PREEMPTION)
#if defined(TEST_WITH_MULTITHREADING)
        for (i=1;i<SCHEDULE_PEERS;i+=2)
            ptest_assert_msg(trap_1_wll(GEMDOS_PTHJOIN,schedule_probe.tid[i],0)==0,"timer-dispatched sibling retires after arena growth");
#endif
        ptest_assert_msg(!schedule_probe.error,"timer dispatch preserves all mixed worker identities");
        for(i=0;i<SCHEDULE_PEERS;i++)
            ptest_assert_msg(schedule_probe.progress[i]==SCHEDULE_ROUNDS,"all twelve mixed workers complete every round under timer dispatch");
#else
        ptest_assert_msg(!schedule_probe.error && schedule_probe.used==SCHEDULE_PEERS*SCHEDULE_ROUNDS,"all independent and sibling continuations progress");
        for (i=0;i<SCHEDULE_PEERS*SCHEDULE_ROUNDS;i++)
            ptest_assert_msg(schedule_probe.trace[i]==i%SCHEDULE_PEERS,"one circular round-robin across arena growth");
#if defined(TEST_WITH_MULTITHREADING)
        for (i=1;i<SCHEDULE_PEERS;i+=2)
            ptest_assert_msg(trap_1_wll(GEMDOS_PTHJOIN,schedule_probe.tid[i],0)==0,"late sibling join after safe root reclaim");
#endif
#endif /* cooperative trace / timer progress */
    }
    for (i=0;i<SCHEDULE_PEERS;i++) ptest_assert_msg(Mfree(schedule_probe.stack[i])==0,"repeated fair dispatch releases stack holds");
    conws("native scheduler growth and mixed PROCESS/THREAD round-robin: tested\r\n");
}
static void test_lifecycle(void)
{
    int32_t pid = -1, tid = -1;
    long status, result;
    int i, made;
    unsigned char *stacks[12];
#if defined(__mc68000__)
    {
        long output = Malloc(8192);
        ptest_assert_msg(output > 0,"cross-page output allocation");
        if (output > 0) {
            int32_t *crossing = (int32_t *)(output + 4094);
            *(volatile char *)output = 0;
            *(volatile char *)(output+4096) = 0;
            *crossing = -99;
            probe.steps = probe.error = 0; probe.mode = 0;
            result = launch_entry(runnable_entry,CLONE_VM,runnable_stacks[0],crossing,&tid);
            ptest_assert_msg(result > 0 && *crossing > 0,"native two-byte-aligned cross-page PID publication");
            if (result > 0) {
                status = Pwaitpid(*crossing,0,0);
                ptest_assert_msg((status >> 16) == *crossing && !(status & 65535),"cross-page published PID waits correctly");
            }
            ptest_assert_msg(Mfree((void *)output) == 0,"cross-page output lease released");
        }
    }
#endif
    probe.done = probe.error = 0;
    result = launch_entry(leader_entry,CLONE_VM,runnable_stacks[0],&pid,&tid);
    ptest_assert_msg(result > 0,"leader-exit PROCESS created");
    if (result <= 0) return;
    status = Pwaitpid(pid,0,0);
    ptest_assert_msg((status >> 16) == pid && (status & 65535) == 31 && probe.done && !probe.error,
                     "leader Pterm must preserve survivor; last thread completes PID once");
    ptest_assert_msg(Pwaitpid(pid,1,0) == -33L,"PROCESS zombie can only be consumed once");
    probe.done = probe.error = probe.gate = 0;
    result = launch_entry(retiring_parent,CLONE_VM,runnable_stacks[0],&pid,&tid);
    ptest_assert_msg(result > 0,"orphan controller created");
    if (result <= 0) return;
    status = Pwaitpid(pid,0,0);
    ptest_assert_msg((status >> 16) == pid && !(status & 65535) && !probe.done && !probe.error,
                     "controller may retire while shared-VM child remains blocked");
    probe.gate = 1;
    for (i = 0; i < 64 && !probe.done; i++) (void)Syield();
    (void)Syield(); (void)Syield();
    ptest_assert_msg(probe.done && Pwaitpid(probe.child_pid,1,0) == -33L,
                     "orphan must finish without misdirecting completion to grandparent");
    test_scheduler_growth();
    probe.done = probe.gate = 0;
    for (made = 0; made < 12; made++) {
        long memory = Malloc(RUNNABLE_STACK_SIZE);
        ptest_assert_msg(memory > 0,"growable scheduler stack allocation");
        if (memory <= 0) break;
        stacks[made] = (unsigned char *)memory;
        pid = tid = -99;
        result = launch_entry(gated_entry,CLONE_VM|CLONE_SAME_PROCESS,stacks[made],&pid,&tid);
        if (result <= 0) {
            ptest_assert_msg(pid == -99 && tid == -99,
                             "failed growing publication must preserve output sentinels");
            ptest_assert_msg(Mfree(stacks[made]) == 0,"failed publication must release stack hold");
            break;
        }
        ptest_assert_msg(Mfree(stacks[made]) < 0,"runnable user stack cannot be freed");
    }
    ptest_assert_msg(made == 12 && !probe.done,"scheduler grows beyond bootstrap arena before dispatch");
    probe.gate = 1;
    for (i = 0; i < 64 && probe.done < made; i++) (void)Syield();
    (void)Syield(); (void)Syield();
    ptest_assert_msg(probe.done == made,"all published siblings finish after arena growth");
    for (i = 0; i < made; i++)
        ptest_assert_msg(Mfree(stacks[i]) == 0,"root reap releases each stack once");
}
#if defined(TEST_WITH_MULTITHREADING)
static struct {
    int32_t target, a, b, leader, survivor;
    volatile long gate, done, entered, result_a, result_b, status_a, error, spawned;
    void *output;
    long file;
    char cwd[128];
} joins;
static long join_tid(long tid, int32_t *status)
{
    return trap_1_wll(GEMDOS_PTHJOIN,tid,(long)status);
}
static void join_target(void *argument)
{
    (void)argument;
    while (!joins.gate) (void)Syield();
    Pterm(57);
}
static void join_a(void *argument)
{
    int32_t status = -1;
    (void)argument;
    if (join_tid(joins.a,0) != -22L) joins.error = 1;
    joins.entered = 1;
    joins.result_a = join_tid(joins.target,&status);
    joins.status_a = status;
}
static void join_b(void *argument)
{
    (void)argument;
    joins.result_b = join_tid(joins.target,0);
    joins.done = 1;
}
static void join_after_leader(void *argument)
{
    (void)argument;
    joins.spawned++;
    Pterm0();
    joins.error = 1;
}
static void join_survivor(void *argument)
{
    int32_t status = -1, pid = -1, tid = -1;
    char cwd[128], contents[2];
    long original_pid = Pgetpid();
    (void)argument;
    if (join_tid(joins.leader,&status) || status != 37) joins.error = 1;
    if (Dgetpath(cwd,3) || strcmp(cwd,joins.cwd)) joins.error |= 2;
    if (Fread(joins.file,2,contents) != 2 || contents[0] != 'O' || contents[1] != 'K')
        joins.error |= 4;
    if (Fclose(joins.file)) joins.error |= 8;
    /* The stopped leader is joined before creating another live member. */
    if (launch_entry(join_after_leader,CLONE_VM|CLONE_SAME_PROCESS,
                     runnable_stacks[1],&pid,&tid) <= 0 || pid != original_pid)
        joins.error |= 16;
    else if (join_tid(tid,&status) || status || joins.spawned != 1 ||
             Pgetpid() != original_pid) joins.error |= 32;
    Pterm(53);
    joins.error = 1;
}
static void join_leader(void *argument)
{
    int32_t pid;
    (void)argument;
    joins.file = Fcreate("C:\\PH4JOIN.TMP",0);
    (void)Dcreate("C:\\TESTS");
    if (joins.file < 6 || Fwrite(joins.file,2,"OK") != 2 ||
        Fseek(0,joins.file,0) != 0 || Dsetpath("C:\\TESTS") ||
        Dgetpath(joins.cwd,3) ||
        (strcmp(joins.cwd,"TESTS") && strcmp(joins.cwd,"\\TESTS"))) {
        joins.error = 1;
        return;
    }
    if (launch_entry(join_survivor,CLONE_VM|CLONE_SAME_PROCESS,runnable_stacks[2],&pid,&joins.survivor) <= 0)
        joins.error = 1;
    Pterm(37);
}
static void join_cycle_a(void *argument)
{
    (void)argument;
    while (!joins.gate) (void)Syield();
    joins.result_a = join_tid(joins.b,0);
}
static void join_cycle_b(void *argument)
{
    (void)argument;
    while (!joins.gate) (void)Syield();
    joins.result_b = join_tid(joins.a,0);
}
static void join_revoke_output(void *argument)
{
    (void)argument;
    if (Mfree(joins.output)) joins.error = 1;
    Pterm(41);
}
static void test_joins(void)
{
    int32_t pid, tid, status;
    int mode, cycle, spin;
    long result;
#if defined(TEST_WITH_MMAP)
    long readonly_output = clone_test_sys6(GEMDOS_MMAP,0,4096,PROT_READ|PROT_WRITE,
                                          MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    ptest_assert_msg(readonly_output > 0,"join read-only output fixture allocated");
    if (readonly_output <= 0) return;
    *(int32_t *)readonly_output = -99;
    ptest_assert_msg(clone_test_sys6(GEMDOS_MPROT,readonly_output,4096,PROT_READ,0,0,0) == 0,
                     "join output fixture explicitly made read-only");
#endif
    ptest_assert_msg(join_tid(0,0) == -20L && join_tid(-1,0) == -20L &&
                     join_tid(0x7fffffffL,0) == -20L,"invalid/dead TIDs return ESRCH");
    for (cycle = 0; cycle < 3; cycle++) for (mode = 0; mode < 4; mode++) {
        probe.mode = mode; probe.steps = probe.error = 0;
        result = launch_probe(CLONE_VM|CLONE_SAME_PROCESS,0,&pid,&tid);
        ptest_assert_msg(result > 0,"joinable sibling created");
        if (result <= 0) return;
        status = -99;
        ptest_assert_msg(join_tid(tid,(int32_t *)((unsigned char *)&status+1)) == -40L && status == -99,
                         "unaligned join output is unchanged and keeps target joinable");
#if defined(TEST_WITH_MMAP)
        ptest_assert_msg(join_tid(tid,(int32_t *)readonly_output) == -40L &&
                         *(int32_t *)readonly_output == -99,
                         "read-only join output is unchanged and keeps target joinable");
#endif
        ptest_assert_msg(join_tid(tid,(int32_t *)0x80001000UL) == -40L,"bad join output keeps target joinable");
        if (cycle == 1) {
            for (spin=0; spin<128 && probe.steps<12; spin++) (void)Syield();
            (void)Syield(); (void)Syield(); /* join after execution-stack reap */
        }
        ptest_assert_msg(join_tid(tid,&status) == 0 && status == (mode==1 ? 23 : mode==2 ? 65535L : 0),
                         "join return/Pterm/Pterm0/fault status after safe reap");
        ptest_assert_msg(!probe.error && probe.steps == 12,"joining preserves actual execution context");
        ptest_assert_msg(join_tid(tid,0) == -20L,"one successful TID reaper");
    }
    joins.gate = joins.done = joins.entered = joins.error = 0;
    ptest_assert_msg(launch_entry(join_target,CLONE_VM|CLONE_SAME_PROCESS,runnable_stacks[0],&pid,&joins.target)>0,"join target created");
    ptest_assert_msg(launch_entry(join_a,CLONE_VM|CLONE_SAME_PROCESS,runnable_stacks[1],&pid,&joins.a)>0,"first joiner created");
    ptest_assert_msg(launch_entry(join_b,CLONE_VM|CLONE_SAME_PROCESS,runnable_stacks[2],&pid,&joins.b)>0,"competing joiner created");
    for (cycle=0; cycle<64 && !joins.done; cycle++) (void)Syield();
    ptest_assert_msg(joins.done && joins.entered && joins.result_b==-36L && !joins.error,"exclusive join claim and self rejection");
    ptest_assert_msg(join_tid(joins.target,0)==-36L,"another joiner cannot steal a live claim");
    joins.gate=1;
    ptest_assert_msg(join_tid(joins.a,0)==0 && join_tid(joins.b,0)==0 && joins.result_a==0 && joins.status_a==57,
                     "blocked joiner wakes with correct status");
    ptest_assert_msg(join_tid(joins.target,0)==-20L,"competing target consumed once");
    /* A timer can run either sibling first, even before both launches
     * finish. Publish the TIDs together and check for rejection on either edge. */
    joins.gate=0;
    joins.result_a=joins.result_b=1;
    ptest_assert_msg(launch_entry(join_cycle_a,CLONE_VM|CLONE_SAME_PROCESS,runnable_stacks[0],&pid,&joins.a)>0,"cycle A created");
    ptest_assert_msg(launch_entry(join_cycle_b,CLONE_VM|CLONE_SAME_PROCESS,runnable_stacks[1],&pid,&joins.b)>0,"cycle B created");
    joins.gate=1;
    for (cycle=0;cycle<64 && (joins.result_a==1 || joins.result_b==1);cycle++) (void)Syield();
    ptest_assert_msg((joins.result_a==0 && joins.result_b==-22L) ||
                     (joins.result_b==0 && joins.result_a==-22L),"cyclic join is rejected");
    if (joins.result_a==0 || joins.result_b==0) {
        tid = joins.result_a==0 ? joins.a : joins.b;
        ptest_assert_msg(join_tid(tid,0)==0,"cycle rejection lets survivor finish");
    }
    joins.output=(void *)Malloc(4096);
    ptest_assert_msg((long)joins.output>0,"revocable join output allocated");
    if ((long)joins.output>0) {
        *(int32_t *)joins.output=-99;
        joins.error=0;
        ptest_assert_msg(launch_entry(join_revoke_output,CLONE_VM|CLONE_SAME_PROCESS,runnable_stacks[0],&pid,&tid)>0,"output revoker created");
        ptest_assert_msg(join_tid(tid,joins.output)==-40L && !joins.error,"copyout revalidated after blocked wait");
        ptest_assert_msg(join_tid(tid,&status)==0 && status==41,"failed copyout releases claim without consuming status");
    }
    joins.error=joins.spawned=0;
    ptest_assert_msg(launch_entry(join_leader,CLONE_VM,runnable_stacks[0],&pid,&joins.leader)>0,"joinable leader PROCESS created");
    ptest_assert_msg(join_tid(joins.leader,0)==-20L,"TID join does not substitute for a different PROCESS wait");
    result=Pwaitpid(pid,0,0);
    if (joins.error) printf("leader join resources: error=%ld status=%lx spawned=%ld cwd=%s\r\n",
                            joins.error,result,joins.spawned,joins.cwd);
    ptest_assert_msg((result>>16)==pid && (result&65535)==53 && !joins.error,"survivor joins leader, creates and joins new THREAD before final PROCESS completion");
    ptest_assert_msg(joins.spawned == 1,"leader retirement preserves CWD/file resources and new same-PROCESS membership");
    ptest_assert_msg(Fdelete("C:\\PH4JOIN.TMP") == 0,"final THREAD leaves no open leader file");
#if defined(TEST_WITH_MMAP)
    ptest_assert_msg(clone_test_sys6(GEMDOS_MUNMAP,readonly_output,4096,0,0,0,0) == 0,
                     "join read-only fixture ownership released");
#endif
    conws("native Pthjoin execution: tested\r\n");
}
#endif
#if defined(TEST_WITH_MULTITHREADING)
#ifndef TEST_NATIVE_ELF_ENTRY
static const char group_env[2]={0,0};
#endif
static struct {
    volatile long mode, ready, requested, error, returned, peer_done, peer_go, child_go, child_done, atexit_calls;
    volatile long session, window, wait_done, wait_armed, resume_allowed;
    int anchored; /* modes 1/2: the Pexec(0) chain runs as anchors (#1015) */
    int32_t target, joiner, killer, nested, wait_child;
    unsigned char *stack[6];
} group;
static void group_ready_bit(long bit)
{
#if defined(TEST_WITH_PREEMPTION) && (defined(__arm__) || defined(__x86_64__))
    (void)__sync_fetch_and_or(&group.ready,bit);
#else
    group.ready|=bit; /* cooperative, or one memory-OR on the single-CPU m68k */
#endif
}
#if defined(TEST_WITH_CUIS_WAIT_TEST)
static long wait_admission(long tid)
{
    return pclone_trap((void *)(uintptr_t)tid,KSCHED_TEST_WAIT_ADMISSION);
}
#endif
static long term_group(short status) { return trap_1_ww(GEMDOS_PTERMGRP,status); }
static void group_mark(const char *name)
{
    char path[32];
    long h;
    sprintf(path,"C:\\%s",name); h=Fcreate(path,0);
    if (h>=0) (void)Fclose(h);
}
static int group_exists(const char *name)
{
    char path[32];
    long h;
    sprintf(path,"C:\\%s",name); h=Fopen(path,0);
    if (h<0) return 0;
    (void)Fclose(h); return 1;
}
#if defined(__x86_64__) && defined(TEST_WITH_CUIS)
static long native_cuis(unsigned fn, long handle, unsigned long long value)
{
    register unsigned long long ax __asm__("rax")=(0x103ULL<<32)|fn;
    register unsigned long long di __asm__("rdi")=(unsigned long)handle;
    register unsigned long long si __asm__("rsi")=value;
    __asm__ volatile ("syscall" : "+a"(ax) : "r"(di), "r"(si) : "rcx","r11","memory","cc");
    return (long)ax;
}
static long native_cuis5(unsigned fn, long a, long b, long c, long d, long e)
{
    register unsigned long long ax __asm__("rax")=(0x103ULL<<32)|fn;
    register unsigned long long di __asm__("rdi")=(long long)a;
    register unsigned long long si __asm__("rsi")=(long long)b;
    register unsigned long long dx __asm__("rdx")=(long long)c;
    register unsigned long long r10 __asm__("r10")=(long long)d;
    register unsigned long long r8 __asm__("r8")=(long long)e, r9 __asm__("r9")=0;
    __asm__ volatile ("syscall" : "+a"(ax) : "r"(di),"r"(si),"r"(dx),"r"(r10),"r"(r8),"r"(r9) : "rcx","r11","memory","cc");
    return (long)ax;
}


/* Window mutation may meet the desktop's public display lease. A timer can
 * legally schedule this fixture inside that lease; EAGAIN is retryable. */
static long group_window(unsigned fn,long a,long b,long c,long d,long e)
{
#if defined(TEST_WITH_PREEMPTION)
    unsigned long start=(unsigned long)Ssystem(S_GETLVAL,0x4baL,0L);
    long result;
    do {
        result=native_cuis5(fn,a,b,c,d,e);
        if(result!=-326L)return result;
        (void)Syield();
    }while((unsigned long)Ssystem(S_GETLVAL,0x4baL,0L)-start<1000UL);
    return result;
#else
    return native_cuis5(fn,a,b,c,d,e);
#endif
}

#if defined(TEST_WITH_MULTITHREADING)
static long native_cuis6(unsigned fn, unsigned long long a, unsigned long long b,
                         unsigned long long c, unsigned long long d,
                         unsigned long long e, unsigned long long f)
{
    register unsigned long long ax __asm__("rax")=(0x103ULL<<32)|fn;
    register unsigned long long di __asm__("rdi")=a, si __asm__("rsi")=b;
    register unsigned long long dx __asm__("rdx")=c, r10 __asm__("r10")=d;
    register unsigned long long r8 __asm__("r8")=e, r9 __asm__("r9")=f;
    __asm__ volatile ("syscall" : "+a"(ax) : "r"(di),"r"(si),"r"(dx),"r"(r10),"r"(r8),"r"(r9) : "rcx","r11","memory","cc");
    return (long)ax;
}
static long native_poll_arm(long session, CUIS_POLL_REQUEST *request)
{
    long fd=native_cuis(CUIS_ENDPOINT_FD,session,CUIS_FD_ACQUIRE);
    long result;

    if (fd<0) return fd;
    request->size=sizeof(*request);
    request->session=(ULONG)session+1;
    result=Fcntl(fd,(long)(uintptr_t)request,CUIS_FD_ARM);
    return result<0?result:fd;
}

static long native_poll_commit(long fd, const CUIS_POLL_REQUEST *request, CUIS_POLL_RESULT *event)
{
    CUIS_POLL_COMMIT commit={request->generation,(uintptr_t)event};
    long result=Fcntl(fd,(long)(uintptr_t)&commit,CUIS_FD_COMMIT);

    return result==-37L?-36L:result;
}

static long native_poll_finish(long fd, const CUIS_POLL_REQUEST *request, CUIS_POLL_RESULT *event)
{
    PTOS_BOUND_POLLFD descriptor={{fd,PTOS_POLLIN,0},request->binding};
    long result;

    if (!request->binding || !request->generation) return -36L;
    if (!request->window_events && (request->events & CUIS_READY_TIMER) &&
        !request->milliseconds && !(request->initial_events & ~CUIS_READY_TIMER))
        (void)Syield();
    do {
        result=trap_1_wllll(GEMDOS_FPOLL_TIME64,(long)(uintptr_t)&descriptor,PTOS_POLL_BINDINGS|1UL,-1L,-1L);
        if (result<=0 || descriptor.pollfd.revents != PTOS_POLLIN) {
            if (result>=0) result=-36L;
            break;
        }
        result=native_poll_commit(fd,request,event);
        if (result==sizeof(*event) && event->generation==request->generation)
            return event->events;
    } while (result==-326L);
    (void)Fcntl(fd,(long)(uintptr_t)&request->generation,CUIS_FD_DISARM);
    return result<0?result:-36L;
}

static long native_poll_interest(long session, CUIS_POLL_REQUEST *request, CUIS_POLL_RESULT *event)
{
    long fd=native_poll_arm(session,request);

    return fd<0?fd:native_poll_finish(fd,request,event);
}

static void native_test_end(long session)
{
    (void)native_cuis(CUIS_ENDPOINT_FD,session,CUIS_FD_RELEASE);
    (void)native_cuis(CUIS_SESSION_END,session,0);
}

static long native_session_wait(long session, ULONG minimum, ULONG events, ULONG milliseconds,
                                ULONG clicks, ULONG right, CUIS_POLL_RESULT *event)
{
    CUIS_POLL_REQUEST request={0};
    CUIS_POLL_RESULT scratch;

    request.minimum=minimum; request.events=events; request.milliseconds=milliseconds;
    if (clicks) {
        request.button_mask=1; request.button_state=1; request.clicks=clicks;
    }
    if (right) {
        request.observer_count=1; request.observers[0]=right;
    }
    return native_poll_interest(session,&request,event?event:&scratch);
}
static int input_wait_admitted(long tid)
{
#if defined(TEST_WITH_CUIS_WAIT_TEST)
    unsigned long start=(unsigned long)Ssystem(S_GETLVAL,0x4baL,0L);
    long state;

    do {
        state=wait_admission(tid);
        if (state) return state==1;
        (void)Syield();
    } while ((unsigned long)Ssystem(S_GETLVAL,0x4baL,0L)-start<1000UL);
    return 0;
#else
    (void)tid;
    return 1;
#endif
}

static long launch_observed_input_child(long session, const char *role, long *alias)
{
    static const char path[] = "C:\\GROUPCH.TOS";
    const char *const argv[] = { path, role, 0 };
    const char *const environment[] = { 0 };
    PEXECVE_LAUNCH request = {0};
    long fd = native_cuis6(CUIS_STREAM_RECEIPT, session, CUIS_RECEIPT_RESERVE_FD,
                           CUIS_RECEIPT_OBSERVE, 0, 0, 0);
    long pid;

    if (fd < 0) return fd;
    request.path = (ULONG)(uintptr_t)path;
    request.argv = (ULONG)(uintptr_t)argv;
    request.envp = (ULONG)(uintptr_t)environment;
    request.process_fd = fd;
    pid = trap_1_wwlll(GEMDOS_PEXECVE, PEXECVE_START_ATTRS, (long)&request, sizeof(request), 0);
    if (alias && pid > 0) *alias = fd;
    else (void)native_cuis6(CUIS_STREAM_RECEIPT, session, CUIS_RECEIPT_FINISH_LAUNCH, fd, 0, 0, 0);
    return pid;
}

#if defined(TEST_WITH_CUIS_WAIT_TEST)
static struct {
    long waiter, descriptor, result;
} receipt_close_probe;

static void close_while_receipt_waits(void *argument)
{
    (void)argument;
    receipt_close_probe.result = -1;
    if (input_wait_admitted(receipt_close_probe.waiter))
        receipt_close_probe.result = Fclose((short)receipt_close_probe.descriptor);
}

static void test_native_receipt_close(void)
{
    CUIS_PROCESS_RECEIPT receipt = {0};
    int32_t peer_pid, tid, status;
    long session, child, result, descriptor = -1;

    (void)Fdelete("C:\\CLOSEGO.ON");
    session = native_cuis(CUIS_SESSION_START,0,0);
    ptest_assert_msg(session >= 0, "open endpoint for native process descriptor receipt");
    if (session < 0) return;
    child = launch_observed_input_child(session, "C", &descriptor);
    ptest_assert_msg(child > 0 && descriptor >= 0, "launch an observed PROCESS while retaining its raw alias");
    if (child > 0) {
        receipt_close_probe.waiter = wait_admission(0);
        receipt_close_probe.descriptor = descriptor;
        result = launch_entry(close_while_receipt_waits, CLONE_VM | CLONE_SAME_PROCESS,
                              runnable_stacks[0], &peer_pid, &tid);
        ptest_assert_msg(result > 0, "start sibling closer for blocked implicit receipt wait");
        if (result > 0) {
            result = native_session_wait(session, 0, CUIS_READY_CHILD | CUIS_READY_TIMER, 150, 0, 0, NULL);
            ptest_assert_msg(result == CUIS_READY_TIMER, "closing the alias does not abandon the receipt");
            ptest_assert_msg(join_tid(tid, &status) == 0 && !status && !receipt_close_probe.result,
                             "sibling closed the exact descriptor while the owner waited");
        }
        ptest_assert_msg(Pwaitpid((short)child, 1, 0) == 0, "closing the alias leaves the independent child running");
        group_mark("CLOSEGO.ON");
        result = Pwaitpid((short)child, 0, 0);
        ptest_assert_msg((result >> 16) == child && (result & 65535) == 19,
                         "independent public wait reaps the released child");
        ptest_assert_msg(native_cuis6(CUIS_STREAM_RECEIPT, session, CUIS_RECEIPT_NEXT_COMPLETION,
                         (uintptr_t)&receipt, sizeof(receipt), 0, 0) == 1 &&
                         receipt.completion.pid == child && receipt.completion.status == 19,
                         "endpoint owns completion even after close and public reaping");
        (void)Fdelete("C:\\CLOSEGO.ON");
    }
    native_test_end(session);
}

static struct {
    long session, alias, child;
    int start;
} receipt_publisher;

static void exit_receipt_publisher(void *argument)
{
    (void)argument;
    if (receipt_publisher.start)
        receipt_publisher.child = launch_observed_input_child(receipt_publisher.session, "R", &receipt_publisher.alias);
    else
        receipt_publisher.alias = native_cuis6(CUIS_STREAM_RECEIPT, receipt_publisher.session,
                                               CUIS_RECEIPT_RESERVE_FD, CUIS_RECEIPT_OBSERVE, 0, 0, 0);
}

static void test_native_receipt_publisher_exit(void)
{
    CUIS_PROCESS_RECEIPT record = {0};
    PROCESS_COMPLETION snapshot;
    int32_t pid, tid, status;
    long result, session;
    int start;

    session = native_cuis(CUIS_SESSION_START,0,0);
    ptest_assert_msg(session >= 0, "open endpoint for publisher retirement");
    if (session < 0) return;
    receipt_publisher.session = session;
    for (start = 0; start <= 1; start++) {
        receipt_publisher.start = start;
        receipt_publisher.alias = receipt_publisher.child = -1;
        result = launch_entry(exit_receipt_publisher, CLONE_VM | CLONE_SAME_PROCESS,
                              runnable_stacks[0], &pid, &tid);
        ptest_assert_msg(result > 0, "start a non-anchor receipt publisher");
        if (result <= 0) break;
        ptest_assert_msg(join_tid(tid, &status) == 0 && !status && receipt_publisher.alias >= 0,
                         "publisher retires before finishing its reservation");
        ptest_assert_msg(Fcntl((short)receipt_publisher.alias, (long)(uintptr_t)&snapshot, PFD_INFO) < 0,
                         "publisher retirement closes its exact alias");
        if (start && receipt_publisher.child > 0) {
            result = Pwaitpid((short)receipt_publisher.child, 0, 0);
            ptest_assert_msg((result >> 16) == receipt_publisher.child && (result & 65535) == 19,
                             "publisher retirement leaves the admitted child waitable");
        }
        result = native_cuis6(CUIS_STREAM_RECEIPT, session, CUIS_RECEIPT_NEXT_COMPLETION,
                              (uintptr_t)&record, sizeof(record), 0, 0);
        ptest_assert_msg(start ? result == 1 && receipt_publisher.child > 0 &&
                         record.completion.pid == receipt_publisher.child && record.completion.status == 19 : result == 0,
                         "publisher retirement discards a vacant slot and preserves a bound completion");
    }
    native_test_end(session);
}
#endif

static long wait_for_input_child(long session)
{
    return native_session_wait(session, 0, CUIS_READY_BUTTON | CUIS_READY_CHILD | CUIS_READY_TIMER,
                               5000, 2, 0, NULL);
}

static struct {
    volatile long error, first_tick, second_tick, released, checked_before_wait, adopting;
    long session, child, leader;
} native_resume;
static void native_resume_peer(void *argument)
{
    long x,y,buttons,modifiers;
    (void)argument;
#if defined(TEST_WITH_CUIS_WAIT_TEST)
    /* Force one observation while the leader can only be running or
     * parked in Syield. This observation must grant no input admission. */
    if (wait_admission(native_resume.leader)!=0) { native_resume.error=1; return; }
    native_resume.checked_before_wait=1;
#endif
    if (!input_wait_admitted(native_resume.leader)) { native_resume.error=1; return; }
    conws("CUIS resume first: READY\r\n");
    do {
        if (native_cuis5(33,native_resume.session,(long)&x,(long)&y,(long)&buttons,(long)&modifiers)) {
            native_resume.error=1; return;
        }
        if (!(buttons&1)) (void)Syield();
    } while (!(buttons&1));
    native_resume.first_tick=Ssystem(S_GETLVAL,0x4baL,0L);
    native_resume.child=launch_observed_input_child(native_resume.session, "3", NULL);
    if (native_resume.child<=0) { native_resume.error=1; return; }
    do {
        if (native_cuis5(33,native_resume.session,(long)&x,(long)&y,(long)&buttons,(long)&modifiers)) { native_resume.error=1; return; }
        if (buttons&1) (void)Syield();
    } while (buttons&1);
    /* A second press must leave both peers time to sample the release. */
    native_resume.released=1;
#if defined(TEST_WITH_CUIS_WAIT_TEST)
    while (!native_resume.adopting && !native_resume.error) (void)Syield();
    if (native_resume.error || !input_wait_admitted(native_resume.leader)) {
        native_resume.error=1; return;
    }
    conws("CUIS resume adopt: READY\r\n");
#endif
    do {
        if (native_cuis5(33,native_resume.session,(long)&x,(long)&y,(long)&buttons,(long)&modifiers)) { native_resume.error=1; return; }
        if (!(buttons&1)) (void)Syield();
    } while (!(buttons&1));
    native_resume.second_tick=Ssystem(S_GETLVAL,0x4baL,0L);
    conws("CUIS resume second: READY\r\n");
}
static struct {
    volatile long mode, ready, go, error, replacement, requested, returned;
    long session, peer_session, parent_pid, parent_client, peer_client, writer;
    unsigned char *data, *output, *late;
} native_stream;
static const unsigned char stream_group_packet[16]={0x61,0x72,0x34,0x85};

#if defined(TEST_WITH_CUIS_WAIT_TEST)
enum { RAW_WAIT_ADMITTED=1, RAW_WAIT_GROUP_EXIT };

static int stream_wait_admitted(long tid,int expected)
{
    ULONG start=(ULONG)Ssystem(S_GETLVAL,0x4baL,0L);
    do {
        long state=pclone_trap((void *)(uintptr_t)tid,KSCHED_TEST_RAW_WAIT_ADMISSION);
        if (state==expected) return 1;
        if (state<0 || native_stream.error) return 0;
        (void)Syield();
    } while ((ULONG)Ssystem(S_GETLVAL,0x4baL,0L)-start<1000UL);
    return 0;
}
#endif

static long stream_call(unsigned fn,long session,void *data,long length,long block,long *sender)
{
    return native_cuis6(fn,(unsigned long)session,(unsigned long)data,(unsigned long)length,
                        (unsigned long)block,(unsigned long)sender,0);
}
static long stream_snapshot(long session, void *data, long length, long *sender)
{
    CUIS_STREAM_STATE state;
    CUIS_STREAM_REQUEST request = { 0,(uintptr_t)data,(uintptr_t)&state,length,
                                    (ULONG)session+1,CUIS_STREAM_SNAPSHOT,0 };
    long fd = native_cuis(CUIS_ENDPOINT_FD,session,CUIS_FD_ACQUIRE), result;

    if (fd < 0) return fd;
    result = Fcntl(fd,(long)(uintptr_t)&request,CUIS_FD_STREAM);
    if (native_cuis(CUIS_ENDPOINT_FD,session,CUIS_FD_RELEASE) < 0) return -36L;
    if (result < 0) return result;
    if (sender) *sender = state.sender;
    return length ? result : (long)state.queued;
}
static long stream_client_id(long session)
{
    CUIS_PEER_STATE state;
    if (native_cuis6(CUIS_PEER_QUERY,session,session,CUIS_PEER_BY_ENDPOINT,(uintptr_t)&state,0,0)) return -1;
    return (long)state.client_id;
}
static void stream_native_peer(void *argument)
{
    long sender=-1,rc;
    (void)argument;
    if (native_stream.mode==0) {
        if (stream_call(30,native_stream.session,native_stream.data,1,0,0)!=-36L ||
            stream_call(31,native_stream.session,native_stream.output,16,0,&sender)!=16 ||
            sender!=native_stream.parent_client || native_stream.output[0]!=0x35) native_stream.error=1;
        native_stream.data[0]=99;
    } else if (native_stream.mode==1) {
        long own=native_cuis(0,0,0);
        native_stream.peer_client=stream_client_id(own);
        if (own<0 || native_stream.peer_client<=0 || stream_call(30,native_stream.session,native_stream.data,16,0,0)!=16) native_stream.error=1;
    } else if (native_stream.mode==2 || native_stream.mode==3 || native_stream.mode==6) {
        native_stream.peer_session=native_cuis(0,0,0);
        if (native_stream.peer_session<0) native_stream.error=1;
        native_stream.ready=1;
        while (!native_stream.go) (void)Syield();
        if (native_stream.mode==6) return; /* PROCESS exit retires the retained receiver. */
        if (native_stream.mode==3) {
            if (native_cuis(2,native_stream.peer_session,0)) native_stream.error=1;
            native_stream.replacement=native_cuis(0,0,0);
            if (native_stream.replacement<=native_stream.peer_session ||
                stream_snapshot(native_stream.replacement,0,0,0)!=0) native_stream.error=1;
            native_stream.ready=2;
        }
        while (native_stream.go!=2) (void)Syield();
        rc=stream_snapshot(native_stream.mode==3?native_stream.replacement:native_stream.peer_session,0,0,0);
        if (rc!=(native_stream.mode==3?0:65536L)) native_stream.error=1;
        if (native_stream.mode==2 &&
            (stream_call(31,native_stream.peer_session,native_stream.output,4,0,&sender)!=4 ||
             sender!=native_stream.parent_client)) native_stream.error=1;
    } else if (native_stream.mode==4) {
        if (stream_call(31,native_stream.session,native_stream.output,1,0,0)!=-36L ||
            stream_snapshot(native_stream.session,native_stream.output,1,0)!=-36L) native_stream.error=1;
        if (native_cuis(2,native_stream.session,0)) native_stream.error=1;
        native_stream.replacement=native_cuis(0,0,0);
        if (native_stream.replacement<=native_stream.session ||
            stream_snapshot(native_stream.replacement,0,0,0)!=0) native_stream.error=1;
    } else if (native_stream.mode==5) {
        if (stream_call(31,native_stream.session,native_stream.output,1,0,0)!=-36L ||
            Mfree(native_stream.late)!=0) native_stream.error=1;
        native_stream.late=0;
        if (stream_call(30,native_stream.session,native_stream.data,16,0,0)!=16) native_stream.error=1;
    }
}
static void stream_native_retire_writer(void *argument)
{
    (void)argument;
    if (stream_call(30,native_stream.peer_session,native_stream.data,1,0,0)!=-36L ||
        native_cuis(2,native_stream.session,0)) native_stream.error=1;
    native_stream.replacement=native_cuis(0,0,0);
    if (native_stream.replacement<=native_stream.session) native_stream.error=1;
}
static void stream_native_killer(void *argument)
{
    (void)argument;
#if defined(TEST_WITH_CUIS_WAIT_TEST)
    if (!stream_wait_admitted(native_stream.writer,RAW_WAIT_ADMITTED)) native_stream.error=1;
#endif
    native_stream.requested=1;
    (void)term_group(73);
    native_stream.error=1;
}
static void stream_native_group(void *argument)
{
    int32_t pid,tid;
    long own=native_cuis(0,0,0);
    native_stream.peer_client=stream_client_id(own);
    (void)argument;
#if defined(TEST_WITH_CUIS_WAIT_TEST)
    native_stream.writer=wait_admission(0);
#endif
    if (own<0 || stream_call(30,native_stream.session,native_stream.data,32767,0,0)!=32767 ||
        stream_call(30,native_stream.session,native_stream.data,32767,0,0)!=32767 ||
        stream_call(30,native_stream.session,native_stream.data,2,0,0)!=2 ||
        launch_entry(stream_native_killer,CLONE_VM|CLONE_SAME_PROCESS,runnable_stacks[2],&pid,&tid)<=0) {
        native_stream.error=1; return;
    }
    if (stream_call(30,native_stream.session,(void *)stream_group_packet,
                    sizeof(stream_group_packet),1,0)!=sizeof(stream_group_packet))
        native_stream.error=1;
    native_stream.returned=1;
    (void)Syield(); /* A USER IRQ or this ordinary checkpoint may deliver cancellation. */
    native_stream.error=1;
}
static void test_native_streams(void)
{
    int mode,spin;
    int32_t pid,tid,retire_pid,retire_tid,status;
    long rc,sender,own,original=Pgetpid();
    native_stream.data=(void *)Malloc(32767); native_stream.output=(void *)Malloc(32767);
    ptest_assert_msg((long)native_stream.data>0 && (long)native_stream.output>0,"stream fixture buffers");
    if ((long)native_stream.data<=0 || (long)native_stream.output<=0) {
        if ((long)native_stream.data>0) (void)Mfree(native_stream.data);
        if ((long)native_stream.output>0) (void)Mfree(native_stream.output);
        return;
    }
    native_stream.parent_pid=original;
    for (mode=0;mode<7;mode++) {
        native_stream.mode=mode; native_stream.ready=native_stream.go=native_stream.error=0;
        native_stream.replacement=-1; retire_tid=-1;
        memset(native_stream.data,0x35,32767);
        own=native_stream.session=native_cuis(0,0,0); native_stream.parent_client=stream_client_id(own);
        ptest_assert_msg(own>=0,"native stream session");
        if (own<0) break;
        if (mode==0) {
            ptest_assert_msg(stream_call(30,own,native_stream.data,32767,0,0)==32767 &&
                stream_call(30,own,native_stream.data,32767,0,0)==32767 &&
                stream_call(30,own,native_stream.data,2,0,0)==2,"fill loopback destination");
        }
        if (mode==5) native_stream.late=(void *)Malloc(4096);
        rc=launch_entry(stream_native_peer,CLONE_VM|((mode==1||mode==2||mode==3||mode==6)?0:CLONE_SAME_PROCESS),
                        runnable_stacks[0],&pid,&tid);
        ptest_assert_msg(rc>0,"stream peer constructed");
        if (rc<=0) break;
        if (mode==2 || mode==3 || mode==6) {
            for (spin=0;spin<2000 && !native_stream.ready;spin++) (void)Syield();
            ptest_assert_msg(native_stream.ready && !native_stream.error,"separate PROCESS stream receiver");
            ptest_assert_msg(stream_call(30,native_stream.peer_session,native_stream.data,32767,0,0)==32767 &&
                stream_call(30,native_stream.peer_session,native_stream.data,32767,0,0)==32767 &&
                stream_call(30,native_stream.peer_session,native_stream.data,2,0,0)==2,"fill foreign destination");
            if (mode==2) ptest_assert_msg(launch_entry(stream_native_retire_writer,CLONE_VM|CLONE_SAME_PROCESS,
                runnable_stacks[2],&retire_pid,&retire_tid)>0,"source-retirement sibling");
            native_stream.go=1;
            ptest_assert_msg(stream_call(30,native_stream.peer_session,native_stream.data,16,1,0)==-36L,
                             "blocked WRITE wakes on source or receiver retirement");
            if (mode==2) {
                ptest_assert_msg(join_tid(retire_tid,&status)==0 && status==0,"retirement sibling reaped");
                own=native_stream.replacement;
            } else ptest_assert_msg(stream_call(30,native_stream.peer_session,native_stream.data,16,0,0)==-36L,
                                   "old receiver handle cannot target replacement");
            native_stream.go=2;
        } else if (mode==0) {
            ptest_assert_msg(stream_call(30,own,native_stream.data,16,1,0)==16,"blocked writer progresses with independent reader slot");
        } else {
            rc=stream_call(31,own,mode==5?native_stream.late:native_stream.output,mode==1?8:16,1,&sender);
            ptest_assert_msg(rc==(mode==4?-36L:mode==5?-40L:8L),"READ retirement or resident-only late copy failure");
            if (mode==4) own=native_stream.replacement;
            if (mode==1) ptest_assert_msg(sender==native_stream.peer_client && native_stream.output[0]==0x35,"historical foreign sender and partial data");
            if (mode==5) ptest_assert_msg(stream_call(31,own,native_stream.output,16,0,&sender)==16 &&
                sender==native_stream.parent_client && native_stream.output[0]==0x35,"failed read leaves all bytes available");
        }
        if (mode==1 || mode==2 || mode==3 || mode==6) ptest_assert_msg((Pwaitpid(pid,0,0)&65535)==0,"stream PROCESS reaped");
        else ptest_assert_msg(join_tid(tid,&status)==0 && status==0,"stream THREAD reaped");
        ptest_assert_msg(!native_stream.error && Pgetpid()==original,"stream identities and independent parent survive");
        if (mode==1) {
            ptest_assert_msg(stream_snapshot(own,native_stream.output,4,&sender)==4 && sender==native_stream.peer_client &&
                stream_snapshot(own,0,0,0)==8 && stream_call(31,own,native_stream.output,8,0,&sender)==8 && sender==native_stream.peer_client,
                "PEEK preserves bytes and READ preserves sender after source exit");
        }
        if (mode==0) {
            ptest_assert_msg(stream_call(31,own,native_stream.output,32767,0,0)==32767 &&
                stream_call(31,own,native_stream.output,32767,0,0)==32767 && native_stream.output[32753]==0x35 &&
                stream_call(31,own,native_stream.output,2,0,0)==2 && native_stream.output[0]==0x35,
                "blocked WRITE owns its immutable copyin snapshot through wrap");
        }
        ptest_assert_msg(native_cuis(2,own,0)==0,"native stream session teardown");
    }
    native_stream.session=native_cuis(0,0,0); native_stream.error=native_stream.requested=native_stream.returned=0;
    memset(native_stream.data,0x35,32767);
    rc=launch_entry(stream_native_group,CLONE_VM,runnable_stacks[1],&pid,&tid);
    ptest_assert_msg(rc>0,"pending-stream group constructed");
    if (rc>0) {
#if defined(TEST_WITH_CUIS_WAIT_TEST)
        ptest_assert_msg(stream_wait_admitted(tid,RAW_WAIT_GROUP_EXIT),
                         "group exit is pending while the writer owns a blocked raw wait");
#else
        for (spin=0;spin<2000 && !native_stream.requested;spin++) (void)Syield();
        ptest_assert_msg(native_stream.requested && !native_stream.error,"group request during admitted raw stream wait");
#endif
        for (spin=0;spin<16;spin++) {
            ptest_assert_msg(Pwaitpid(pid,1,0)==0 && !native_stream.returned,"noncancellable stream retains group until ordinary progress");
            (void)Syield();
        }
        ptest_assert_msg(stream_call(31,native_stream.session,native_stream.output,16,0,&sender)==16 && sender==native_stream.peer_client,
                         "independent PROCESS reader makes progress");
        rc=Pwaitpid(pid,0,0);
        ptest_assert_msg((rc>>16)==pid && (rc&65535)==73 && !native_stream.error,
                         "group exits at a safe checkpoint after stream progress");
        ptest_assert_msg(Pwaitpid(pid,1,0)==-33L && stream_snapshot(native_stream.session,0,0,0)==65536L,
                         "one PROCESS completion, no retraction of committed packet");
        ptest_assert_msg(stream_call(31,native_stream.session,native_stream.output,32767,0,0)==32767 &&
                         stream_call(31,native_stream.session,native_stream.output,32753,0,0)==32753 &&
                         stream_call(31,native_stream.session,native_stream.output,sizeof(stream_group_packet),0,&sender)==sizeof(stream_group_packet) &&
                         sender==native_stream.peer_client &&
                         !memcmp(native_stream.output,stream_group_packet,sizeof(stream_group_packet)),
                         "the committed packet retains exact bytes and sender after group exit");
    }
    ptest_assert_msg(native_cuis(2,native_stream.session,0)==0 && Mfree(native_stream.data)==0 &&
                     Mfree(native_stream.output)==0,"stream buffers and GUI resources reclaimed");
    /* Whole managed worker status/baseline is checked by the parent suite;
     * do not print a success verdict before those remaining assertions. */
    conws("native CUIS retained stream cases: exercised\r\n");
}
static struct {
    volatile long session, mode, adopt, error, returned, first_tick, wait_result, initial_count;
    long leader;
} native_cancel;
static void native_cancel_peer(void *argument)
{
    long x,y,buttons=0,modifiers,launched;
    (void)argument;
    if (!input_wait_admitted(native_cancel.leader)) { native_cancel.error=1; return; }
    conws(native_cancel.mode?"CUIS cancel resume first: READY\r\n":"CUIS cancel button: READY\r\n");
    do {
        if (native_cuis5(33,native_cancel.session,(long)&x,(long)&y,(long)&buttons,(long)&modifiers)) {
            native_cancel.error=1; return;
        }
        if (!(buttons&1)) (void)Syield();
    } while (!(buttons&1));
    native_cancel.first_tick=Ssystem(S_GETLVAL,0x4baL,0L);
    if (native_cancel.mode) {
        launched=launch_observed_input_child(native_cancel.session, "3", NULL);
        if (launched<=0) {
            native_cancel.error=launched?launched:1;
            printf("resume observer launch result=%ld\r\n",launched); return;
        }
        while (!native_cancel.adopt) (void)Syield();
        if (!input_wait_admitted(native_cancel.leader)) { native_cancel.error=1; return; }
        conws("CUIS cancel resume admitted: READY\r\n");
        do {
            if (native_cuis5(33,native_cancel.session,(long)&x,(long)&y,(long)&buttons,(long)&modifiers)) {
                native_cancel.error=1; return;
            }
            if (!(buttons&1)) (void)Syield();
        } while (!(buttons&1));
    }
    (void)term_group((short)(71+native_cancel.mode));
    native_cancel.returned=2;
}
static void native_cancel_leader(void *argument)
{
    int32_t pid,tid;
    long x,y,buttons=0,modifiers,result;
    (void)argument;
    native_cancel.session=native_cuis(0,0,0);
    if (native_cancel.session<0 || native_cuis5(47,native_cancel.session,1,1,0,0) ||
        native_cuis6(46,native_cancel.session,3000,1,0,0,0)!=3000) { native_cancel.error=1; return; }
    /* Wait for the previous fixture's held release before announcing a fresh
     * gesture; the host never relies on monitor ACK as an IRQ-delivery fence. */
    do {
        if (native_cuis5(33,native_cancel.session,(long)&x,(long)&y,(long)&buttons,(long)&modifiers)) {
            native_cancel.error=1; return;
        }
        if (buttons&1) (void)Syield();
    } while (buttons&1);
    if (native_cancel.mode < 0) {
        CUIS_POLL_RESULT event={0};
        /* Reproduce the old host/leader gap deliberately. The physical press
         * precedes admission, so the initial quick check must return a result
         * rather than waiting for a cancellation that has not been requested. */
        conws("CUIS initial button: READY\r\n");
        do {
            if (native_cuis5(33,native_cancel.session,(long)&x,(long)&y,(long)&buttons,(long)&modifiers)) {
                native_cancel.error=1; return;
            }
        } while (!(buttons&1));
        native_cancel.wait_result=native_session_wait(native_cancel.session,0,CUIS_READY_BUTTON|CUIS_READY_TIMER,
                                                       5000,2,0,&event);
        if (native_cancel.wait_result<0) native_cancel.error=1;
        native_cancel.initial_count=event.clicks;
        native_cancel.returned=1;
        return;
    }
#if defined(TEST_WITH_CUIS_WAIT_TEST)
    native_cancel.leader=wait_admission(0);
    if (native_cancel.leader<=0) { native_cancel.error=1; return; }
#endif
    if (launch_entry(native_cancel_peer,CLONE_VM|CLONE_SAME_PROCESS,runnable_stacks[2],&pid,&tid)<=0) {
        native_cancel.error=1; return;
    }
    result=native_cancel.mode ? wait_for_input_child(native_cancel.session) :
        native_session_wait(native_cancel.session,0,CUIS_READY_BUTTON|CUIS_READY_TIMER,5000,2,0,NULL);
    if (native_cancel.mode && result==CUIS_READY_CHILD) {
        conws("CUIS cancel resume checkpoint: READY\r\n");
        do {
            if (native_cuis5(33,native_cancel.session,(long)&x,(long)&y,(long)&buttons,(long)&modifiers)) {
                native_cancel.error=1; return;
            }
            if (buttons&1) (void)Syield();
        } while (buttons&1);
        native_cancel.adopt=1;
        (void)native_session_wait(native_cancel.session,0,CUIS_READY_BUTTON|CUIS_READY_TIMER,5000,2,0,NULL);
    }
    native_cancel.wait_result=result;
    native_cancel.returned=1; /* Cancellation must not return to this user continuation. */
}
static void test_native_input_cancel(void)
{
    int mode,ok=1;
    int32_t pid,tid;
    long result;
    native_cancel.mode=-1;
    native_cancel.error=native_cancel.returned=native_cancel.wait_result=native_cancel.initial_count=0;
    result=launch_entry(native_cancel_leader,CLONE_VM|CLONE_COPY_STANDARD_HANDLES|CLONE_COPY_CWD,
                        runnable_stacks[1],&pid,&tid);
    ptest_assert_msg(result>0,"initial-button PROCESS constructed");
    if (result<=0) return;
    result=Pwaitpid(pid,0,0);
    ok=(result>>16)==pid && !(result&65535) && !native_cancel.error && native_cancel.returned==1 &&
        native_cancel.wait_result==16 && native_cancel.initial_count==1;
    ptest_assert_msg(ok,"physical input before admission completes the initial quick check");
    if (!ok) return;
    conws("native CUIS initial button before admission: PASS\r\n");
    for (mode=0;mode<2;mode++) {
        native_cancel.mode=mode; native_cancel.error=native_cancel.returned=native_cancel.adopt=0;
        native_cancel.first_tick=native_cancel.wait_result=0;
        result=launch_entry(native_cancel_leader,CLONE_VM|CLONE_COPY_STANDARD_HANDLES|CLONE_COPY_CWD,
                            runnable_stacks[1],&pid,&tid);
        ptest_assert_msg(result>0,"native input cancellation PROCESS constructed");
        if (result<=0) return;
        result=Pwaitpid(pid,0,0);
        if ((result>>16)!=pid || (result&65535)!=71+mode || native_cancel.error || native_cancel.returned ||
            !native_cancel.first_tick ||
            (unsigned long)(Ssystem(S_GETLVAL,0x4baL,0L)-native_cancel.first_tick)>=600) ok=0;
        if (!ok) printf("input cancellation mode=%d wait=%lx error=%ld returned=%ld result=%ld first=%ld now=%ld\r\n",mode,result,native_cancel.error,native_cancel.returned,native_cancel.wait_result,native_cancel.first_tick,Ssystem(S_GETLVAL,0x4baL,0L));
        ptest_assert_msg(ok,"tracked/resumed button cancellation completes before click deadline with exact group status");
        ptest_assert_msg(Pwaitpid(pid,1,0)==-33L,"cancelled input PROCESS completion consumed once");
        if (ok) conws(mode?"native CUIS resumed button cancellation: PASS\r\n":
                          "native CUIS tracked button cancellation: PASS\r\n");
    }
    if (ok) {
#if defined(TEST_WITH_CUIS_WAIT_TEST)
        conws("native CUIS input after observed wait admission: PASS\r\n");
#endif
        conws("native CUIS history cancellation: PASS\r\n");
    }
}
static void test_native_resume(void)
{
    CUIS_POLL_RESULT event={0};
    long window=-1, interval, result, x,y,buttons=0,modifiers;
    int32_t pid,tid,status;
    int ok=1;
    long marker=Fopen("C:\\HISTGUI.ON",0);
    if (marker<0) return; /* dedicated GUI run; console leases suppress GUI input */
    (void)Fclose(marker);
#define RESUME_CHECK(condition, message) do { int valid=(condition); if (!valid) ok=0; ptest_assert_msg(valid,message); } while (0)
    native_resume.error=0; native_resume.child=0; native_resume.first_tick=native_resume.second_tick=0;
    native_resume.released=native_resume.checked_before_wait=native_resume.adopting=0;
#if defined(TEST_WITH_CUIS_WAIT_TEST)
    native_resume.leader=wait_admission(0);
    RESUME_CHECK(native_resume.leader>0,"native resume leader has an authenticated TID");
    if (native_resume.leader<=0) return;
#endif
    native_resume.session=native_cuis(0,0,0);
    RESUME_CHECK(native_resume.session>=0,"native resume session");
    if (native_resume.session<0) return;
    interval=native_cuis6(46,native_resume.session,0,0,0,0,0);
    {
        CUIS_WINDOW_FRAME frame = {0};
        frame.flags = CUIS_WINDOW_ACTIVATE;
        window = native_cuis6(CUIS_WINDOW_CREATE,0,0,300,300,(uintptr_t)&frame,0);
        RESUME_CHECK(frame.identifier > 0, "native window creation returns its public ID");
    }
    RESUME_CHECK(window>=0 && native_cuis(CUIS_WINDOW_SHOW,window,0)==0,
                     "native resume focused work area");
    RESUME_CHECK(native_cuis6(46,native_resume.session,3000,1,0,0,0)==3000,"native double-click interval");
    RESUME_CHECK(native_cuis5(47,native_resume.session,1,0,0,0)==0,"native modal pointer ownership");
    result=launch_entry(native_resume_peer,CLONE_VM|CLONE_SAME_PROCESS,runnable_stacks[0],&pid,&tid);
    RESUME_CHECK(result>0,"native SAME_PROCESS child observer peer");
    if (result<=0) goto out;
#if defined(TEST_WITH_CUIS_WAIT_TEST)
    while (!native_resume.checked_before_wait && !native_resume.error) (void)Syield();
    RESUME_CHECK(!native_resume.error,"running or yielding leader is not admitted for input");
    if (native_resume.error) goto joined;
#endif
    result=wait_for_input_child(native_resume.session);
    RESUME_CHECK(result==CUIS_READY_CHILD && !native_resume.error,"child wake checkpoints first click before deadline");
    if (result!=CUIS_READY_CHILD || native_resume.error) goto joined;
    conws("CUIS resume checkpoint: READY\r\n");
    RESUME_CHECK(native_session_wait(native_resume.session,0,CUIS_READY_BUTTON|CUIS_READY_TIMER,0,2,0,NULL)==CUIS_READY_TIMER,
                     "zero timer commits resume ownership without restarting clicks");
    do {
        result=native_cuis5(33,native_resume.session,(long)&x,(long)&y,(long)&buttons,(long)&modifiers);
        if (buttons&1) (void)Syield();
    } while (!result && (buttons&1));
    RESUME_CHECK(result==0,"first hardware release observed");
    /* The peer must see the release before the host can send another press. */
    while (!native_resume.released && !native_resume.error) (void)Syield();
    RESUME_CHECK(!native_resume.error,"observer peer saw the first release");
#if defined(TEST_WITH_CUIS_WAIT_TEST)
    native_resume.adopting=1;
#else
    conws("CUIS resume adopt: READY\r\n");
#endif
    result=native_session_wait(native_resume.session,0,CUIS_READY_BUTTON|CUIS_READY_TIMER,5000,2,0,&event);
    if (result!=CUIS_READY_BUTTON)
        printf("native resume completion=%ld interval=%ld\r\n",result,native_cuis6(46,native_resume.session,0,0,0,0,0));
    RESUME_CHECK(result==CUIS_READY_BUTTON,"resumed hardware click sequence completes as button input");
    if (event.clicks!=2 || (event.buttons&3)!=1)
        printf("native resume count=%lu buttons=%lu xy=%ld,%ld ticks=%ld,%ld,%ld\r\n",
               (unsigned long)event.clicks,(unsigned long)event.buttons,(long)event.x,(long)event.y,
               native_resume.first_tick,native_resume.second_tick,Ssystem(S_GETLVAL,0x4baL,0L));
    RESUME_CHECK(event.clicks==2 && (event.buttons&3)==1,"resumed click count is exactly two");
    RESUME_CHECK(native_session_wait(native_resume.session,0,CUIS_READY_BUTTON|CUIS_READY_TIMER,0,1,0,NULL)==CUIS_READY_TIMER,
                 "resume/live cache cannot redeliver committed clicks");
joined:
    /* Reap through the existing TID and PROCESS consumers; CUIS merely
     * retains its independent completion notice until session teardown. */
    if (result!=16 && native_resume.child<=0) (void)native_cuis(2,native_resume.session,0);
    RESUME_CHECK(join_tid(tid,&status)==0 && status==0,"native observer peer reaped");
    if (native_resume.child>0) {
        CUIS_PROCESS_RECEIPT receipt = {0};
        result = Pwaitpid(native_resume.child, 0, 0);
        RESUME_CHECK((result >> 16) == native_resume.child && (result & 65535) == 92,
                     "native observed child exits once");
        RESUME_CHECK(native_cuis6(CUIS_STREAM_RECEIPT, native_resume.session, CUIS_RECEIPT_NEXT_COMPLETION,
                     (uintptr_t)&receipt, sizeof(receipt), 0, 0) == 1 &&
                     receipt.completion.pid == native_resume.child && receipt.completion.state == PROCESS_COMPLETED &&
                     receipt.completion.kind == PROCESS_COMPLETION_NORMAL && receipt.completion.status == 92 &&
                     receipt.completion.number_low && receipt.completion.order_low,
                     "CUIS receipt retains the exact PROCESS completion after public reaping");
    }
out:
    (void)native_cuis5(47,native_resume.session,0,0,0,0);
    if (ok) {
        conws("native CUIS resume/live commit: PASS\r\n");
        test_native_input_cancel();
    }
    (void)native_cuis6(46,native_resume.session,interval,1,0,0,0);
    native_test_end(native_resume.session);
}
#undef RESUME_CHECK

#endif

#endif
static void group_nested(void *arg);
#if defined(__x86_64__) && defined(TEST_WITH_CUIS)
static int group_wait_timed_out(unsigned long start)
{
    return (unsigned long)Ssystem(S_GETLVAL,0x4baL,0L)-start>=1000UL;
}

static int group_wait_ready(void)
{
    unsigned long start=(unsigned long)Ssystem(S_GETLVAL,0x4baL,0L);

    while (!group.error && !group.returned && !group.wait_done) {
        if (group.wait_armed) {
#if defined(TEST_WITH_PREEMPTION) && defined(TEST_WITH_CUIS_WAIT_TEST)
            if (group.mode==11 || wait_admission(group.target)==1)
#endif
                return 1;
        }
        if (group_wait_timed_out(start)) break;
        (void)Syield();
    }
    return 0;
}

static long group_cuis_wait(void)
{
    CUIS_POLL_REQUEST request={0};
    CUIS_POLL_RESULT event;
    long fd, result;

    group.session=native_cuis(0,0,0);
    if (group.session<0) return group.session;
    if (group.mode==7 || group.mode==8) {
        group.window=group_window(3,1,1,32,32,0);
        if (group.window<0) return group.window;
        result=group_window(6,group.window,0,0,0,0);
        if (result) return result;
        request.events=CUIS_READY_CONTROL;
        request.window=group.window;
        request.window_events=CUIS_EVENT_CONTROL;
    } else if (group.mode==5) {
        request.events=CUIS_READY_TIMER;
        request.milliseconds=3600000UL;
    } else if (group.mode==6) {
        request.events=CUIS_READY_STREAM;
        request.minimum=1;
    } else {
        request.events=group.mode==13?CUIS_READY_BUTTON:CUIS_READY_KEY;
        if (group.mode==11 || group.mode==12) request.events|=CUIS_READY_TIMER;
        if (group.mode==12) request.milliseconds=100;
    }
    fd=native_poll_arm(group.session,&request);
    if (fd<0) return fd;
    if (group.mode==11) {
        PTOS_BOUND_POLLFD descriptor={{fd,PTOS_POLLIN,0},request.binding};

        if (trap_1_wllll(GEMDOS_FPOLL_TIME64,(long)(uintptr_t)&descriptor,PTOS_POLL_BINDINGS|1UL,0,0)!=1 ||
            descriptor.pollfd.revents!=PTOS_POLLIN) return -1;
        /* This case retires the endpoint between the poll and commit. */
        group.wait_armed=1;
        while (!group.resume_allowed && !group.error) (void)Syield();
        return native_poll_commit(fd,&request,&event);
    }
    /* A runnable peer may preempt us before Fpoll. Publish only after ARM
     * owns the session and any retained window. */
    group.wait_armed=1;
#if !(defined(TEST_WITH_PREEMPTION) && defined(TEST_WITH_CUIS_WAIT_TEST))
    /* Exercise retirement before the first poll when the test cannot
     * observe a blocked scheduler wait. */
    if (group.mode==10)
        while (!group.resume_allowed && !group.error) (void)Syield();
#endif
    return native_poll_finish(fd,&request,&event);
}
#endif
static void group_target(void *arg)
{
    (void)arg; group_ready_bit(1);
#if defined(__x86_64__) && defined(TEST_WITH_CUIS)
    if (group.mode>=5) {
        long rc=group_cuis_wait();

        if (!group.wait_armed) {
            group.error=1;
            printf("group wait setup mode=%ld result=%ld session=%ld window=%ld\r\n",
                   group.mode,rc,group.session,group.window);
            return;
        }
        if (group.mode==12 && rc==2) {
            group.wait_done=1; /* rejected legacy outcome: pending cancellation must win */
            (void)native_session_wait(group.session,0,CUIS_READY_KEY,0,0,0,NULL);
            group.returned=1; /* pending cancellation must stop before new admission */
        }
        else if ((group.mode==8 || group.mode==9 || group.mode==10 || group.mode==11) && rc==-36L) group.wait_done=1;
        else {
            printf("group wait mode=%ld result=%ld session=%ld window=%ld\r\n",group.mode,rc,group.session,group.window);
            group.returned=1; /* cancellation must not return to user */
        }
    }
#endif
    if (group.mode==1 || group.mode==2) group_nested(arg);
    for (;;) (void)Syield();
}
static void group_joiner(void *arg)
{
    (void)arg; group_ready_bit(2);
#if defined(__x86_64__) && defined(TEST_WITH_CUIS)
    if (group.mode==12) {
        if (!group_wait_ready()) { group.error=2; return; }
        *(volatile long *)0=1; /* sibling fault cannot abandon the active sampler */
        group.error=1;
    }
#endif
#if defined(TEST_WITH_MULTITHREADING)
    if (join_tid(group.target,0)==0) group.error=1;
    group.returned=1;
#else
    for (;;) (void)Syield();
#endif
}
static void group_nested(void *arg)
{
    static const char path[] = "C:\\GROUPCH.TOS";
#ifdef TEST_NATIVE_ELF_ENTRY
    char *const argv[] = { (char *)path, "2", 0 };
    char *const environment[] = { 0 };
    long rc = Pexecve(0, path, argv, environment);
#else
    static const char tail[] = "\1" "2";
    long rc = Pexec(0, path, tail, (void *)group_env);
#endif
    (void)arg;
    if (rc != 19)
        group.error = rc;
    /* Group cancellation must intercept GEMDOS return before this executes. */
    group.returned=1;
}
static void group_atexit(void)
{
    group.atexit_calls++;
    /* Real GEMDOS from the cleanup handler before PROCESS termination. */
    (void)Pgetpid();
    (void)Syield();
}
static void group_killer(void *arg)
{
    (void)arg;
    while ((group.ready&3)!=3 || ((group.mode==1 || group.mode==2) && !group_exists("GDEEP.ON"))) (void)Syield();
    if (!group.mode) { for (;;) (void)Syield(); }
#if defined(__x86_64__) && defined(TEST_WITH_CUIS)
    /* Both profiles wait for ARM. Instrumented runs also require an
     * observed blocked scheduler wait. */
    if (group.mode>=5 && !group_wait_ready()) group.error=2;
    if (!group.error && group.mode==12) {
        int32_t fault_status=0;

        if (join_tid(group.joiner,&fault_status)!=0 || fault_status!=65535L)
            group.error=3;
    }
    if (!group.error && group.mode>=8 && group.mode<=11) {
        unsigned long start;

        if (group.mode>=10 && native_session_wait(group.session,0,CUIS_READY_KEY|CUIS_READY_TIMER,0,0,0,NULL)!=-36L) group.error=1;
        if (group.mode==8) {
            long closed=group_window(5,group.window,0,0,0,0);
            if (closed) { printf("group window close result=%ld window=%ld\r\n",closed,group.window);group.error=1; }
        } else {
            long replacement;
            if (native_cuis(2,group.session,0)) group.error=1;
            replacement=native_cuis(0,0,0);
            if (replacement<=group.session) group.error=1;
            if (group.mode>=10 && native_session_wait(replacement,0,CUIS_READY_TIMER,0,0,0,NULL)!=CUIS_READY_TIMER) group.error=1;
        }
        group.resume_allowed=1;
        start=(unsigned long)Ssystem(S_GETLVAL,0x4baL,0L);
        while (!group.wait_done && !group.returned && !group.error) {
            if (group_wait_timed_out(start)) { group.error=4; break; }
            (void)Syield();
        }
    }
#endif
    group.requested=1;
    if (group.mode==4) {
        if (atexit(group_atexit)) group.error=1;
        exit(62); /* real libc entry: callbacks then Ptermgrp, never raw Pterm */
    }
    (void)term_group(group.error?90:61);
    group.returned=1;
}
static void group_peer(void *arg)
{
    (void)arg;
    while (!group.peer_go) (void)Syield();
    group.peer_done=1;
    Pterm(44);
}
static void group_wait_child(void *arg)
{
    (void)arg; group_ready_bit(1);
    while (!group.child_go) (void)Syield();
    group.child_done=1;
    Pterm(45);
}
static void group_compete(void *arg)
{
    (void)arg; group_ready_bit(2);
    while (!group.requested) (void)Syield();
    (void)term_group(99); /* accepted first status must remain 61 */
    group.returned=1;
}
static void group_leader(void *arg)
{
    int32_t pid;
#if defined(TEST_WITH_MULTITHREADING)
    int32_t tid;
#endif
    (void)arg;
    if (launch_entry(group.mode==3 ? group_wait_child : group_target,
                     group.mode==3 ? CLONE_VM : CLONE_VM|CLONE_SAME_PROCESS,
                     group.stack[1],&group.wait_child,&group.target)<=0 ||
        launch_entry(group.mode==3 ? group_compete : group_joiner,
                     CLONE_VM|CLONE_SAME_PROCESS,group.stack[2],&pid,&group.joiner)<=0 ||
        launch_entry(group_killer,CLONE_VM|CLONE_SAME_PROCESS,group.stack[3],&pid,&group.killer)<=0) {
        group.error=1; (void)term_group(90); return;
    }
    if (group.mode==2) Pterm(37); /* anchor must outlive the initial THREAD */
    if (!group.mode) {
        while ((group.ready&3)!=3) (void)Syield();
        group.requested=1;
        (void)term_group(60);
    } else {
        if (group.mode==3) (void)Pwaitpid(group.wait_child,0,0);
#if defined(TEST_WITH_MULTITHREADING)
        else (void)join_tid(group.killer,&tid); /* cancellation-safe blocked join */
#else
        else for (;;) (void)Syield();
#endif
    }
    group.returned=1;
}
void pclone_run_group_tests(void);
void pclone_run_group_tests(void)
{
    int i, mode, spin, pass, modes;
    int32_t pid,tid,peer_pid,peer_tid;
    long result;
#if defined(TEST_WITH_PRIVATE_CLONE_TEST)
    long cancel_reaped = pclone_trap(0, 0xc8920721UL);
#endif
    const char *files[]={"GDEEP.ON","GGO.ON","GRET0.ON","GRET1.ON","GRET2.ON"};
    for (i=0;i<6;i++) {
        group.stack[i]=(void *)Malloc(RUNNABLE_STACK_SIZE);
        ptest_assert_msg((long)group.stack[i]>0,"group stack allocated");
        if ((long)group.stack[i]<=0) return;
    }
    modes=
#if defined(__x86_64__) && defined(TEST_WITH_CUIS)
        14
#else
        5
#endif
        ;
    /* Modes 1 and 2 run twice: their synchronous Pexec(0) chain first on
     * the nested carrier, where one exists, then as anchors (#1015). */
    for (pass=0;pass<modes+2;pass++) {
        mode=pass<modes ? pass : pass-modes+1;
        group.anchored=pass>=modes;
        if ((mode==1 || mode==2) && !group.anchored && !PCLONE_NESTED_CARRIER) continue;
        pclone_nest_synchronous((mode==1 || mode==2) && !group.anchored);
        for (i=0;i<5;i++) (void)Fdelete(files[i]);
        group.session=group.window=-1; group.wait_done=group.wait_armed=group.resume_allowed=0;
        group.mode=mode; group.ready=group.requested=group.error=group.returned=group.peer_done=group.peer_go=group.child_go=group.child_done=group.atexit_calls=0;
        ptest_assert_msg(launch_entry(group_peer,CLONE_VM,group.stack[5],&peer_pid,&peer_tid)>0,"independent shared-ASPACE peer created");
        ptest_assert_msg(launch_entry(group_leader,CLONE_VM|CLONE_COPY_STANDARD_HANDLES|CLONE_COPY_CWD,group.stack[0],&pid,&tid)>0,"group PROCESS created");
#if defined(TEST_WITH_PREEMPTION)
        {
            unsigned long start=(unsigned long)Ssystem(S_GETLVAL,0x4baL,0L);
            while(!group.requested && (unsigned long)Ssystem(S_GETLVAL,0x4baL,0L)-start<1000UL)(void)Syield();
        }
#else
        for (spin=0;spin<2000 && !group.requested;spin++) (void)Syield();
#endif
        if(!group.requested || group.error) {
            char message[128];
            sprintf(message,"group request mode=%d anchored=%d ready=%ld requested=%ld error=%ld returned=%ld\r\n",
                    mode,group.anchored,group.ready,group.requested,group.error,group.returned);conws(message);
        }
        ptest_assert_msg(group.requested && !group.error,"group request reached native syscall");
        if ((mode==1 || mode==2) && !group.anchored) {
            ptest_assert_msg(Pwaitpid(pid,1,0)==0,"nested child retains pending PROCESS until safe return");
            ptest_assert_msg(group_exists("GDEEP.ON") && !group_exists("GRET0.ON"),"nested child not unwound or killed");
            for (spin=0;spin<32;spin++) {
                (void)Syield();
                ptest_assert_msg(Pwaitpid(pid,1,0)==0,"nonreturning child delays completion without early reap");
            }
            /* Heap lease barriers return ERR; EACCDN is the separate callback-pin path. */
            ptest_assert_msg(Mfree(group.stack[1])==-1L,"pending nested continuation retains its user stack");
            group_mark("GGO.ON");
            ptest_assert_msg(group_exists("GGO.ON"),"nested release marker exists");
        }
        result=Pwaitpid(pid,0,0);
        ptest_assert_msg((result>>16)==pid && (result&65535)==(mode==4?62:mode?61:60),"group final status and one PROCESS completion");
        ptest_assert_msg(!group.returned && !group.error,"cancelled parent continuations never return to user");
        ptest_assert_msg(Pwaitpid(pid,1,0)==-33L,"group zombie consumed only once");
        if ((mode==1 || mode==2) && group.anchored) {
            /* The waiting THREAD was cancelled and released its claim: the
             * chain lives on as orphans, as in FreeMiNT, and completes. */
            ptest_assert_msg(group_exists("GDEEP.ON") && !group_exists("GRET0.ON"),
                             "anchored group exits without waiting for its Pexec(0) chain");
            group_mark("GGO.ON");
            for (spin=0;spin<20000 && !group_exists("GRET2.ON");spin++) (void)Syield();
        }
        pclone_nest_synchronous(0);
        if (mode==1 || mode==2) ptest_assert_msg(group_exists("GRET0.ON") && group_exists("GRET1.ON") && group_exists("GRET2.ON"),"all nested PROCESSes complete normally before cancellation");
        if (mode==12) ptest_assert_msg(!group.wait_done,"admitted combined input wait is cancelled before timer commit");
        if (mode==4) ptest_assert_msg(group.atexit_calls==1,"libc exit runs atexit once before group termination");
        group.child_go=1;
        if (mode==3) {
            for (spin=0;spin<128 && !group.child_done;spin++) (void)Syield();
            (void)Syield(); (void)Syield();
            ptest_assert_msg(group.child_done,"cancelled PROCESS wait preserves and orphans separate child");
        }
        group.peer_go=1;
        result=Pwaitpid(peer_pid,0,0);
        ptest_assert_msg((result>>16)==peer_pid && (result&65535)==44 && group.peer_done,"separate PROCESS sharing ASPACE survives group exit");
    }
    for (i=0;i<6;i++) ptest_assert_msg(Mfree(group.stack[i])==0,"group root reclaim releases each stack hold");
    for (i=0;i<5;i++) (void)Fdelete(files[i]);
#if defined(TEST_WITH_PRIVATE_CLONE_TEST)
    ptest_assert_msg(pclone_trap(0, 0xc8920721UL) >= cancel_reaped + 2,
                     "pending cancellation survives nested destructor scheduler checkpoints");
    if (!ptest_failures()) conws("native nested Pexec cancellation during reclamation: PASS\r\n");
#endif
}
#endif
#include "anchored_probe.h"
#include "public_contract.h"
#include "mapping_lifetime.h"
#include "process_files.h"
#include "process_wait.h"
#include "irq_restart.h"
#include "preempt.h"

static void test_runnable(void)
{
    int mode, cycle;
    long result, waited;
    int32_t pid, tid, other_tid;
    volatile unsigned long parent_local = 0x2468ace0UL;
    long usage[8], baseline_pages;
    ptest_assert_msg(Prusage(usage) == 0,"initial mapping accounting");
    baseline_pages = usage[4];
    for (cycle = 0; cycle < 3; cycle++) {
        long memory = Malloc(RUNNABLE_STACK_SIZE);
        ptest_assert_msg(memory > 0,"allocate private clone stack");
        if (memory <= 0) return;
        runnable_stacks[cycle] = (unsigned char *)memory;
    }
#if defined(__mc68000__)
    if (Ssystem(S_GETCOOKIE,0x5f465055L,(long)&has_fpu) != 0) has_fpu = 0;
#else
    has_fpu = 0;
#endif
    probe.parent = Pgetpid();
    /* All three Malloc reservations remain owned until the final baseline
     * check below. Materialize them before intermediate page accounting:
     * m68k's existing packed-trap reader may inspect readable argument words
     * beyond the short Pterm frame into the adjacent reserved stack. */
    for (cycle = 0; cycle < 3; cycle++) {
        unsigned long page;
        for (page = 0; page < RUNNABLE_STACK_SIZE; page += 4096)
            runnable_stacks[cycle][page] = 0;
    }
    test_process_wait();
#if defined(TEST_WITH_PREEMPTION)
    test_preempt();
#endif
#if defined(__arm__) || defined(__mc68000__)
    {
        extern void clone_initial_entry(void *);
        struct { volatile unsigned long passed, sp, fpu; } initial;
        struct ptos_clone_args args = {0};
        unsigned policy, policies = 1;
        unsigned long expected_sp = (unsigned long)(runnable_stacks[0]+RUNNABLE_STACK_SIZE);
        int initial_ok = 1;
#if defined(__mc68000__)
        expected_sp -= 8; /* native return PC and argument; ARM has an empty SP */
#endif
#if defined(TEST_WITH_MULTITHREADING)
        policies = 2;
#endif
        for (policy = 0; policy < policies; policy++) {
            initial.passed = initial.sp = 0; initial.fpu = has_fpu != 0;
            args.flags = CLONE_VM | (policy ? CLONE_SAME_PROCESS : 0);
            args.entry = clone_initial_entry; args.argument = &initial;
            args.stack_base = runnable_stacks[0]; args.stack_size = RUNNABLE_STACK_SIZE;
            args.child_pid = &pid; args.child_tid = &tid;
            result = pclone_trap(&args,sizeof(args));
            ptest_assert_msg(result > 0 && result == tid,"initial register probe admitted");
            if (result <= 0) initial_ok = 0;
            if (result > 0) {
                waited = policy ? trap_1_wll(GEMDOS_PTHJOIN,tid,0) : Pwaitpid(pid,0,0);
                ptest_assert_msg(policy ? waited == 0 : ((waited >> 16) == pid && !(waited & 65535)),
                                 "initial register probe returned normally");
                if (initial.passed != 1 || initial.sp != expected_sp) {
                    char diagnostic[96];
                    sprintf(diagnostic,"native initial-state policy=%u stage=%lu sp=%lx expected=%lx\r\n",policy,initial.passed,initial.sp,expected_sp);
                    conws(diagnostic);
                }
                ptest_assert_msg(initial.passed == 1 && initial.sp == expected_sp,
                                 "first user instructions verify initialized GPR/FPU and owned stack");
                if ((policy ? waited != 0 : ((waited >> 16) != pid || (waited & 65535))) ||
                    initial.passed != 1 || initial.sp != expected_sp) initial_ok = 0;
                (void)Syield(); (void)Syield(); /* root-only stopped-stack release */
            }
        }
        conws(initial_ok ? "native clone first-instruction state: PASS\r\n" :
                           "native clone first-instruction state: FAIL\r\n");
    }
#endif
    test_public_contract(runnable_stacks[0]);
    for (cycle = 0; cycle < 3; cycle++) for (mode = 0; mode < 4; mode++) {
        probe.steps = probe.error = 0; probe.mode = mode;
        pid = tid = -99;
#if defined(__mc68000__)
        /* The return/argument frame straddles discontiguous pages and has
         * native two-byte alignment, including its 32-bit argument. */
        stack_trim = cycle == 2 && mode == 0 ? 4094 : 0;
#endif
        result = launch_probe(CLONE_VM, 0, &pid, &tid);
        if (result <= 0) {
            char msg[64];
            sprintf(msg, "native clone creation returned %ld\r\n", result);
            conws(msg);
            ptest_assert_msg(0,"native clone creation failed");
            return;
        }
        ptest_assert_msg(result > 0 && result == tid && pid > 0 && pid != probe.parent,
                         "native NEW_PROCESS must publish distinct PID and positive TID");
#if !defined(TEST_WITH_PREEMPTION)
        ptest_assert_msg(probe.steps == 0,"child dispatched before Pclone returned");
#endif
        waited = Pwaitpid(pid,0,0);
        ptest_assert_msg((waited >> 16) == pid,"blocked process wait must dispatch and reap clone");
        ptest_assert_msg((waited & 65535) == (mode == 1 ? 23 : mode == 2 ? 11*256 : 0),
                         "normal/Pterm/fault clone status");
        if (probe.error) {
            char message[64];
            sprintf(message,"clone register error mask %ld\r\n",probe.error); conws(message);
#if defined(__mc68000__)
            sprintf(message,"FPIAR before/after %lx/%lx\r\n",clone_fpu_expected_iar,clone_fpu_observed); conws(message);
#endif
        }
        ptest_assert_msg(probe.pid == pid && probe.steps == 12 && !probe.error,
                         "native entry argument, shared memory and register/stack continuation");
        ptest_assert_msg(probe.local >= (unsigned long)runnable_stacks[0] &&
                         probe.local < (unsigned long)(runnable_stacks[0]+RUNNABLE_STACK_SIZE),
                         "clone executed on its independent user stack");
        ptest_assert_msg(parent_local == 0x2468ace0UL && Pgetpid() == probe.parent,
                         "child exit corrupted parent context");
    }
    probe.steps = probe.error = 0; probe.mode = 0;
    result = launch_probe(CLONE_VM|CLONE_SAME_PROCESS,1,&pid,&tid);
    ptest_assert_msg(result == tid && tid > 0 && pid == probe.parent,
                     "native sibling must share PID");
    result = launch_probe(CLONE_VM|CLONE_SAME_PROCESS,2,&pid,&other_tid);
    ptest_assert_msg(result == other_tid && other_tid > 0 && other_tid != tid,
                     "native siblings must have independent TIDs");
#if defined(TEST_WITH_PREEMPTION) && defined(TEST_WITH_MULTITHREADING)
    ptest_assert_msg(join_tid(tid,0)==0 && join_tid(other_tid,0)==0,
                     "timer-dispatched siblings complete through exact TID joins");
#else
    for (cycle = 0; cycle < 128 && probe.steps < 24; cycle++) (void)Syield();
#endif
    ptest_assert_msg(probe.steps == 24,"native siblings did not progress");
    /* Each increments before its final yield; let both return and root reap. */
    (void)Syield(); (void)Syield();
    ptest_assert_msg(!probe.error && probe.pid == probe.parent,"shared-PROCESS siblings must retain resources");
    stack_trim = 0;
    {
        struct {
            struct ptos_clone_args args;
            unsigned long unknown_tail;
        } extended = {{0},0xffffffffUL};
        int size;
        extended.args.flags = CLONE_VM;
        extended.args.entry = runnable_entry;
        extended.args.argument = (void *)&probe;
        extended.args.stack_base = runnable_stacks[0];
        extended.args.stack_size = RUNNABLE_STACK_SIZE;
        extended.args.child_tid = &tid; extended.args.child_pid = &pid;
        for (size = 28; size <= 36; size += 8) {
            probe.steps = probe.error = 0; probe.mode = 0;
            pid = tid = -99;
            result = pclone_trap(&extended,size);
            ptest_assert_msg(result > 0 && tid == result && (size == 28 ? pid == -99 : pid > 0),
                             "native prefix and append-only publication contract");
            if (result > 0) {
                waited = Pwaitpid(size == 28 ? -1 : pid,0,0);
                ptest_assert_msg(waited > 0 && !(waited & 65535) && probe.steps == 12 && !probe.error,
                                 "append-only clone executes and waits");
            }
        }
    }
#if defined(TEST_WITH_MULTITHREADING)
    test_joins();
#endif
#if defined(TEST_WITH_MULTITHREADING)
    /* A CLONE_VM child in the group suite calls libc exit(), which consumes
     * the shared CRT's atexit list. Give that suite its own ELF startup so
     * it cannot finalize the enclosing allocation-accounting worker. */
    ptest_log_flush();
    ptest_assert_msg(test_launch(0, "C:\\RUNTESTS.TOS", "--group-exit") == 0,
                     "group exit and libc cleanup in an independent image");
#if defined(__x86_64__) && defined(TEST_WITH_CUIS) && defined(TEST_WITH_MULTITHREADING)
    test_native_streams();
#if defined(TEST_WITH_CUIS_WAIT_TEST)
    test_native_receipt_close();
    test_native_receipt_publisher_exit();
#endif
    test_native_resume();
#endif
#endif
    test_lifecycle();
#if defined(TEST_WITH_IRQ_RESTART)
    test_irq_restart();
#endif
    for (cycle = 0; cycle < 3; cycle++)
        ptest_assert_msg(Mfree(runnable_stacks[cycle]) == 0,"clone stack hold released after root reap");
    result = Prusage(usage);
    if (!result && usage[4] != baseline_pages)
        printf("mapped bytes before %ld after %ld\r\n", baseline_pages, usage[4]);
    ptest_assert_msg(result == 0 && usage[4] == baseline_pages,
                     "native mapped-page accounting returns to baseline");
}
void pclone_run_unmanaged_tests(void);
void pclone_run_staged_tests(void);
long pclone_run_anchored_probe(void);
long pclone_run_anchored_probe(void)
{ return anchored_probe(); }
void pclone_run_staged_tests(void)
{ phase1_run_staged(); }
void pclone_run_unmanaged_tests(void)
{
    struct ptos_clone_args args = {0};
    int32_t pid = 0x12345678, tid = 0x23456789;
    long stack = Malloc(8192), parent = Pgetpid();
    ptest_begin("Pclone nested unmanaged context");
    ptest_assert_msg(stack > 0,"allocate valid unmanaged request stack");
    if (stack > 0) {
        args.entry = child_entry; args.stack_base = (void *)stack;
        args.stack_size = 8192; args.child_pid = &pid; args.child_tid = &tid;
        args.flags = CLONE_VM;
        ptest_assert_msg(pclone_trap(&args,32) == -32L,"unmanaged NEW_PROCESS request fails EINVFN");
        args.flags |= CLONE_SAME_PROCESS;
        ptest_assert_msg(pclone_trap(&args,32) == -32L,"unmanaged SAME_PROCESS request fails EINVFN");
        ptest_assert_msg(!entry_ran && pid == 0x12345678 && tid == 0x23456789 &&
                         Pgetpid() == parent && Pwaitpid(-1,1,0) == -33L,
                         "unsupported context preserves identity/outputs and publishes nothing");
        ptest_assert_msg(Mfree((void *)stack) == 0,"unmanaged failure leaves no stack hold");
    }
    ptest_pass();
}
#if defined(TEST_WITH_FPOLL_TIME64)
#include "fpoll_time64.h"
#endif
#if defined(TEST_WITH_FPIPE)
#include "fpipe.h"
#endif
#if defined(TEST_WITH_SIGNALS)
#include "signals.h"
#endif
#if defined(TEST_WITH_XFS_TEST)
#include "xfs_bridge.h"
#endif
void pclone_run_managed_tests(void);
void pclone_run_managed_tests(void)
{
#if defined(TEST_WITH_FPOLL_TIME64)
    test_fpoll_time64();
#endif
#if defined(TEST_WITH_FPIPE)
    test_fpipe();
#endif
#if defined(TEST_WITH_SIGNALS)
    test_signals();
#endif
#if defined(TEST_WITH_XFS_TEST)
    test_xfs_bridge();
#if defined(TEST_WITH_FPOLL_TIME64)
    test_xfs_ioctl();
#endif
#endif
#if defined(TEST_WITH_EXEC_REPLACEMENT_TEST)
    {
        int stage,cycle;
        long parent=Pgetpid();
#if defined(TEST_WITH_PRIVATE_CLONE_TEST) && defined(TEST_WITH_MMAP)
        MAPPING_LIFETIME_SNAPSHOT before,after;
        memset(&before,0,sizeof(before));memset(&after,0,sizeof(after));
#endif
#if defined(__x86_64__) && defined(TEST_WITH_CUIS)
        ULONG clock;
        long session = native_cuis(CUIS_SESSION_START,CUIS_SESSION_NEW,0);
        long fd = native_cuis(CUIS_ENDPOINT_FD,session,CUIS_FD_ACQUIRE);
#endif
        ptest_begin("same-PROCESS replacement staging (not Pexec200)");
        /* Public mode200 is enabled with this test configuration: a missing
         * image fails before any commit and leaves this runner in place. */
        ptest_assert_msg(test_launch(200, "C:\\NO970.TOS", 0)==-33L,
                         "public mode200 fails before commit and keeps the caller");
#if defined(__x86_64__) && defined(TEST_WITH_CUIS)
        ptest_assert_msg(session >= 0 && fd >= 0 &&
                         Fcntl((short)fd,(long)(uintptr_t)&clock,CUIS_FD_CLOCK) == 0,
                         "aborted public replacement leaves the CUIS descriptor usable");
#endif
        ptest_assert_msg(pclone_trap(0,0xc9700000UL)==0,"warm executable staging owners");
        ptest_assert_msg(pclone_trap(0,0xc9700100UL)==0,"warm real executable staging and disposal");
        for(stage=0x103;stage<=0x105;stage++)
            ptest_assert_msg(pclone_trap(0,0xc9700000UL+stage)==-36L,
                             "warm canonical foreign construction rejection and cleanup");
#if defined(TEST_WITH_PRIVATE_CLONE_TEST) && defined(TEST_WITH_MMAP)
        ptest_assert_msg(mlt_snapshot(&before)==0,"snapshot before replacement staging");
#endif
        for(cycle=0;cycle<8;cycle++) {
            for(stage=1;stage<=4;stage++)
                ptest_assert_msg(pclone_trap(0,0xc9700000UL+stage)==-39L,
                                 "replacement staging rollback after each owner acquisition");
            ptest_assert_msg(pclone_trap(0,0xc9700000UL)==0,
                             "private staging receipt validates across cooperative yield and abort");
            ptest_assert_msg(pclone_trap(0,0xc9700100UL)==0,
                             "existing loader stages an executable and aborts");
            ptest_assert_msg(pclone_trap(0,0xc9700101UL)==-33L,
                             "missing executable leaves old execution runnable");
            ptest_assert_msg(pclone_trap(0,0xc9700102UL)<0,
                             "truncated executable rolls back staged image resources");
            for(stage=0x103;stage<=0x105;stage++)
                ptest_assert_msg(pclone_trap(0,0xc9700000UL+stage)==-36L,
                                 "prepared THREAD/member associations reject selected and shared source roots");
            ptest_assert_msg(Pgetpid()==parent,"replacement staging never substitutes a new PID");
#if defined(TEST_WITH_PRIVATE_CLONE_TEST) && defined(TEST_WITH_MMAP)
            ptest_assert_msg(mlt_snapshot(&after)==0,"snapshot after replacement staging rollback");
            mlt_equal(&before,&after);
#endif
        }
#if defined(__x86_64__) && defined(TEST_WITH_CUIS)
        ptest_assert_msg(Fcntl((short)fd,(long)(uintptr_t)&clock,CUIS_FD_CLOCK) == 0,
                         "all reversible replacement stages preserve the same CUIS descriptor");
        native_test_end(session);
#endif
        ptest_pass();
        if(!ptest_failures())conws("native reversible executable staging ownership (not Pexec200): PASS\r\n");
    }
#endif
#if defined(TEST_WITH_PROCESS_FILES)
    test_process_files();
#if defined(TEST_WITH_PRIVATE_CLONE_TEST)
    test_process_search();
#endif
#endif
#if defined(TEST_WITH_FORK_RETURN_TEST)
    test_saved_return();
#endif
#if defined(TEST_WITH_PRIVATE_CLONE_TEST)
    test_private_aspace();
#if defined(TEST_WITH_MMAP)
    test_mapping_lifetime();
#endif
#endif
    ptest_begin("pclone managed execution");
    test_runnable();
    ptest_pass();
#if defined(__mc68000__)
    if (has_fpu && clone_fpu_expected_iar != 0x12345678UL)
        conws("m68k FPIAR write/read is not modeled; observable value preserved\r\n");
#endif
    if (!ptest_failures()) {
        if (phase1_contract_exercised) {
            conws("native Pclone ABI prefix/flags/pointers/atomic outputs: PASS\r\n");
            conws("native shared image execute policy nested/orphan: PASS\r\n");
        }
#if defined(__mc68000__)
        if (has_fpu && clone_fpu_expected_iar == 0x12345678UL)
            conws("native m68k nonzero FPIAR: PASS\r\n");
#endif
        conws("pclone native runnable NEW_PROCESS/SAME_PROCESS: PASS\r\n");
        conws("native public PROCESS wait ABI and reaping: PASS\r\n");
#if defined(TEST_WITH_MULTITHREADING)
        conws("native Pthjoin: PASS\r\n");
#endif
#if defined(TEST_WITH_MULTITHREADING)
        conws("native Ptermgrp: PASS\r\n");
        conws("native libc exit: PASS\r\n");
#if defined(__x86_64__) && defined(TEST_WITH_CUIS)
        conws("native CUIS delay cancellation: PASS\r\n");
        conws("native CUIS retained event cancellation: PASS\r\n");
        conws("native CUIS window/session retirement: PASS\r\n");
        conws("native CUIS exclusive combined wait lifetime: PASS\r\n");
        conws("native CUIS admitted key/button cancellation: PASS\r\n");
#endif
#endif
    }
}
#endif
#if defined(TEST_WITH_EXEC_REPLACEMENT_TEST) && defined(__mc68000__) && \
    defined(TEST_HAS_PRG_FIXTURES) && defined(TEST_WITH_ELF_LOADER) && \
    (defined(TEST_WITH_FORK) || defined(TEST_WITH_SHARED_VM_PEXEC))
static void exec200_acceptance_case(const char *source,const char *tail,const char *description)
{
    long result;
#if defined(TEST_WITH_PRIVATE_CLONE_TEST) && defined(TEST_WITH_MMAP)
    int before=mlt_snapshot(&mlt_before)==0, after, conserved;
    ptest_assert_msg(before,"snapshot before m68k Pexec acceptance case");
#endif
    result=test_launch(0, source, tail + 1);
    ptest_assert_msg(result==0,description);
#if defined(TEST_WITH_PRIVATE_CLONE_TEST) && defined(TEST_WITH_MMAP)
    after=mlt_snapshot(&mlt_after)==0;
    ptest_assert_msg(after,"snapshot after m68k Pexec acceptance case");
    conserved=before && after && mlt_equal(&mlt_before,&mlt_after);
    if (!conserved) return;
#endif
    if (!result) { conws(description); conws(": PASS\r\n"); }
}
#endif

void test_pclone(void);
void test_pclone(void)
{
    ptest_begin("pclone");
#if !defined(TEST_WITH_FPOLL_TIME64) && (defined(__arm__) || defined(__mc68000__) || defined(__x86_64__))
    ptest_assert_msg(trap_1_wllll(GEMDOS_FPOLL_TIME64, 0, 0, 0, 0) == -32L,
                     "disabled Fpoll_time64 returns EINVFN");
#if defined(__mc68000__)
    ptest_assert_msg(trap_1_wlll(GEMDOS_FPOLL, 0, 0, 0) == -32L &&
                     trap_1_wwlll(GEMDOS_FSELECT, 1, 0, 0, 0) == -32L,
                     "disabled m68k poll adapters return EINVFN");
#endif
#endif
#if (defined(__arm__) || defined(__mc68000__) || defined(__x86_64__)) && (!defined(TEST_WITH_MULTITHREADING) || !defined(TEST_WITH_USER_ASPACE))
    ptest_assert_msg(pclone_trap((void *)0x80001000UL,32) == -32L,
                     "disabled/non-MMU Pclone fails before reading invalid user input");
#endif
    /* These no-argument calls must fail before creating a child or blocking
     * the parent until saved-context/private-VM/exec-detach support exists.
     * Exercise the actual native trap and signed error result repeatedly. */
#if !defined(TEST_WITH_FORK)
    {
        long pid = Pgetpid();
        int fork_cycle;
        for (fork_cycle = 0; fork_cycle < 16; fork_cycle++) {
            ptest_assert_msg(Pfork() == -32L,"Pfork capability gate returns EINVFN");
            ptest_assert_msg(Pvfork() == -32L,"Pvfork capability gate returns EINVFN without blocking");
        }
        ptest_assert_msg(Pgetpid() == pid,"rejected fork preserves caller PID");
    }
#endif
#if defined(TEST_WITH_PRIVATE_CLONE_TEST)
    ptest_assert_msg(private_query(1)==0 && private_query(2)==0,"initial COW frame/reference baseline");
#endif
#if defined(TEST_WITH_MULTITHREADING) && defined(TEST_WITH_USER_ASPACE) && (defined(__arm__) || defined(__mc68000__) || defined(__x86_64__))
    {
        static unsigned char stack[256] __attribute__((aligned(16)));
        int32_t tid = 0x12345678;
        struct ptos_clone_args args = { 0 };
        args.entry = child_entry;
        args.stack_base = stack;
        args.stack_size = sizeof(stack);
        args.child_tid = &tid;
        ptest_assert_msg(pclone_trap(&args,sizeof(args)) == -32L,"valid request must reach unavailable backend");
        ptest_assert_msg(pclone_trap(0,sizeof(args)) == -40L,"null structure must fail");
        ptest_assert_msg(pclone_trap((void *)0xffff0000UL,sizeof(args)) == -40L,"inaccessible structure must fail");
        ptest_assert_msg(pclone_trap(&args,PTOS_CLONE_ARGS_MIN_SIZE-1) == -25L,"short structure must fail");
        ptest_assert_msg(pclone_trap((void *)0x80001000UL,sizeof(args)) == -40L,"high-bit pointer must not be truncated");
        ptest_assert_msg(pclone_trap(&args,0xffffffffUL) == -40L,"negative-looking size must not wrap");
#ifndef TEST_WITH_MULTITHREADING
        args.flags = CLONE_VM;
        ptest_assert_msg(pclone_trap(&args,28) == -32L,"unmanaged context cannot publish shared-VM clone");
        args.flags = CLONE_VM | CLONE_SAME_PROCESS;
        ptest_assert_msg(pclone_trap(&args,32) == -32L,"same-process startup remains unavailable");
#endif
        args.flags = 0x80000000U;
        ptest_assert_msg(pclone_trap(&args,sizeof(args)) == -25L,"reserved flag must fail");
        args.flags = 0; args.entry = (void (*)(void *))0xffff0000UL;
        ptest_assert_msg(pclone_trap(&args,sizeof(args)) == -40L,"inaccessible entry must fail");
        args.entry = child_entry; args.child_tid = (int32_t *)0xffff0000UL;
        ptest_assert_msg(pclone_trap(&args,sizeof(args)) == -40L,"unwritable output must fail");
        ptest_assert_msg(tid == 0x12345678,"failure must not publish a child TID");
        ptest_assert_msg(entry_ran == 0,"no child entry may run");
    }
#endif
#if defined(TEST_WITH_MULTITHREADING) && (defined(__arm__) || defined(__mc68000__) || defined(__x86_64__))
    {
        long child, status;
        /* The shell may itself own the group. A nested synchronous Pexec is
         * intentionally a launcher continuation, not a second managed task.
         * Use the standard async launch to test Pclone's managed contract. */

        /* Publish the parent prefix before the fresh worker appends its log. */
        ptest_log_flush();
        child = test_launch(100, "runtests.tos", "--clone");
        ptest_assert_msg(child > 0,"managed clone test worker must start");
        if (child > 0) {
            status = Pwaitpid(child,0,0);
            ptest_assert_msg((status >> 16) == child && !(status & 65535),
                             "managed clone execution worker must pass");
#if defined(__x86_64__) && defined(TEST_WITH_CUIS) && defined(TEST_WITH_MULTITHREADING)
            if ((status>>16)==child && !(status&65535))
                conws("native CUIS retained stream ownership: PASS (parent verified)\r\n");
#endif
        }
#if defined(TEST_WITH_FORK) || (defined(TEST_WITH_FORK_RETURN_TEST) && defined(TEST_WITH_PRIVATE_CLONE_TEST))
        /* Keep the new fixture out of this self-reloading image: three
         * classic PRG copies must fit the unchanged procmem window. */
        ptest_log_flush();
        child=test_launch(100, "FORKPAR.TOS", 0);
        ptest_assert_msg(child>0,"COW parent-policy companion starts as a managed PROCESS");
        if(child>0) {
            status=Pwaitpid(child,0,0);
            ptest_assert_msg((status>>16)==child && !(status&65535),
                             "COW parent-policy companion completes all native controls");
            ptest_assert_msg(Pwaitpid(child,1,0)<0,"COW parent-policy companion reaped exactly once");
        }
#endif
#if defined(TEST_WITH_IMAGE_POLICY_TEST)
        ptest_log_flush();
        child=test_launch(100, "IMAGEPOL.TOS", 0);
        ptest_assert_msg(child>0,"immutable image-policy companion starts managed");
        if(child>0) {
            status=Pwaitpid(child,0,0);
            ptest_assert_msg((status>>16)==child && !(status&65535),"immutable image-policy companion passes");
            ptest_assert_msg(Pwaitpid(child,1,0)<0,"immutable image-policy companion reaped once");
        }
#endif
#if defined(TEST_WITH_EXEC_HANDOFF_TEST)
        ptest_log_flush();
        child = test_launch(100, "EXECHAND.TOS", 0);
        ptest_assert_msg(child > 0,"managed execution transport companion starts");
        if (child > 0) {
            status = Pwaitpid(child,0,0);
            ptest_assert_msg((status >> 16) == child && !(status & 65535),
                             "same-PROCESS transport later completes once");
            ptest_assert_msg(Pwaitpid(child,1,0) < 0,"transport companion reaped once");
        }
#endif
#if defined(TEST_WITH_EXEC_REPLACEMENT_TEST)
        ptest_log_flush();
#if defined(TEST_WITH_PRIVATE_CLONE_TEST) && defined(TEST_WITH_MMAP)
        /* Every success path, not only the injected failures, must retire
         * the old roots, containers, environments and stacks exactly. */
        ptest_assert_msg(mlt_snapshot(&mlt_before)==0,"snapshot before Pexec(200) runs");
#endif
        child = test_launch(100, "EXEC200.TOS", 0);
        ptest_assert_msg(child > 0,"Pexec(200) subject starts as a managed PROCESS");
        if (child > 0) {
            long event = exec200_probe((const void *)(long)child, EXEC_REPLACE_WAIT + 0);
            long go;
            /* One committed generation, observed while the PROCESS is live. */
            ptest_assert_msg((event & 0x1ff) == 1,"committed-exec generation 1 observed, not completion");
            ptest_assert_msg(Pwaitpid(child,1,0) == 0,"exec neither completes nor publishes the PROCESS for reaping");
            go = Fcreate("GO970.TMP",0);
            ptest_assert_msg(go >= 0,"release the replaced image");
            if (go >= 0) Fclose((short)go);
            status = Pwaitpid(child,0,0);
            ptest_assert_msg((status >> 16) == child && (status & 65535) == 70,
                             "replaced PROCESS later completes once, from its final image");
            ptest_assert_msg(Pwaitpid(child,1,0) < 0,"replaced PROCESS reaped once");
            ptest_assert_msg(Fdelete("GO970.TMP") == 0 && Fdelete("EXEC200.TMP") == 0,
                             "Pexec(200) test files");
        }
#if defined(TEST_HAS_PRG_FIXTURES) && defined(TEST_WITH_ELF_LOADER)
        ptest_log_flush();
        ptest_assert_msg(test_launch(0, "EXEC200.TOS", "P") == 70,
                         "dual-loader PRG-to-PRG replacement chain completes");
        ptest_assert_msg(Fdelete("EXEC200.TMP") == 0,"PRG-to-PRG test file");
#endif
        /* The same subject as an anchored Pexec(0) child (#1015): replaced
         * in its own PROCESS while this THREAD waits for exactly it. */
        ptest_log_flush();
        ptest_assert_msg(test_launch(0, "EXEC200.TOS", "A") == 70,
                         "anchored Pexec(0) child's Pexec(200) chain completes once");
        ptest_assert_msg(Pwaitpid(-1,1,0) == -33L,"anchored Pexec(200) subject reaped by Pexec(0) only");
        ptest_assert_msg(Fdelete("EXEC200.TMP") == 0,"anchored Pexec(200) test file");
#if PCLONE_NESTED_CARRIER
        /* And as a synchronously nested child: replaced through its
         * launcher frame, and this Pexec(0) returns its final status. */
        ptest_log_flush();
        pclone_nest_synchronous(1);
        ptest_assert_msg(test_launch(0, "EXEC200.TOS", "N") == 70,
                         "nested Pexec(200) relaunch completes once through the launcher");
        pclone_nest_synchronous(0);
        ptest_assert_msg(Fdelete("EXEC200.TMP") == 0,"nested Pexec(200) test file");
#endif
#if defined(TEST_WITH_PRIVATE_CLONE_TEST) && defined(TEST_WITH_MMAP)
        ptest_assert_msg(mlt_snapshot(&mlt_after)==0,"snapshot after Pexec(200) runs");
        mlt_equal(&mlt_before,&mlt_after);
#endif
#if defined(__mc68000__) && defined(TEST_HAS_PRG_FIXTURES) && defined(TEST_WITH_ELF_LOADER)
#if defined(TEST_WITH_FORK)
        ptest_log_flush();
        exec200_acceptance_case("EXEC200.TOS","\001V","native Pvfork Pexec(200) PRG to ELF");
        exec200_acceptance_case("EXEC200B.TOS","\001V","native Pvfork Pexec(200) ELF to PRG");
#endif
#if defined(TEST_WITH_SHARED_VM_PEXEC)
        ptest_log_flush();
        exec200_acceptance_case("EXEC200B.TOS","\001L",
                                "native ELF caller Pexec(5/7, 4/6/104/106) PRG startup and ownership");
#endif
#endif
#endif
    }
#endif
#if defined(TEST_WITH_PRIVATE_CLONE_TEST)
    ptest_assert_msg(private_query(1)==0 && private_query(2)==0,"final COW frame/reference baseline after both exits");
#endif
    ptest_pass();
}
