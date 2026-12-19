/*
 * ssystem_info.c - regression test for the Ssystem() information modes
 *
 * SS_INQUIRE says exactly which modes exist, and the kernel identification
 * modes (S_OSNAME, S_OSXNAME, S_OSVERSION, S_OSBUILDDATE, S_OSFEATURES,
 * S_KNAME) answer sensibly.  Where Ssystem() does not exist (the Atari ROMs:
 * GEMDOS stops at 0x57 there) the suite passes without testing anything.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "test.h"
#include <mint/osbind.h>
#include <mint/mintbind.h>
#include <string.h>
#include "../../include/drive_abi.h"
#ifdef TEST_WITH_VOLUMEFS
#include "../../include/volumefs.h"
#endif

#define SS_INQUIRE       (-1)
#define SS_OSNAME        0
#define SS_OSXNAME       1
#define SS_OSVERSION     2
#define SS_OSBUILDDATE   4
#define SS_OSFEATURES    7
#define SS_GETBVAL       12
#define SS_SETWVAL       14
#define SS_SETBVAL       15
#define SS_KNAME         900

#define EINVFN          (-32L)
#define EACCDN          (-36L)
#define ERANGE          (-64L)
#define EIMBA           (-40L)
#define EDRIVE          (-46L)

#define CONTERM_ADDR    0x484L

void test_ssystem_info(void);

void test_ssystem_info(void)
{
    long rc;
    char name[8];
    char big[128];
    struct {
        unsigned long page_size, phys_pages, free_pages, processes;
        unsigned long shared_pages, shared_refs, shared_cross;
    } mi;

    ptest_begin("ssystem_info");

    if (Ssystem(SS_INQUIRE, SS_OSNAME, 0L) == EINVFN)
    {
#if defined(__arm__) || defined(__x86_64__)
        /* these have it (CONF_WITH_SSYSTEM): a dispatch that is gone is a failure */
        ptest_fail("Ssystem() is missing");
#else
        ptest_pass();               /* no Ssystem() on the Atari ROMs */
#endif
        return;
    }

    /* Generic PROCESS metadata does not require an AES registration. */
#ifdef TEST_WITH_KPROC
    ptest_assert_msg(Ssystem(SS_INQUIRE, -7, 0L) == 0,
                     "generic PROCESS metadata service is missing");
#else
    ptest_assert_msg(Ssystem(SS_INQUIRE, -7, 0L) == EINVFN,
                     "PROCESS metadata advertised without PROCESS records");
#endif
    if (Ssystem(SS_INQUIRE, -7, 0L) == 0) {
        long length;
        memset(big, 0x5a, sizeof(big));
        length = Ssystem(-7, (long)big, (long)sizeof(big));
        ptest_assert_msg(length > 0 && length <= 32 && big[length] == 0,
                         "PROCESS basename is bounded and terminated");
        if (length > 0 && length <= 32 && big[length] == 0)
            ptest_assert_msg(!strchr(big, '/') && !strchr(big, '\\') && !strchr(big, ':'),
                             "PROCESS name contains no directory");
        ptest_assert_msg(Ssystem(-7, -1L, 33L) == EIMBA,
                         "wrapping PROCESS metadata destination is refused");
        memset(big, 0x5a, sizeof(big));
        ptest_assert_msg(Ssystem(-7, (long)big, length) == ERANGE && big[0] == 0x5a,
                         "short PROCESS name buffer is untouched");
        ptest_assert_msg(Ssystem(-7, (long)big, 0L) == ERANGE && big[0] == 0x5a,
                         "zero PROCESS name capacity is refused");
    }

    if (Ssystem(SS_INQUIRE, -7, 0L) == 0) {
        struct { unsigned long low, high; long pid; unsigned long selector; } identity, request;
        ptest_assert_msg(Ssystem(SS_INQUIRE, -8, 0L) == 0,
                         "generic PROCESS identity service is missing");
        memset(&identity, 0, sizeof(identity));
        ptest_assert_msg(sizeof(identity) == 16 &&
                         Ssystem(-8, (long)&identity, (long)sizeof(identity)) == 0 &&
                         (identity.low || identity.high) && identity.pid == Pgetpid(),
                         "current PROCESS identity snapshot");
        memset(&request, 0, sizeof(request)); request.pid = identity.pid; request.selector = 2;
        ptest_assert_msg(Ssystem(-8, (long)&request, (long)sizeof(request)) == 0 &&
                         !memcmp(&request, &identity, sizeof(identity)), "PROCESS lookup by PID");
        request = identity; request.pid = 0; request.selector = 1;
        ptest_assert_msg(Ssystem(-8, (long)&request, (long)sizeof(request)) == 0 &&
                         !memcmp(&request, &identity, sizeof(identity)), "PROCESS lookup by number");
        ptest_assert_msg(Ssystem(-8, -1L, (long)sizeof(request)) == EIMBA,
                         "wrapping PROCESS identity request is refused");
        ptest_assert_msg(Ssystem(-8, 0L, (long)sizeof(request)) == EIMBA,
                         "inaccessible PROCESS identity request is refused");
        request=identity; request.low=~0UL; request.high=~0UL; request.pid=0; request.selector=1;
        { unsigned char unchanged[16]; memcpy(unchanged,&request,16);
          ptest_assert_msg(Ssystem(-8,(long)&request,(long)sizeof(request)) == -20 &&
                           !memcmp(unchanged,&request,16), "unknown PROCESS number leaves output unchanged"); }
#if defined(TEST_WITH_USER_ASPACE) && defined(TEST_WITH_MMAP)
        { long readonly=trap_1_wllllll(0x17e,0L,4096L,1L,0x22L,-1L,0L);
          ptest_assert_msg(readonly>0,"prepare an explicitly read-only snapshot mapping");
          if (readonly>0) {
            volatile const unsigned long *words=(volatile const unsigned long *)readonly;
            ptest_assert_msg(Ssystem(-8,readonly,16L)==EIMBA &&
                             !words[0] && !words[1] && !words[2] && !words[3],
                             "read-only PROCESS snapshot copyout fails without modifying input");
            ptest_assert_msg(trap_1_wll(0x17f,readonly,4096L)==0,"release snapshot mapping");
          }
        }
#endif
        request = identity; request.selector = 1;
        ptest_assert_msg(Ssystem(-8, (long)&request, (long)sizeof(request)) == -25 &&
                         request.pid == identity.pid && request.selector == 1,
                         "ambiguous PROCESS query is refused without modifying input");
        ptest_assert_msg(Ssystem(-8, (long)&request, (long)sizeof(request)-1) == -25,
                         "short PROCESS query is refused");
    }

    /* S_INQUIRE: every mode the call implements, and one that does not */
    {
        static const long modes[] = {
            SS_OSNAME, SS_OSXNAME, SS_OSVERSION, SS_OSBUILDDATE, SS_OSFEATURES,
            8, 9, 10, 11, 12, 13, 14, 15,   /* cookies, system variables */
            26,                             /* S_DELCOOKIE */
            SS_KNAME, 910, 911,             /* S_KNAME, S_CNAME, S_CVERSION */
            -2, -3                          /* S_CONSOLE_DIM 0xfffe, S_MEMINFO 0xfffd */
        };
        unsigned int i;

        for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
            ptest_assert_msg(Ssystem(SS_INQUIRE, modes[i], 0L) == 0,
                             "S_INQUIRE does not know a mode that is implemented");
    }
    ptest_assert_msg(Ssystem(SS_INQUIRE, SS_INQUIRE, 0L) == 0, "S_INQUIRE does not know itself");
    ptest_assert_msg(Ssystem(SS_INQUIRE, 0x7001, 0L) == EINVFN, "S_INQUIRE claims a mode that does not exist");
    ptest_assert_msg(Ssystem(0x7001, 0L, 0L) == EINVFN, "a mode that does not exist is not refused");
    ptest_assert_msg(Ssystem(SS_INQUIRE, -10L, 0L) == EINVFN &&
                     Ssystem(-10, 0L, 0L) == EINVFN, "the retired mode -10 remains unsupported");
    ptest_assert_msg(Ssystem(SS_INQUIRE, S_DRIVE_REMOVABLE, 0L) == 0,
                     "drive classification is discoverable");
    ptest_assert_msg(Ssystem(S_DRIVE_REMOVABLE, -1L, 0L) == EDRIVE &&
                     Ssystem(S_DRIVE_REMOVABLE, 26L, 0L) == EDRIVE &&
                     Ssystem(S_DRIVE_REMOVABLE, 65538L, 0L) == EDRIVE,
                     "drive classification rejects out-of-range numbers before narrowing");
#ifdef TEST_WITH_VOLUMEFS
    ptest_assert_msg(Ssystem(S_DRIVE_REMOVABLE, VOLUMEFS_DRIVE, 0L) == 0,
                     "V: is a fixed volume");
#endif

    /* Toggle the modifier state flag and restore the global byte. */
    rc = Ssystem(SS_GETBVAL, CONTERM_ADDR, 0L);
    ptest_assert_msg(rc >= 0 && rc <= 255, "read the conterm byte");
    if (rc >= 0 && rc <= 255) {
        long changed = rc ^ 8L;
        ptest_assert_msg(Ssystem(SS_SETBVAL, CONTERM_ADDR, changed) == 0,
                         "user process can change conterm");
        ptest_assert_msg(Ssystem(SS_GETBVAL, CONTERM_ADDR, 0L) == changed,
                         "read the updated conterm byte");
        ptest_assert_msg(Ssystem(SS_SETBVAL, CONTERM_ADDR, rc) == 0,
                         "restore the original conterm byte");
    }
#ifdef TEST_WITH_USER_ASPACE
    ptest_assert_msg(Ssystem(SS_SETBVAL, 0x44aL, Ssystem(SS_GETBVAL, 0x44aL, 0L)) == EACCDN,
                     "other system byte writes remain privileged");
    ptest_assert_msg(Ssystem(SS_SETWVAL, CONTERM_ADDR, 0L) == EACCDN,
                     "conterm permits a byte write only");
#endif

    /* identification */
    ptest_assert_msg(Ssystem(SS_OSNAME, 0L, 0L) == 0x70544f53L, "S_OSNAME is not 'pTOS'");
    ptest_assert_msg(Ssystem(SS_OSXNAME, 0L, 0L) == 0x456d7554L, "S_OSXNAME is not 'EmuT'");
    /* major.minor.patch and a release letter, MSB first: the letter at least */
    rc = Ssystem(SS_OSVERSION, 0L, 0L);
    ptest_assert_msg(rc >= 0 && (rc & 0xff) >= 'a' && (rc & 0xff) <= 'z',
                     "S_OSVERSION has no release letter");

    /* the build date as FreeMiNT packs it, all binary: day in bits 31-24,
     * month in bits 23-16, year in bits 15-0 */
    rc = Ssystem(SS_OSBUILDDATE, 0L, 0L);
    ptest_assert_msg((rc & 0xffff) >= 2018 && (rc & 0xffff) <= 2099,
                     "S_OSBUILDDATE: the year is not plausible");
    ptest_assert_msg(((rc >> 16) & 0xff) >= 1 && ((rc >> 16) & 0xff) <= 12,
                     "S_OSBUILDDATE: the month is not plausible");
    ptest_assert_msg(((rc >> 24) & 0xff) >= 1 && ((rc >> 24) & 0xff) <= 31,
                     "S_OSBUILDDATE: the day is not plausible");

    /* features: only the three bits FreeMiNT defines */
    rc = Ssystem(SS_OSFEATURES, 0L, 0L);
    ptest_assert_msg(rc >= 0 && (rc & ~7L) == 0, "S_OSFEATURES has undefined bits");

    /* the kernel name; too small a buffer is refused and left alone */
    memset(name, 'x', sizeof(name));
    rc = Ssystem(SS_KNAME, (long)name, (long)sizeof(name));
    ptest_assert_msg(rc == 0, "S_KNAME failed");
    ptest_assert_msg(strcmp(name, "pTOS") == 0, "S_KNAME is not 'pTOS'");
    memset(name, 'x', sizeof(name));
    rc = Ssystem(SS_KNAME, (long)name, 4L);
    ptest_assert_msg(rc == ERANGE, "S_KNAME with a buffer too small is not refused");
    ptest_assert_msg(name[0] == 'x', "S_KNAME wrote into a buffer too small");
    /* a buffer of exactly the five bytes is enough */
    rc = Ssystem(SS_KNAME, (long)name, 5L);
    ptest_assert_msg(rc == 0 && strcmp(name, "pTOS") == 0, "S_KNAME with a buffer of five bytes failed");

    /* the compiler's name and version: a string, refused when the buffer is
     * too small for it */
    memset(big, 'x', sizeof(big));
    rc = Ssystem(910, (long)big, (long)sizeof(big));
    ptest_assert_msg(rc == 0 && strlen(big) >= 3 && strlen(big) < 16, "S_CNAME failed");
    memset(big, 'x', sizeof(big));
    rc = Ssystem(911, (long)big, (long)sizeof(big));
    /* (gcc's starts with a digit, clang's with its name: only a string is asked for) */
    ptest_assert_msg(rc == 0 && strlen(big) >= 1 && strlen(big) < sizeof(big) - 1,
                     "S_CVERSION is not a string");
    memset(name, 'x', sizeof(name));
    ptest_assert_msg(Ssystem(911, (long)name, 2L) == ERANGE && name[0] == 'x',
                     "S_CVERSION into a buffer too small was not refused");

    /* the memory in one call: the struct as far as it was asked for, its size
     * for -1, the fields that agree with Sysconf() */
    ptest_assert_msg(Ssystem(-3, 0L, -1L) == (long)sizeof(mi), "S_MEMINFO size query");
    memset(&mi, 0, sizeof(mi));
    rc = Ssystem(-3, (long)&mi, (long)sizeof(mi));
    ptest_assert_msg(rc == (long)sizeof(mi), "S_MEMINFO failed");
    ptest_assert_msg(mi.page_size == 4096UL, "S_MEMINFO: the page size is not 4096");
    ptest_assert_msg(mi.phys_pages == (unsigned long)Sysconf(10), "S_MEMINFO: the pages differ from Sysconf()");
    /* the free pages are what Sysconf(7) says (all ones where it cannot say), give
     * or take the few pages this process touches between the two calls */
    {
        long avail = Sysconf(7);

        if (avail == EINVFN)
            ptest_assert_msg(mi.free_pages == 0xffffffffUL, "S_MEMINFO: free pages unknown, not all ones");
        else
            ptest_assert_msg(mi.free_pages <= mi.phys_pages
                             && (long)mi.free_pages - avail <= 64 && avail - (long)mi.free_pages <= 64,
                             "S_MEMINFO: the free pages differ from Sysconf()");
    }
    ptest_assert_msg(mi.processes >= 1, "S_MEMINFO: no process (all ones: not counted)");
    memset(&mi, 0xff, sizeof(mi));
    ptest_assert_msg(Ssystem(-3, (long)&mi, 4L) == 4 && mi.phys_pages == 0xffffffffUL,
                     "S_MEMINFO copied more than it was asked for");
    ptest_assert_msg(Ssystem(-3, 0L, 16L) < 0, "S_MEMINFO into NULL was not refused");

    /* where the pointers of a process are checked (private address spaces,
     * S_OSFEATURES bit 0) a buffer that is not the caller's is refused.  The
     * x86-64 port has them, and ARM and m68k where CONF_WITH_USER_ASPACE
     * is on, so the bit has to be there (and the test below must not be
     * skipped); the other configurations do not */
#if defined(__x86_64__) || defined(TEST_WITH_USER_ASPACE)
    ptest_assert_msg(Ssystem(SS_OSFEATURES, 0L, 0L) & 1,
                     "S_OSFEATURES: memory protection is not reported on x86-64");
#else
    ptest_assert_msg(!(Ssystem(SS_OSFEATURES, 0L, 0L) & 1),
                     "S_OSFEATURES: memory protection is reported without address spaces");
#endif
    if (Ssystem(SS_OSFEATURES, 0L, 0L) & 1)
    {
        rc = Ssystem(SS_KNAME, 0x100L, 16L);
        ptest_assert_msg(rc == EIMBA, "S_KNAME into an unmapped address is not refused");
    }

    ptest_pass();
}
