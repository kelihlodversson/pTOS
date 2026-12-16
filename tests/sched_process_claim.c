/* Production wait selection/claim code. Reuse explicit host CPU endpoints. */
#define main result_wait_fixture_main
#include "sched_result_wait.c"
#undef main
int main(void)
{
    KERNEL_TASK first,second;
    CHILD_WAIT own = { .parent = &process_pd, .pid = 41, .owner = 9, .tid = 17 };
    CHILD_WAIT foreign = { .parent = &process_pd, .pid = -1, .owner = 9, .tid = 18 };
    memset(&first,0,sizeof(first));memset(&second,0,sizeof(second));
    scheduler.tasks=&first;first.next_task=&second;
    first.parent=second.parent=&process_pd;first.pid=41;second.pid=42;
    first.asynchronous=second.asynchronous=TRUE;
    first.state=TASK_ZOMBIE;second.state=TASK_BLOCKED;
    first.synchronous_wait_process=9;first.synchronous_waiter=17;
    assert(process_wait_target(&first,&own) && process_wait_claim_available(&first,&own));
    assert(!process_wait_target(&second,&own));
    assert(!process_wait_claim_available(&first,&foreign));
    /* A claimed zombie cannot make another wait-any busy-spin while its
     * independently eligible child is still blocked. */
    assert(!child_ready(&foreign));
    second.state=TASK_ZOMBIE;assert(child_ready(&foreign));
    foreign.pid=41;assert(child_ready(&foreign)); /* no eligible child => error retry */
    process_wait_release_claim(&foreign);
    assert(first.synchronous_wait_process==9 && first.synchronous_waiter==17);
    own.owner=10;process_wait_release_claim(&own);
    assert(first.synchronous_wait_process==9);
    own.owner=9;process_wait_release_claim(&own);
    assert(!first.synchronous_wait_process && !first.synchronous_waiter && irq_flags==0x200);
    assert(process_wait_claim_available(&first,&foreign));
    /* The production delivery pin excludes both unrelated and exact recursive
     * consumers, and waits for the original CPU/THREAD departure acknowledgement. */
    own.owner=9;
    first.execution.on_cpu=TRUE;
    assert(!process_wait_pin(&first,&own));
    first.execution.on_cpu=FALSE;first.thread=&thread;
    assert(!process_wait_pin(&first,&own));
    first.thread=NULL;first.dependents=1;
    assert(!process_wait_pin(&first,&own));
    first.dependents=0;
    {
        KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_RUNQUEUE);
        assert(process_wait_pin(&first,&own));
        assert(!process_wait_pin(&first,&own) && !process_wait_pin(&first,&foreign));
        assert(!process_wait_claim_available(&first,&own));
        assert(!child_deliverable(&first));
        first.result_delivering=FALSE; /* failed output preparation, no consumption */
        assert(process_wait_pin(&first,&own));
        first.result_delivering=FALSE;
        kowner_leave(&guard);
    }
    first.state=TASK_RETIRING;assert(!process_wait_target(&first,&own));
    first.state=TASK_RESERVED;assert(!process_wait_target(&first,&own));
    first.state=TASK_UNUSED;assert(!process_wait_target(&first,&own));
    puts("Production PROCESS wait claims: delivery pin, CPU/THREAD quiescence, recursive-consumer exclusion, identity, retirement and balanced error/cancel release: PASS (host CPU model)");
    return 0;
}
