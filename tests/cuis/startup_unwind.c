/* Published startup teardown enforces root ownership and no disk-error unwind.
 * Kernel panic is captured only by this host fixture, never recovered in vivo. */
#include <stdio.h>
#include <stdlib.h>
#include "emutos.h"
#include "../../bdos/thread_startup.c"
#if CONF_WITH_MULTITHREADING
static FS_ERROR_STATE fixture_error;
FS_ERROR_STATE *fs_error_current(void) { return &fixture_error; }
#else
FS_ERROR_STATE fs_legacy_error;
#endif
#define CHECK(c) do { if (!(c)) abort(); } while (0)
static THREAD_STARTUP_DRAFT record;
static THREAD_STARTUP_DRAFT *handle;
static UWORD phase, released, freed;
static jmp_buf fatal, original;

BOOL ksched_startup_reclaimable(const THREAD_STARTUP_DRAFT *draft)
{ CHECK(draft == &record); return phase != 2; }
void kaspace_lease_release(KASPACE_LEASE **lease) { CHECK(!*lease); }
void kaspace_put(KASPACE *space) { CHECK(!space); }
void thread_startup_arch_abort(void *image) { CHECK(!image); }
void thread_startup_arch_bridge_release(void **bridge) { CHECK(!*bridge); }
void kfree(void *p) { CHECK(p == &record); freed++; }
static void observer_release(void *context)
{
    CHECK(context == &record && !released); released++;
    errcode=-101; errdrv=7; rwerr=-102;
    if (phase == 1) longjmp(errbuf,1);
}
void panic(const char *fmt, ...)
{
    CHECK((phase == 1 && !strcmp(fmt,"startup reclaim: cleanup callback escaped")) ||
          (phase == 2 && !strcmp(fmt,"startup reclaim outside stopped scheduler root")) ||
          (phase == 3 && !strcmp(fmt,"startup abort after publication")));
    longjmp(fatal,1);
}
int main(void)
{
    for (phase = 0; phase < 4; phase++) {
        memset(&record,0,sizeof(record)); record.state = THREAD_STARTUP_RUNNABLE;
        record.observer.release = observer_release; record.observer_context = &record;
        handle = &record; released = freed = 0;
        errcode=-31; errdrv=3; rwerr=-32;
        memset(errbuf,0x5a,sizeof(errbuf)); memcpy(original,errbuf,sizeof(errbuf));
        if (!setjmp(fatal)) {
            if (phase == 3) thread_startup_abort(&handle);
            else thread_startup_reclaim(&handle);
            CHECK(!phase);
        } else CHECK(phase);
        CHECK(!memcmp(original,errbuf,sizeof(errbuf)));
        CHECK(errcode==-31 && errdrv==3 && rwerr==-32);
        CHECK(released == (phase <= 1 ? 1 : 0) && freed == (phase == 0 ? 1 : 0));
        if (phase <= 1) {
            CHECK(!handle);
            thread_startup_abort(&handle); /* consumed even on fatal callback */
            CHECK(released == 1);
        } else CHECK(handle == &record);
    }
    puts("Published startup root ownership and callback fail-stop: PASS");
    return 0;
}
