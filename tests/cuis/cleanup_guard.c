/* Production execution guard; only IRQ mechanics and identities are modeled. */
#include <stdio.h>
#include <stdlib.h>
#include "emutos.h"
#include "string.h"
#include "scheduler_irq_model.h"
#include "../../bdos/native_sched.c"
#define CHECK(c) do { if (!(c)) { fprintf(stderr,"cleanup guard:%d: %s\n",__LINE__,#c); abort(); } } while (0)
static PD parent, nested;
static KERNEL_TASK tasks[2];
static char nested_thread;
static ULONG tids[3]={17,18,19};
static BOOL pending, expect_panic;
static unsigned deliveries;
static UWORD delivered_status;
static jmp_buf fatal, delivered;
static KTHREAD *identity(unsigned i) { return i==2 ? (KTHREAD *)&nested_thread : (KTHREAD *)&tasks[i]; }
BOOL kthread_is_executing(const KTHREAD *t) { return t==identity(0) || t==identity(1) || t==identity(2); }
KPROC *kthread_process(const KTHREAD *t)
{ CHECK(kthread_is_executing(t)); return t==identity(2) ? (KPROC *)&nested : (KPROC *)&parent; }
ULONG kthread_tid(const KTHREAD *t) { CHECK(kthread_is_executing(t)); return tids[t==identity(0) ? 0:t==identity(1) ? 1:2]; }
BOOL kproc_group_status(const KPROC *p,UWORD *status)
{ CHECK(p==(KPROC *)&parent || p==(KPROC *)&nested); if(status)*status=0x2468; return p==(KPROC *)&parent && pending; }
BOOL kproc_request_group_exit(KPROC *p,UWORD status)
{ (void)p; (void)status; abort(); } /* Protected Ptermgrp must reject before admission. */
void xterm(UWORD status) { delivered_status=status; deliveries++; longjmp(delivered,1); }
void panic(const char *format,...)
{ (void)format; if(expect_panic)longjmp(fatal,1); abort(); }
#define BAD(operation) do { expect_panic=TRUE; if(!setjmp(fatal)) { operation; abort(); } expect_panic=FALSE; scheduler_model_flags=0x200; } while(0)
int main(void)
{
    KSCHED_CLEANUP_SCOPE outer={0}, inner={0}, child={0}, empty={0}, stale;
    KSCHED_NESTED associated={0};
    run=&parent; scheduler.active=TRUE; scheduler.tasks=tasks; execution_cpu.current=&tasks[0];
    tasks[0].program=tasks[1].program=&parent;
    tasks[0].process=tasks[1].process=(KPROC *)&parent;
    tasks[0].thread=identity(0); tasks[1].thread=identity(1);
    tasks[0].state=tasks[1].state=TASK_RUNNING;
    tasks[0].execution.identity=11; tasks[1].execution.identity=12;
    pending=TRUE; /* Guard entry does not clear or consume an existing request. */
    ksched_cleanup_begin(&outer); ksched_cleanup_begin(&inner);
    CHECK(ksched_cleanup_active() && ksched_cancellation_pending() && tasks[0].cleanup.depth==2);
    ksched_cancel_point(); CHECK(!deliveries && ksched_termgrp(7)==EACCDN);
    BAD(ksched_cleanup_end(&outer)); CHECK(tasks[0].cleanup.depth==2);
    BAD(ksched_cleanup_begin(&outer));
    run=&nested; CHECK(!ksched_cleanup_active() && !ksched_cancellation_pending());
    ksched_cleanup_begin(&child); CHECK(!child.thread && child.active);
    ksched_cleanup_end(&child); run=&parent;
    CHECK(ksched_cleanup_active() && tasks[0].cleanup.depth==2);
    /* A real associated child owns its own ticket chain. Parent tickets and
     * pending cancellation survive nested guards and a rejected cross-owner
     * release, then authenticate again after restoration. */
    associated.program=&nested; associated.process=(KPROC *)&nested;
    associated.thread=identity(2); associated.state=NESTED_ACTIVE;
    tasks[0].nested=&associated; run=&nested;
    CHECK(!ksched_cleanup_active() && !ksched_cancellation_pending());
    ksched_cleanup_begin(&child);
    CHECK(child.thread==identity(2) && associated.cleanup.depth==1 && tasks[0].cleanup.depth==2);
    CHECK(ksched_cleanup_active() && ksched_termgrp(7)==EINVFN);
    ksched_cancel_point(); CHECK(!deliveries);
    BAD(ksched_cleanup_end(&inner));
    ksched_cleanup_end(&child); CHECK(!associated.cleanup.depth);
    tasks[0].nested=NULL; run=&parent;
    CHECK(ksched_cleanup_active() && ksched_cancellation_pending() && tasks[0].cleanup.depth==2);
    execution_cpu.current=&tasks[1]; CHECK(!ksched_cleanup_active() && ksched_cancellation_pending());
    BAD(ksched_cleanup_end(&inner)); CHECK(!tasks[1].cleanup.depth);
    execution_cpu.current=&tasks[0];
    tasks[0].execution.identity++; BAD(ksched_cleanup_end(&inner)); tasks[0].execution.identity--;
    tids[0]++; BAD(ksched_cleanup_end(&inner)); tids[0]--;
    tasks[0].process=(KPROC *)&nested; BAD(ksched_cleanup_end(&inner)); tasks[0].process=(KPROC *)&parent;
    ksched_cleanup_end(&inner); CHECK(ksched_cleanup_active());
    stale=outer;
    ksched_cleanup_end(&outer); CHECK(!ksched_cleanup_active() && !deliveries && pending);
    ksched_cleanup_begin(&inner); BAD(ksched_cleanup_end(&stale)); ksched_cleanup_end(&inner);
    BAD(ksched_cleanup_end(&outer)); BAD(ksched_cleanup_end(&empty));
    if (!setjmp(delivered)) { ksched_cancel_point(); abort(); }
    CHECK(deliveries==1 && delivered_status==0x2468 && pending);

    pending=FALSE;
    ksched_cleanup_begin(&outer);
    ksched_console_break();
    CHECK(ksched_console_break_pending());
    ksched_cancel_point(); CHECK(deliveries==1);
    execution_cpu.current=&tasks[1]; CHECK(!ksched_console_break_pending());
    execution_cpu.current=&tasks[0]; tasks[0].nested=&associated; run=&nested;
    CHECK(!ksched_console_break_pending());
    ksched_cleanup_begin(&child);
    ksched_console_break();
    ksched_cleanup_end(&child);
    CHECK(ksched_console_break_pending() && deliveries==1);
    if (!setjmp(delivered)) { ksched_cancel_point(); abort(); }
    CHECK(deliveries==2 && delivered_status==(UWORD)-32 && !ksched_console_break_pending());
    tasks[0].nested=NULL; run=&parent;
    CHECK(ksched_console_break_pending() && ksched_cleanup_active());
    ksched_cleanup_end(&outer);
    if (!setjmp(delivered)) { ksched_cancel_point(); abort(); }
    CHECK(deliveries==3 && delivered_status==(UWORD)-32 && !ksched_console_break_pending());

    /* A classic child can use a managed parent's carrier without a THREAD. */
    legacy_cleanup_process=&nested;
    run=&nested;
    ksched_cleanup_begin(&outer); ksched_cleanup_begin(&inner);
    CHECK(!inner.thread && legacy_cleanup_state.depth==2 && ksched_cleanup_active());
    ksched_console_break();
    ksched_cancel_point(); CHECK(deliveries==3 && ksched_console_break_pending());
    BAD(ksched_cleanup_end(&outer));
    ksched_cleanup_end(&inner);
    run=&parent;
    CHECK(!ksched_cleanup_active() && !ksched_console_break_pending());
    ksched_cancel_point(); CHECK(deliveries==3);
    run=&nested;
    ksched_cleanup_end(&outer);
    CHECK(!ksched_cleanup_active() && ksched_console_break_pending());
    if (!setjmp(delivered)) { ksched_cancel_point(); abort(); }
    CHECK(deliveries==4 && delivered_status==(UWORD)-32 && !ksched_console_break_pending());

    run=&parent;
    execution_cpu.current=NULL; ksched_cleanup_begin(&child); ksched_cleanup_end(&child);
    CHECK(!tasks[0].cleanup.depth && !tasks[1].cleanup.depth && scheduler_model_flags==0x200);
    puts("Production cleanup guard: pending latch, managed and classic owners, identity/LIFO rejection and explicit checkpoint: PASS");
    return 0;
}

/* The architecture regression executes this MMU/allocator probe; this hosted
 * scheduler fixture models CPU and memory ownership instead. */
void kproc_region_selftest(void) {}
