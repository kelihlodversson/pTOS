/* A small independently loaded PROCESS for authentic timer GPR/FPU proof.
 * Its root is created by the loader, including on ROM-window MMU backends
 * whose existing private-clone operation deliberately returns EINVFN. */
#include "../entry_args.h"
#include <mint/osbind.h>
#include <mint/mintbind.h>
#include "../../include/pclone.h"
#include "trap.h"
#include "preempt_patterns.h"
#if defined(__mc68000__)
long _stksize=8192;
#endif
int main(int argc, char **argv)
{
    unsigned role=test_entry_argument(argc, argv)[0] == '1',attempt=0;
    long report[3],fd,error=0;
#if defined(__mc68000__)
    long fpu=0;
    (void)Ssystem(S_GETCOOKIE,0x5f465055L,&fpu);
#endif
    report[0]=pclone_trap(0,0xc8920100UL);report[1]=Pgetpid();
#if defined(__mc68000__)
    report[2]=fpu;
#else
    report[2]=1; /* these probes unconditionally execute their FPU patterns */
#endif
    fd=Fcreate(role?"PREEMPR1.DAT":"PREEMPR0.DAT",0);
    if(fd<0)return 81;
    if(Fwrite((short)fd,sizeof(report),report)!=sizeof(report))error=1;
    (void)Fclose((short)fd);
    if(error)return 82;
    do {
        fd=Fopen("PREEMPG.ON",0);
        if(fd<0)(void)Syield(); /* outside the register observation window */
    }while(fd<0 && ++attempt<1024);
    if(fd<0)return 84;
    (void)Fclose((short)fd);
    error=run_preempt_patterns(role,report[2]);
    return error?80+error:0;
}
