/*
 * gemdos_pointers.c - regression test for the validation of GEMDOS pointers
 * (CONF_WITH_USER_COPY, #437, #439)
 *
 * A call with a null pointer, or a negative length, is refused before it
 * runs (EIMBA, ERANGE).  The calls are chosen so that every shape of the
 * argument frame is met: a pointer after a word (Fread, Frename), a pointer
 * first (Dgetpath, Fdatime, Fopen) and the four-argument Pexec().  On m68k
 * the frame is packed in words, and a wrong width would read the pointer or
 * the length from the wrong place and let the call through (or refuse a good
 * one).  A build without the check passes without testing anything.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "test.h"
#include <mint/osbind.h>
#include <mint/mintbind.h>
#include "../../include/native_fd_abi.h"

#define EIMBA   (-40L)
#define ERANGE  (-64L)

#define EIHNDL  (-37L)

#if defined(TEST_WITH_USER_ASPACE) && defined(TEST_WITH_MULTITHREADING) && defined(TEST_WITH_XFS)
static void native_fd_calls(void)
{
    static const char path[] = "FDABI.TMP";
    char out = 0;
    long fd = Fcreate(path, 0);

    ptest_assert_msg(fd >= 0, "could not create the descriptor ABI fixture");
    if (fd < 0)
        return;
    ptest_assert_msg(Fwrite((short)fd, 1, "Q") == 1, "could not fill the descriptor ABI fixture");
    ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, fd) == 0, "native close of legacy create failed");

    fd = trap_1_wlw(GEMDOS_FOPEN32, (long)path, 0);
    ptest_assert_msg(fd >= 0, "native open failed");
    if (fd >= 0) {
        ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, fd + 0x10000L) == EIHNDL,
                         "native close truncated a 32-bit descriptor");
        ptest_assert_msg(trap_1_wlll(GEMDOS_FREAD32, fd - 0x10000L, 1, (long)&out) == EIHNDL,
                         "native read truncated a negative 32-bit descriptor");
        ptest_assert_msg(trap_1_wlll(GEMDOS_FREAD32, fd + 0x10000L, 1, (long)&out) == EIHNDL,
                         "native read truncated a positive 32-bit descriptor");
        ptest_assert_msg(Fread((short)fd, 1, &out) == 1 && out == 'Q',
                         "legacy read of native open failed");
        ptest_assert_msg(Fclose((short)fd) == 0, "legacy close of native open failed");
    }

    fd = Fopen(path, 0);
    ptest_assert_msg(fd >= 0, "legacy open failed");
    if (fd >= 0) {
        out = 0;
        ptest_assert_msg(trap_1_wlll(GEMDOS_FREAD32, fd, 1, (long)&out) == 1 && out == 'Q',
                         "native read of legacy open failed");
        ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, fd) == 0, "native close of legacy open failed");
    }
    ptest_assert_msg(Fdelete(path) == 0, "could not remove the descriptor ABI fixture");

    fd = trap_1_wlw(GEMDOS_FOPEN32, (long)"CON:", 0);
    ptest_assert_msg(fd >= 6, "native device open did not allocate a numbered descriptor");
    if (fd >= 6)
        ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, fd) == 0, "native device close failed");
    ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, -1) == 0, "native close rejected BIOS handle -1");
    ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, -4) == EIHNDL, "native close accepted an invalid BIOS handle");

#ifdef TEST_WITH_USER_COPY
    ptest_assert_msg(trap_1_wlw(GEMDOS_FOPEN32, 0, 0) == EIMBA, "native open accepted a null path");
    ptest_assert_msg(trap_1_wlll(GEMDOS_FREAD32, 0, 1, 0) == EIMBA, "native read accepted a null buffer");
    ptest_assert_msg(trap_1_wlll(GEMDOS_FREAD32, 0, -1, (long)&out) == ERANGE,
                     "native read accepted a negative count");
#endif
}
#endif

void test_gemdos_pointers(void);

void test_gemdos_pointers(void)
{
#ifdef TEST_WITH_USER_COPY
    char path[128];
    char buf[16];
#endif

    ptest_begin("gemdos_pointers");

#ifdef TEST_WITH_USER_COPY
    /* the pointer is the first argument */
    ptest_assert_msg(Fopen((const char *)0, 0) == EIMBA, "Fopen(NULL) was not refused");
    ptest_assert_msg(Dgetpath((char *)0, 0) == EIMBA, "Dgetpath(NULL) was not refused");
    ptest_assert_msg(Fdatime((_DOSTIME *)0, 0, 0) == EIMBA, "Fdatime(NULL) was not refused");

    /* ... after a word and a long: Fread(handle, count, buf), Fwrite() */
    ptest_assert_msg(Fread(0, 4L, (void *)0) == EIMBA, "Fread(buf NULL) was not refused");
    ptest_assert_msg(Fwrite(1, 4L, (void *)0) == EIMBA, "Fwrite(buf NULL) was not refused");
    ptest_assert_msg(Fread(0, -1L, buf) == ERANGE, "Fread(count -1) was not refused");
    ptest_assert_msg(Fwrite(1, -2L, buf) == ERANGE, "Fwrite(count -2) was not refused");

    /* two names, after a word: either one can be the null */
    ptest_assert_msg(Frename(0, (const char *)0, "X") == EIMBA, "Frename(old NULL) was not refused");
    ptest_assert_msg(Frename(0, "X", (const char *)0) == EIMBA, "Frename(new NULL) was not refused");

#endif

#ifdef TEST_NATIVE_ELF_ENTRY
    {
        const char *args[] = { 0 };
        const short modes[] = { 0, 3, 5, 100, 200 };
        unsigned i;
        for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
            ptest_assert_msg(trap_1_wwlll(0x4b, modes[i], 1, 1, 1) == -32L,
                             "raw Pexec must return EINVFN before inspecting pointers");
        ptest_assert_msg(trap_1_wwlll(0x193, 0, 0, (long)args, (long)args) == EIMBA,
                         "Pexecve(path NULL) was not refused");
#if defined(__arm__) && !defined(TEST_WITH_USER_ASPACE)
        ptest_assert_msg(trap_1_wwlll(0x193, 0, 1, (long)args, (long)args) == EIMBA,
                         "Pexecve(unmapped path) was not refused");
        ptest_assert_msg(trap_1_wwlll(0x193, 100, 1, 1, 1) == -32L &&
                         trap_1_wwlll(0x193, 200, 1, 1, 1) == -32L,
                         "unavailable Pexecve modes must fail before pointer capture");
#endif
    }
#elif defined(TEST_WITH_USER_COPY)
    /* Pexec(mode, path, tail, env): the path of mode 0, the tail of mode 5 */
    ptest_assert_msg(Pexec(0, (void *)0, "", (void *)0) == EIMBA, "Pexec(path NULL) was not refused");
#ifdef TEST_WITH_STAGED_PEXEC
    ptest_assert_msg(Pexec(5, (void *)0, (void *)0, (void *)0) == EIMBA, "Pexec(tail NULL) was not refused");
#else
    /* #1018: MMU ARM and x32 have no staged modes: refused before a pointer is read */
    ptest_assert_msg(Pexec(5, (void *)0, (void *)0, (void *)0) == -32L, "Pexec(5) was not refused with EINVFN");
#endif

#endif

#ifdef TEST_WITH_USER_COPY
    /* and a good pointer still works */
    ptest_assert_msg(Dgetpath(path, 0) == 0, "Dgetpath() with a buffer failed");
    ptest_assert_msg(Fread(0, 0L, buf) == 0, "Fread() of no bytes failed");
#endif

#if defined(TEST_WITH_USER_ASPACE) && defined(TEST_WITH_MULTITHREADING) && defined(TEST_WITH_XFS)
    native_fd_calls();
#endif
    ptest_pass();
}
