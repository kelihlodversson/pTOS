/*
 * process_calls.c - regression test for the MiNT process calls
 *
 * Process ids, the user, group and audit ids, the priority, Prusage() and
 * Dgetcwd(), where processes have a kernel record: the Makefile defines
 * TEST_WITH_KPROC for CONF_WITH_KPROC (the x86-64 port, and the kproc
 * configurations of ARM and m68k) and TEST_WITH_USER_ASPACE for
 * CONF_WITH_USER_ASPACE (pointers are checked, Prusage() counts memory).
 * Everywhere else the calls are not there (EINVFN) and the suite passes
 * without testing anything.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "test.h"
#include <mint/osbind.h>
#include <mint/mintbind.h>
#include <string.h>
#include <unistd.h>

#define EINVFN  (-32L)
#define EINVAL  (-25L)
#define ESRCH   (-20L)
#define EIMBA   (-40L)
#define ERANGE  (-64L)
#define EACCDN  (-36L)

void test_process_calls(void);

#if defined(TEST_WITH_FAT_XFS)
static void test_vfat_cwd(void)
{
    static const char canonical[] = "\\Studio Café\\Travel 猫 Photos";
    static const char aliases[] = "\\STUDIO~2\\TRAVEL~3";
    char cwd[200], long_component[145], short_path[128];
    unsigned i;

    ptest_assert_msg(!Dsetpath("C:/") && !Dcreate("STUDIO~1") && !Dcreate("Studio Café") &&
                     !Dsetpath("STUDIO~2") && !Dcreate("TRAVEL~1") && !Dcreate("TRAVEL~2") &&
                     !Dcreate("Travel 猫 Photos") && !Dsetpath("TRAVEL~3"),
                     "select nested UTF-8 FAT directories via their persisted collision aliases");
    ptest_assert_msg(!Dgetcwd(cwd, 3, sizeof(canonical)) && !strcmp(cwd, canonical) &&
                     !Dgetpath(short_path, 3) && !strcmp(short_path, aliases),
                     "size the long CWD in bytes and return the actual short CWD");
    cwd[0] = '!';
    ptest_assert_msg(Dgetcwd(cwd, 3, sizeof(canonical)-1) == ERANGE && cwd[0] == '!' &&
                     !Dsetpath(canonical) && !Dgetpath(short_path, 3) && !strcmp(short_path, aliases),
                     "short copyout preserves output and both spellings reopen the same directory");
    for (i = 0; i < sizeof(long_component)-1; i++)
        long_component[i] = 'a';
    long_component[i] = 0;
    ptest_assert_msg(!Dcreate(long_component) && !Dsetpath(long_component) &&
                     !Dgetcwd(cwd, 3, sizeof(cwd)) && !strncmp(cwd, canonical, sizeof(canonical)-1) &&
                     cwd[sizeof(canonical)-1] == '\\' && !strcmp(cwd + sizeof(canonical), long_component),
                     "a long CWD exceeds the legacy GEMDOS path buffer");
    ptest_assert_msg(!Dsetpath("..") && !Ddelete(long_component) && !Dsetpath("..") &&
                     !Ddelete("Travel 猫 Photos") && !Ddelete("TRAVEL~2") && !Ddelete("TRAVEL~1") &&
                     !Dsetpath("..") && !Ddelete("Studio Café") && !Ddelete("STUDIO~1") &&
                     !Dgetcwd(cwd, 3, 1) && !cwd[0], "release the VFAT fixture and return an empty root");
}
#endif

static void test_paths(void)
{
    char start[130] = "C:\\", path[128], cwd[130];
    short drive = Dgetdrv();
    long file;

    if (Dgetpath(start + 2, 3) || Dcreate("C:/VFSPATH")) {
        ptest_fail("create the FAT path fixture");
        return;
    }
    if (!start[2])
        start[2] = '\\';
    ptest_assert_msg(Dcreate("C:/VFSPATH\\SUB") == 0, "create a mixed-separator directory");
    Dsetdrv(0);
    ptest_assert_msg(Dsetpath("C:/VFSPATH\\SUB/.") == 0 && Dgetdrv() == 0,
                     "Dsetpath updates C: without selecting it");
    ptest_assert_msg(Dgetpath(path, 3) == 0 && !strcmp(path, "\\VFSPATH\\SUB") &&
                     Dgetcwd(path, 3, sizeof(path)) == 0 && !strcmp(path, "\\VFSPATH\\SUB"),
                     "both CWD calls report the named alias");
    ptest_assert_msg(chdir("C:../SUB") == 0 && Dgetdrv() == 2,
                     "libcmini chdir still explicitly selects C:");
    ptest_assert_msg(getcwd(cwd, sizeof(cwd)) == cwd && !strcmp(cwd, "C:\\VFSPATH\\SUB"),
                     "libcmini getcwd prefixes the current alias");
    ptest_assert_msg(chdir("/VFSPATH") == 0 && Dgetdrv() == 2,
                     "an absolute slash is rooted at the active alias");
    file = Fcreate("C:SUB\\../TEST.DAT", 0);
    ptest_assert_msg(file >= 0 && Fclose((short)file) == 0,
                     "create relative to the named alias");
    ptest_assert_msg(Frename(0, "C:/VFSPATH\\TEST.DAT", ".\\SUB/TEST.DAT") == 0,
                     "rename through mixed, absolute and relative paths");
    file = Fopen("\\VFSPATH/SUB\\TEST.DAT", 0);
    ptest_assert_msg(file >= 0 && Fclose((short)file) == 0, "open from the active alias root");
    ptest_assert_msg(Dsetpath("SUB/../../..") == 0 &&
                     Dgetcwd(path, 3, sizeof(path)) == 0 && !*path,
                     "dot-dot stays at the alias root");
    ptest_assert_msg(Fdelete("/VFSPATH\\SUB/TEST.DAT") == 0 &&
                     Ddelete("C:/VFSPATH\\SUB/") == 0 &&
                     Ddelete("C:\\VFSPATH") == 0, "remove the mixed-path fixtures");
#ifndef TEST_WITH_FAT_XFS
    {
        static const char legacy[] = "\\CAF\x90";
        static const char utf8[] = "\\CAFÉ";
        Dsetdrv(2);
        ptest_assert_msg(!Dcreate(legacy) && !Dsetpath(legacy) &&
                         !Dgetpath(path, 3) && !strcmp(path, legacy),
                         "Dgetpath preserves Atari bytes in a short directory name");
        cwd[0] = '!';
        ptest_assert_msg(Dgetcwd(cwd, 3, sizeof(utf8)-1) == ERANGE && cwd[0] == '!' &&
                         !Dgetcwd(cwd, 3, sizeof(utf8)) && !strcmp(cwd, utf8),
                         "Dgetcwd sizes and returns a direct-FAT short name in UTF-8");
        ptest_assert_msg(!Dsetpath("C:/") && !Ddelete(legacy), "remove the short-name fixture");
    }
#endif
    ptest_assert_msg(Dsetpath(start) == 0, "restore C:'s working directory");
    Dsetdrv(drive);
}

static void test_credentials(void)
{
    unsigned short groups[8] = { 41, 52, 0x8001, 0xffff, 63, 74, 85, 96 };
    unsigned short result[9] = { 0 };

    ptest_assert_msg(Pgetuid() == 0 && Pgeteuid() == 0 && Pgetgid() == 0 && Pgetegid() == 0,
                     "boot credentials are root");
    ptest_assert_msg(Pgetgroups(0, 0) == 0 && Pgetgroups(1, 0) == 0,
                     "an empty supplementary group list needs no destination");
    if (Sysconf(0) != EINVFN)
        ptest_assert_msg(Sysconf(3) == 8, "Sysconf advertises eight supplementary groups");
    ptest_assert_msg(Psetgroups(8, groups) == 8 && Pgetgroups(0, 0) == 8 &&
                     Pgetgroups(9, result) == 8 && !memcmp(groups, result, sizeof(groups)) && !result[8],
                     "round trip eight group IDs including the high bit and write only the actual count");
    ptest_assert_msg(Pgetgroups(-1, result) == ERANGE && Pgetgroups(7, result) == ERANGE &&
                     Psetgroups(-1, groups) == ERANGE && Psetgroups(9, groups) == ERANGE &&
                     !memcmp(groups, result, sizeof(groups)), "FreeMiNT EBADARG for invalid group counts");
    ptest_assert_msg(Pgetgroups(8, (void *)0x100) == EIMBA && Psetgroups(8, (void *)0x100) == EIMBA &&
                     Pgetgroups(8, result) == 8 && !memcmp(groups, result, sizeof(groups)),
                     "bad group buffers fail without changing credentials");

    ptest_assert_msg(Psetregid(70, 71) == 0 && Pgetgid() == 70 && Pgetegid() == 71 &&
                     Psetreuid(0, 0x8123) == 0 && Pgetuid() == 0 && Pgeteuid() == 0x8123,
                     "paired setters install real and zero-extended effective IDs");
    ptest_assert_msg(Psetuid(123) == EACCDN && Psetgid(71) == EACCDN &&
                     Pseteuid(123) == EACCDN && Psetgroups(0, 0) == EACCDN,
                     "only effective UID 0 authorizes arbitrary IDs or supplementary groups");
    ptest_assert_msg(Psetregid(71, 72) == EACCDN && Pgetgid() == 70 && Pgetegid() == 71 &&
                     Psetreuid(0x8123, 123) == EACCDN && Pgetuid() == 0 && Pgeteuid() == 0x8123,
                     "a denied second ID leaves both IDs intact");
    ptest_assert_msg(Psetreuid(-1, -1) == 0 && Psetregid(-1, -1) == 0 && Pgeteuid() == 0x8123 &&
                     Psetegid(70) == 70 && Psetegid(71) == 71 && Pgetgid() == 70,
                     "an effective ID can return to the real ID and then the saved ID");
    ptest_assert_msg(Pseteuid(0) == 0 && Psetuid(0) == 0 && Psetgid(0) == 0 &&
                     Psetgroups(0, 0) == 0 && Pgetgroups(0, 0) == 0,
                     "restore and clear the credentials used by later tests");
}

void test_process_calls(void)
{
    long pid, ppid;
    long usage[8];
    char cwd[128], path[128];
    int i;

    ptest_begin("process_calls");

    pid = Pgetpid();
    if (pid == EINVFN)
    {
#ifdef TEST_WITH_KPROC
        ptest_fail("the process calls are missing");
#else
        ptest_pass();               /* no process records here */
#endif
        return;
    }

    /* the process ids */
    ptest_assert_msg(pid >= 1 && pid <= 32767, "Pgetpid() is not a process id");
    ppid = Pgetppid();
    ptest_assert_msg(ppid >= 0 && ppid <= 32767 && ppid != pid, "Pgetppid() is not another process");
    ptest_assert_msg(Pgetpid() == pid, "Pgetpid() changed");

    test_credentials();
    ptest_assert_msg(Pgetauid() == 0, "the audit id is not 0");
    ptest_assert_msg(Psetauid(0) == 0, "Psetauid(0) failed");
    ptest_assert_msg(Psetauid(5) == EINVAL, "Psetauid(5) was not refused");

    /* the priority: kept, and read back as FreeMiNT gives it, 20 minus it */
    ptest_assert_msg(Pgetpriority(0, 0) == 20, "the priority does not start at 0");
    ptest_assert_msg(Pgetpriority(0, pid) == 20, "Pgetpriority by the own pid differs");
    ptest_assert_msg(Psetpriority(0, 0, 5) == 0, "Psetpriority(5) failed");
    ptest_assert_msg(Pgetpriority(0, 0) == 15, "the priority was not kept");
    ptest_assert_msg(Psetpriority(0, 0, 100) == 0 && Pgetpriority(0, 0) == 0, "the priority is not clamped to 20");
    ptest_assert_msg(Psetpriority(0, 0, -100) == 0 && Pgetpriority(0, 0) == 40, "the priority is not clamped to -20");
    ptest_assert_msg(Psetpriority(0, 0, 0) == 0 && Pgetpriority(0, 0) == 20, "the priority cannot be put back");
    ptest_assert_msg(Pgetpriority(1, 0) == 20 && Pgetpriority(2, 0) == 20, "group and user priority");
    ptest_assert_msg(Pgetpriority(0, (int)pid + 1) == ESRCH, "another process has a priority");
    ptest_assert_msg(Pgetpriority(2, 1) == ESRCH, "another user has a priority");
    ptest_assert_msg(Pgetpriority(0, -1) == EINVAL, "a negative process id was not refused");
    ptest_assert_msg(Pgetpriority(7, 0) == EINVAL, "a priority class that does not exist was not refused");

    /* Prusage(): times in ms, the memory the process has, the rest 0 */
    for (i = 0; i < 8; i++)
        usage[i] = -1;
    ptest_assert_msg(Prusage(usage) == 0, "Prusage() failed");
    ptest_assert_msg(usage[1] >= 0, "Prusage(): the user time");
#ifdef TEST_WITH_USER_ASPACE
    /* the pages of its address space; a process without one has none to count */
    ptest_assert_msg(usage[4] > 0, "Prusage(): the memory");
#endif
    ptest_assert_msg(usage[0] == 0 && usage[5] == 0 && usage[6] == 0 && usage[7] == 0,
                     "Prusage(): what is not kept is not 0");
#ifdef TEST_WITH_USER_ASPACE
    /* (pointers are checked where processes have address spaces) */
    ptest_assert_msg(Prusage((long *)0x100) == EIMBA, "Prusage() into an unmapped address was not refused");
#endif

    /* Dgetcwd(): what Dgetpath() says, with a size */
    memset(cwd, 'x', sizeof(cwd));
    memset(path, 'y', sizeof(path));
    ptest_assert_msg(Dgetpath(path, 0) == 0, "Dgetpath() failed");
    ptest_assert_msg(Dgetcwd(cwd, 0, (int)sizeof(cwd)) == 0, "Dgetcwd() failed");
    ptest_assert_msg(strcmp(cwd, path) == 0, "Dgetcwd() differs from Dgetpath()");
    ptest_assert_msg(Dgetcwd(cwd, 0, 0) == ERANGE, "Dgetcwd() with no room was not refused");
    ptest_assert_msg(Dgetcwd(cwd, 0, (int)strlen(path)) == ERANGE, "Dgetcwd() one byte short was not refused");
    ptest_assert_msg(Dgetcwd(cwd, 0, (int)strlen(path) + 1) == 0, "Dgetcwd() with exactly the room failed");
#ifdef TEST_WITH_USER_ASPACE
    ptest_assert_msg(Dgetcwd((char *)0x100, 0, 64) == EIMBA, "Dgetcwd() into an unmapped address was not refused");
#endif

    test_paths();
#if defined(TEST_WITH_FAT_XFS)
    {
        short previous = Dgetdrv();
        char start[130] = "C:";
        if (Dgetpath(start + 2, 3) == 0) {
            if (!start[2]) start[2] = '\\';
            Dsetdrv(2);
            test_vfat_cwd();
            ptest_assert_msg(!Dsetpath(start), "restore the launch directory");
            Dsetdrv(previous);
        }
    }
#endif
    /* Unsupported locking and nice requests still report EINVFN. */
    ptest_assert_msg(Dlock(1, 2) == EINVFN, "Dlock() was not refused");
    ptest_assert_msg(Pnice(1) == EINVFN, "Pnice() was not refused");
    {
        long mask = Pumask(027);
        ptest_assert_msg(mask >= 0 && Pumask(mask) == 027, "Pumask returns the previous creation mask");
    }

#ifdef TEST_WITH_USER_ASPACE
    /* Mvalidate() takes the own pid now (it is there with address spaces) */
    ptest_assert_msg(Mvalidate((int)pid, cwd, 16L, 0) == 0, "Mvalidate() with the own pid failed");
#endif

    ptest_pass();
}
