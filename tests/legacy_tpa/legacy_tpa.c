/*
 * legacy_tpa.c - regression test for the TOS contract of a classic PRG
 *
 * On the 68k, with every process in an address space of its own, a program in
 * the PRG format is started the way TOS starts it: its TPA is the free memory,
 * its stack pointer is somewhere in the TPA (the startup code chose it, as it
 * always did), and Mshrink() takes back what the program does not need.  (A
 * program in ELF has a private stack and no such TPA, and an ARM or x86-64
 * program is always one.) The native harness launches TPATEST.TOS when the
 * toolchain can produce a classic PRG. Its entry point runs these checks
 * inside that PRG, on its own stack.
 *
 * Copyright (C) 2026 The pTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "../launch.h"
#include "test.h"
#include <stdio.h>
#include <mint/osbind.h>
#include <mint/basepage.h>

#define EGSBF   (-67L)

void test_legacy_tpa(void);

#if defined(__m68k__) && defined(TEST_IS_PRG) && defined(TEST_WITH_MULTITHREADING)
#include <mint/mintbind.h>
#include "../shared_vm/loaded_prg.h"

static void test_staged_go(short create, short mode)
{
    static char tail[128];
    BASEPAGE *child = (BASEPAGE *)Pexec(create, 0, tail, "STAGED=1\0");
    char *env;
    long result;
    int consume = mode == 6 || mode == 106;

    ptest_assert_msg((long)child > 0, "create a staged TPA");
    if ((long)child <= 0)
        return;
    env = child->p_env;
    if (Mshrink(child, 8192) || !loaded_prg_stage(child)) {
        ptest_assert_msg(0, "prepare the staged PRG entry and stack");
        (void)Mfree(env);
        (void)Mfree(child);
        return;
    }

    result = Pexec(mode, 0, child, 0);
    if (mode >= 100 && result > 0) {
        long pid = result;
        result = Pwaitpid(pid, 0, 0);
        ptest_assert_msg((result >> 16) == pid, "wait for the staged child PID");
        result &= 0xffff;
    }
    ptest_assert_msg(result == 0x2b, "staged PRG checked its entry and returned 0x2b");
    if (!consume && result == 0x2b)
        ptest_assert_msg(loaded_prg_shared_witness(child), "shared GO wrote the caller's TPA");
    result = Mfree(env);
    ptest_assert_msg(consume ? result < 0 : result == 0, "staged environment ownership");
    result = Mfree(child);
    ptest_assert_msg(consume ? result < 0 : result == 0, "staged TPA ownership");
}
#endif

void test_legacy_tpa(void)
{
    ptest_begin("legacy_tpa");

#if defined(__m68k__) && defined(TEST_WITH_USER_ASPACE) && defined(TEST_IS_PRG)
    {
        BASEPAGE *bp = _base;
        long sp_now, in_use;

        __asm__ __volatile__("move.l %%sp,%0" : "=r" (sp_now));
        ptest_assert_msg(sp_now > (long)bp && sp_now <= (long)bp->p_hitpa,
                         "the stack is not in the TPA");

        /* the program keeps what it uses: the stack, and the frames of its callers
         * above it, which end at the old top of the TPA (a margin of two pages; if
         * that is no smaller than the TPA, there is nothing to take back) */
        in_use = (sp_now - (long)bp + 8192L) & ~4095L;
        if (in_use < (long)bp->p_hitpa - (long)bp)
        {
            long rc = Mshrink(bp, in_use);

            /* (EGSBF: the TPA is smaller than p_hitpa says already, the startup code
             * having taken back what it did not need) */
            ptest_assert_msg(rc == 0 || rc == EGSBF, "Mshrink() to the size in use failed");
            ptest_assert_msg(Mshrink(bp, in_use) == rc, "Mshrink() to the same size again failed");
        }

        /* what is not the program's own TPA, or cannot grow, is refused */
        ptest_assert_msg(Mshrink(bp, 0x10000000L) == EGSBF, "Mshrink() growing the TPA was not refused");
        ptest_assert_msg(Mshrink((void *)bp->p_env, 16L) < 0, "Mshrink() of the environment was not refused");

#ifdef TEST_WITH_MULTITHREADING
        test_staged_go(5, 4);
        test_staged_go(7, 6);
        test_staged_go(7, 104);
        test_staged_go(5, 106);
#endif

        /* and the stack still works after the shrink */
        {
            volatile char buf[256];
            int i;

            for (i = 0; i < 256; i++)
                buf[i] = (char)i;
            ptest_assert_msg(buf[255] == (char)255, "the stack does not work");
        }
    }
#elif defined(TEST_HAS_PRG_FIXTURES)
    {
        long status = test_launch(0, "C:\\TPATEST.TOS", 0);
        if (status) printf("TPATEST.TOS status %ld\r\n", status);
        ptest_assert_msg(status == 0, "classic PRG stack and TPA checks");
    }
#endif
    ptest_pass();
}

#ifdef TEST_IS_PRG
int main(void)
{
    ptest_log_append();
    test_legacy_tpa();
    return ptest_failures();
}
#endif
