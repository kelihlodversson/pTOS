/* Production owned-rights backend; loader and canonical identity are modeled.
 * Actual loader/admission and KPROC completion have independent native tests. */
#include <stdio.h>
#include <stdlib.h>
#include "emutos.h"
#include "string.h"
#include "../bdos/process_exec.c"
#define CHECK(c) do { if (!(c)) { fprintf(stderr,"exec handles:%d: %s\n",__LINE__,#c); abort(); } } while (0)
static ULONG cleanup_nesting;
static BOOL cancellation_pending;
BOOL ksched_cancellation_pending(void) { return cancellation_pending; }
void ksched_cleanup_begin(KSCHED_CLEANUP_SCOPE *scope)
{ CHECK(!scope->active); scope->active=TRUE; scope->depth=++cleanup_nesting; }
void ksched_cleanup_end(KSCHED_CLEANUP_SCOPE *scope)
{ CHECK(scope->active && scope->depth==cleanup_nesting); cleanup_nesting--; scope->active=FALSE; }
struct identity {
    struct process_exec_handle *handles;
    PD *pd;
    unsigned refs;
    UQUAD exec_closes;
    BOOL resources;
    LONG cleanup_error;
    PROCESS_COMPLETION completion;
};
static PD first_pd, second_pd;
static struct identity first, second, children[16];
static unsigned loads, allocations, frees, cancellations, publications;
static LONG load_error, commit_error;
static unsigned cancel_requests;
static BOOL request_mode;
static BOOL fail_allocate;
static int fail_after=-1;
static void test_request_engine(KPROC *owner);
LONG kproc_ref_file_cleanup(const KPROC *p,ULONG *transferred)
{ const struct identity *i=(const struct identity *)p; CHECK(i && !i->resources && i->refs); if(transferred)*transferred=!!i->cleanup_error; return i->cleanup_error; }
PD *run=&first_pd;
VADDR kproc_private_environment(PD *pd)
{ CHECK(pd==run); return (VADDR)(uintptr_t)USERPTR_TO_PTR(pd->p_env); }
struct process_exec_handle **kproc_exec_handles(KPROC *p)
{ return p ? &((struct identity *)p)->handles : NULL; }
void kproc_publish_exec_close(KPROC *p) { ((struct identity *)p)->exec_closes++; }
PD *kproc_live_pd(const KPROC *p) { return p ? ((const struct identity *)p)->pd : NULL; }
void *kalloc(ULONG bytes) { void *p; if(fail_allocate || fail_after==0)return NULL; if(fail_after>0)fail_after--; p=calloc(1,bytes); if(p)allocations++; return p; }
void kfree(void *p) { CHECK(p); frees++; free(p); }
KPROC *kproc_retain_identity(KPROC *p)
{ struct identity *i=(struct identity *)p; if(i->refs==~0U)return NULL; CHECK(i->refs); i->refs++; return p; }
void process_observer_release(PROCESS_OBSERVER **p)
{ struct identity *i; if(!p||!*p)return; i=(struct identity *)*p; CHECK(i->refs); i->refs--; *p=NULL; }
BOOL process_observer_snapshot(const PROCESS_OBSERVER *p, PROCESS_COMPLETION *out)
{ CHECK(p&&out); *out=((const struct identity *)p)->completion; return TRUE; }
long proc_exec_prepare(char *path,char *tail,char *env,char *cwd,ULONG policy,KPROC **out,void **prepared,const struct dl_start_vectors *vectors)
{
    struct identity *child;
    CHECK(!*out && !*prepared && path && cwd && policy<=PROCESS_EXEC_DEFER_REPLACEMENT);
    if (vectors) {
        CHECK(!tail && !env && vectors->argc==2 && vectors->envc==1);
        CHECK(!strcmp(path,"program") && !strcmp(cwd,"C:\\DIR") &&
              !strcmp(vectors->argv[0],"chosen") && !*vectors->argv[1] && !vectors->argv[2] &&
              !strcmp(vectors->envp[0],"A=B") && !vectors->envp[1]);
        CHECK(vectors->classic_tail[0]==3 && !memcmp(vectors->classic_tail+1,"one",4));
    } else {
        CHECK(tail && env);
        if(request_mode) CHECK(!strcmp(path,"program") && !strcmp(tail,"tail") &&
                              !memcmp(env,"A=B\0",5) && !strcmp(cwd,"C:\\DIR"));
    }
    if(load_error)return load_error;
    CHECK(loads<16); child=&children[loads++];
    child->refs=2; child->resources=TRUE;
    child->completion.state=PROCESS_UNSTARTED; child->completion.pid=42;
    *out=(KPROC *)child; *prepared=child; return E_OK;
}
LONG ksched_process_publish(void **slot)
{
    struct identity *child=*slot;
    CHECK(child && child->refs>=2 && child->resources);
    *slot=NULL; publications++; child->completion.state=PROCESS_RUNNING; return child->completion.pid;
}
void ksched_process_cancel(void **slot)
{
    struct identity *child=*slot;
    CHECK(child && child->refs>=2 && child->resources);
    *slot=NULL; child->resources=FALSE; child->completion.state=PROCESS_ABANDONED;
    child->refs--; cancellations++;
}
LONG ksched_process_commit(void **slot) { return commit_error ? commit_error : ksched_process_publish(slot); }
LONG ksched_defer_cancel(void) { cancel_requests++; return E_OK; }
int main(void)
{
    KPROC *owner=(KPROC *)&first, *foreign=(KPROC *)&second;
    PROCESS_OBSERVER *lease=NULL;
    PROCESS_COMPLETION result;
    LONG one,two,three;
    unsigned loads_before_exhaustion;
    first.pd=&first_pd; second.pd=&second_pd;
    CHECK(proc_exec_handle_prepare(foreign,"p","t","e","d",PROCESS_EXEC_ASYNC)==EACCDN && !loads);
    fail_allocate=TRUE;
    CHECK(proc_exec_handle_prepare(owner,"p","t","e","d",PROCESS_EXEC_ASYNC)==ENSMEM && !loads);
    fail_allocate=FALSE; load_error=EPTHNF;
    CHECK(proc_exec_handle_prepare(owner,"p","t","e","d",PROCESS_EXEC_ASYNC)==EPTHNF && !first.handles && allocations==frees);
    load_error=0;
    one=proc_exec_handle_prepare(owner,"p","t","e","d",PROCESS_EXEC_ASYNC); CHECK(one>0 && !publications);
    CHECK(proc_exec_handle_snapshot(owner,one,&result)==E_OK && result.state==PROCESS_UNSTARTED);
    CHECK(proc_exec_retain_observer(owner,one,TRUE,&lease)==E_OK && children[0].refs==3);
    CHECK(proc_exec_retain_observer(owner,one,TRUE,&lease)==EINVAL);
    children[0].cleanup_error=EWRITF;
    CHECK(proc_exec_handle_close(owner,one)==EWRITF && cancellations==1 && !children[0].resources);
    CHECK(proc_exec_handle_close(owner,one)==EIHNDL && children[0].refs==1);
    CHECK(first.exec_closes==1 && !second.exec_closes);
    CHECK(process_observer_snapshot(lease,&result) && result.state==PROCESS_ABANDONED);
    process_observer_release(&lease); CHECK(!children[0].refs);
    two=proc_exec_handle_prepare(owner,"p","t","e","d",PROCESS_EXEC_ASYNC); CHECK(two>one);
    CHECK(proc_exec_handle_commit(owner,two)==42 && publications==1);
    CHECK(proc_exec_handle_commit(owner,two)==EACCDN && publications==1);
    CHECK(proc_exec_retain_observer(owner,two,TRUE,&lease)==EACCDN && !lease);
    /* Complete and retire the modeled execution; no public Pwait call exists
     * anywhere in this production rights backend. */
    children[1].resources=FALSE; children[1].refs--;
    children[1].completion.state=PROCESS_COMPLETED;
    children[1].completion.kind=PROCESS_COMPLETION_NORMAL;
    children[1].completion.status=0xffff; children[1].completion.order_low=1;
    CHECK(proc_exec_retain_observer(owner,two,FALSE,&lease)==E_OK);
    CHECK(proc_exec_handle_snapshot(owner,two,&result)==E_OK && result.status==0xffff);
    CHECK(proc_exec_handle_snapshot(owner,two,&result)==E_OK && result.order_low==1);
    three=proc_exec_handle_prepare(owner,"p","t","e","d",PROCESS_EXEC_ASYNC); CHECK(three>two);
    children[2].cleanup_error=EWRITF;
    proc_exec_owner_exit(owner);
    CHECK(children[0].cleanup_error==EWRITF && children[2].cleanup_error==EWRITF);
    CHECK(!first.handles && allocations==frees && cancellations==2 && publications==1);
    CHECK(!children[1].resources && children[1].refs==1 && !children[2].refs);
    CHECK(process_observer_snapshot(lease,&result) && result.status==0xffff);
    process_observer_release(&lease);
    /* A fresh canonical owner at a reused PD cannot use the retired rights. */
    second.pd=&first_pd; first.pd=NULL;
    CHECK(proc_exec_handle_snapshot(foreign,two,&result)==EIHNDL);
    CHECK(proc_exec_handle_snapshot(owner,two,&result)==EACCDN);
    test_request_engine(foreign);
    loads_before_exhaustion=loads;
    last_handle=0x7fffffffUL; /* Private host cursor only: production never resets. */
    CHECK(proc_exec_handle_prepare(foreign,"p","t","e","d",PROCESS_EXEC_ASYNC)==EAGAIN && loads==loads_before_exhaustion);
    puts("Production PROCESS rights: private preparation, one commit, close, retained leases, owner retirement and stale handles: PASS");
    return 0;
}

#include "process_exec_request_cases.h"
