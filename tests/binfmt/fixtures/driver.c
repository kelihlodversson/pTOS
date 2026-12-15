/* Native boot driver, exercising launch arguments and inherited state. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <mint/mintbind.h>
#include <mint/osbind.h>
#include <mint/basepage.h>
#ifdef PROCESS_DIRECTORY_TEST
#include "../../../include/pexecve.h"
#include "../../../include/process_fd_abi.h"
#endif

long _stksize = 16384;
static char large[1001];
static int boot;
static long shared;

static int configured_permissions(void)
{
    struct stat64 attr;
    char file[] = "A:/PTOS.INI", dir[] = "A:/SUB";
    const char ramfile[] = "V:/ram/CONFIG", ramdir[] = "V:/ram/CFGDIR";
    long fd;

    file[0] += boot;
    dir[0] += boot;
    if (stat64(file, &attr) || attr.st_uid != 1201 || attr.st_gid != 1202 || (attr.st_mode & 0777) != 0750 ||
        stat64(dir, &attr) || (attr.st_mode & 07777) != 01771)
        return 1;
    if (Pseteuid(1203) != 1203 || Fopen(file, 0) != -36L || Pseteuid(0) ||
        Psetegid(1202) != 1202 || Pseteuid(1203) != 1203)
        return 2;
    fd = Fopen(file, 0);
    if (fd < 0 || Fclose(fd) || Fopen(file, 1) != -36L || Pseteuid(0) || Psetegid(0))
        return 3;
    if (stat64("V:/ram", &attr) || attr.st_uid != 1230 || attr.st_gid != 1231 ||
        (attr.st_mode & 07777) != 01777 || Psetegid(1233) != 1233 || Pseteuid(1232) != 1232 || Pumask(026))
        return 4;
    fd = Fcreate(ramfile, 0);
    if (fd < 0 || Fclose(fd) || stat64(ramfile, &attr) || attr.st_uid != 1232 || attr.st_gid != 1233 ||
        (attr.st_mode & 0777) != 0750 || Dcreate(ramdir) || stat64(ramdir, &attr) || (attr.st_mode & 0777) != 0750)
        return 5;
    if (Fdelete(ramfile) || Ddelete(ramdir) || Pumask(0) != 026 || Pseteuid(0) || Psetegid(0))
        return 6;
    return 0;
}
#ifndef NATIVE_VECTOR_FIXTURE
static char environment[32768];

static char *append(char *at, const char *s)
{
    size_t n = strlen(s) + 1;
    memcpy(at, s, n);
    return at + n;
}

static void make_environment(const char *kind, int classic)
{
    char value[80], *at = environment;
    at = append(at, "DEMO=present");
    sprintf(value, "CASE=%s", kind); at = append(at, value);
    sprintf(value, "BOOT=%c", 'A' + boot); at = append(at, value);
    sprintf(value, "FD=%ld", shared); at = append(at, value);
    if (!classic) {
        int plain = !strcmp(kind, "SHORT") || !strcmp(kind, "SHORTCHAIN");
        int quoted = !strcmp(kind, "QUOTED");
        at = append(at, plain || quoted || !strcmp(kind, "LONG") ? "ARGV=" : "ARGV=NULL:2");
        at = append(at, "original-name");
        if (!strcmp(kind, "LONG")) at = append(at, large);
        else if (plain) at = append(at, "plain");
        else if (quoted) {
            at = append(at, "it's"); at = append(at, "literal\"quote");
        }
        else {
            at = append(at, "two words"); at = append(at, " "); at = append(at, "quote'arg");
        }
    }
    *at++ = 0; *at = 0;
}
#else
static char case_env[80], boot_env[8], fd_env[24];
static char *const envp[] = { "DEMO=present", case_env, boot_env, fd_env, NULL };

static void make_vector_environment(const char *kind)
{
    sprintf(case_env, "CASE=%s", kind);
    sprintf(boot_env, "BOOT=%c", 'A' + boot);
    sprintf(fd_env, "FD=%ld", shared);
}
#endif


#ifdef PROCESS_DIRECTORY_TEST
static int process_directory(void)
{
    PEXECVE_LAUNCH request = {0};
    char directory[16];
    char *argv[] = { "DEMO.FMT", NULL };
    long fd, pid, status;
    unsigned int observed;
    sprintf(directory, "%c:\\BIN", 'A' + boot);
    if (Dsetdrv(boot) < 0) return 1;
    make_vector_environment("PROCESSDIR");
    request.path = (uint32_t)(uintptr_t)"DEMO.FMT";
    request.argv = (uint32_t)(uintptr_t)argv;
    request.envp = (uint32_t)(uintptr_t)envp;
    request.directory = (uint32_t)(uintptr_t)directory;
    for (observed = 0; observed < 2; observed++) {
        fd = observed ? trap_1_w(GEMDOS_PFDOPEN) : -1;
        if (observed && fd < 0) return 1;
        request.process_fd = fd;
        pid = trap_1_wwlll(GEMDOS_PEXECVE, PEXECVE_START_ATTRS,
                           (long)&request, sizeof(request), 0);
        if (fd >= 0 && Fclose((short)fd)) return 1;
        status = pid > 0 ? Pwaitpid((short)pid, 0, 0) : pid;
        if (pid <= 0 || (unsigned long)status != ((unsigned long)pid << 16 | 37)) {
            printf("binfmt boot: FAIL PROCESS directory returned %ld, wait %ld\n", pid, status);
            return 1;
        }
    }
    (void)Dsetdrv(0);
    return 0;
}
#endif

static int run(const char *name, const char *kind, int mode, int classic, long expected, int writes)
{
    char path[80];
    long result, before = Fseek(0, (short)shared, 2);
#ifdef NATIVE_VECTOR_FIXTURE
    char *default_args[] = { "original-name", "two words", "", "quote'arg", NULL };
    char *plain_args[] = { "original-name", "plain", NULL };
    char *long_args[] = { "original-name", large, NULL };
    char *quote_args[] = { "original-name", "it's", "literal\"quote", NULL };
    char *classic_args[] = { path, "one", "two words", "", "it's", NULL };
    char *fresh_args[] = { path, "fresh", "tail", NULL };
    char **argv = default_args;

    make_vector_environment(kind);
    sprintf(path, "%c:\\%s", 'A' + boot, name);
    if (classic == 3)
        argv = fresh_args;
    else if (classic)
        argv = classic_args;
    else if (!strcmp(kind, "SHORT") || !strcmp(kind, "SHORTCHAIN"))
        argv = plain_args;
    else if (!strcmp(kind, "LONG"))
        argv = long_args;
    else if (!strcmp(kind, "QUOTED"))
        argv = quote_args;
    result = Pexecve((short)mode, path, argv, envp);
#else
    char tail[128] = {127, 0};
    BASEPAGE *bp;

    make_environment(kind, classic == 1 || classic == 2);
    sprintf(path, "%c:\\%s", 'A' + boot, name);
    if (classic) {
        const char *text = classic == 3 ? "fresh tail" :
            classic == 1 ? "one 'two words' '' 'it''s'" : "one \"two words\" \"\" \"it's\"";
        tail[0] = strlen(text); strcpy(tail + 1, text);
    }
    result = Pexec(mode == 6 ? 3 : 0, path, tail, environment);
    if (mode == 6 && result > 0) {
        bp = (BASEPAGE *)result;
        result = Pexec(6, "", bp, 0);
    }
#endif
    if (result != expected || Fseek(0, (short)shared, 2) != before + (writes ? 5 : 0)) {
        printf("binfmt boot: FAIL %s mode %d returned %ld, expected %ld\n", name, mode, result, expected);
        return 1;
    }
    return 0;
}

#ifdef __m68k__
int test_psetunimpl(const char *self);
int test_psetunimpl_reset(void);
int test_psetunimpl_exec(const char *self);
#endif

int main(int argc, char **argv)
{
    char path[80];
    long handle;
    int i;
#ifdef __m68k__
    if (argc == 2 && !strcmp(argv[1], "check-reset"))
        return test_psetunimpl_reset() ? 1 : 37;
    if (argc == 2 && !strcmp(argv[1], "check-exec"))
        return test_psetunimpl_exec(argv[0]);
#else
    (void)argc;
    (void)argv;
#endif
    puts("binfmt boot: BEGIN");
#ifdef NATIVE_VECTOR_FIXTURE
    if (Ssystem(S_INQUIRE, -10L, 0L) != -32L || Ssystem(-10, 0L, 0L) != -32L) {
        puts("binfmt boot: retired Ssystem mode -10 did not return EINVFN");
        goto failed;
    }
    puts("binfmt retired Ssystem mode -10: PASS");
#endif
    boot = Dgetdrv();
    if (boot < 0 || boot >= 26) goto failed;
    {
        int permission_error = configured_permissions();
        if (permission_error) {
            printf("PTOS.INI filesystem defaults failed at step %d\r\n", permission_error);
            goto failed;
        }
    }
    puts("PTOS.INI filesystem defaults: PASS");
#ifdef __m68k__
    sprintf(path, "%c:\\EMUCON.TOS", 'A' + boot);
    if (test_psetunimpl(path)) goto failed;
    puts("m68k Psetunimpl: PASS");
#endif
    memset(large, 'a', 1000); large[1000] = 0;
    /* Configuration was read before this executable: poison its on-disk
     * copy and use another working directory/drive for every launch. */
    sprintf(path, "%c:\\PTOS.INI", 'A' + boot);
    handle = Fcreate(path, 0);
    if (handle < 0 || Fwrite((short)handle, 7, "invalid") != 7 || Fclose((short)handle)) goto failed;
    sprintf(path, "%c:\\SUB", 'A' + boot);
    if (Dsetpath(path)) goto failed;
    sprintf(path, "%c:\\SUB\\SHARED.TMP", 'A' + boot);
    shared = Fcreate(path, 0);
    if (shared < 0) goto failed;
    (void)Dsetdrv(0);
    if (run("SUB\\DEMO.FMT", "FORMAT", 0, 0, 37, 1) ||
        run("SUB\\SIMPLE.TOS", "SHEBANG", 0, 0, 37, 1) ||
        run("SUB\\CHAIN.TOS", "CHAIN", 0, 0, 37, 1) ||
        run("SUB\\D0.TOS", "DEPTH4", 0, 0, 37, 1) ||
        run("SUB\\FOREIGN.ELF", "ELF", 0, 0, 37, 1) ||
        run("SUB\\DEMO.FMT", "CLASSIC", 0, 1, 37, 1) ||
        run("SUB\\DEMO.FMT", "CLASSIC", 0, 2, 37, 1) ||
        run("SUB\\DEMO.FMT", "STALE", 0, 3, 37, 1) ||
        run("SUB\\DEMO.FMT", "QUOTED", 0, 0, 37, 1) ||
        run("SUB\\DEMO.FMT", "SHORT", 0, 0, 37, 1) ||
        run("SUB\\D0.TOS", "SHORTCHAIN", 0, 0, 37, 1) ||
        run("SUB\\DEMO.FMT", "LONG", 0, 0, 37, 1) ||
        run("BIN\\INTERP.TOS", "NATIVE", 0, 0, 37, 1)) goto failed;
    if (run("SUB\\RAW.TOS", "PRG", 0, 0, 37, 1)) goto failed;
#ifdef __m68k__
    if (trap_1_wwlll(0x4b, 5, 0, 0, 0) != -32) goto failed;
#endif
#ifdef NATIVE_VECTOR_FIXTURE
    if (trap_1_wwlll(0x193, 3, 0, 0, 0) != -32) goto failed;
#endif
    for (i = 0; i < 12; i++) {
        if (run("SUB\\MISSING.TOS", "ERROR", 0, 0, -33, 0) ||
            run("SUB\\BAD.TOS", "ERROR", 0, 0, -66, 0) ||
            run("SUB\\RELATIVE.TOS", "ERROR", 0, 0, -66, 0) ||
            run("SUB\\LONG.TOS", "ERROR", 0, 0, -66, 0) ||
            run("SUB\\LOOPA.TOS", "ERROR", 0, 0, -66, 0) ||
            run("SUB\\L0.TOS", "ERROR", 0, 0, -66, 0) ||
            run("SUB\\UNKNOWN.TOS", "ERROR", 0, 0, -66, 0) ||
            run("SUB\\NATBAD.ELF", "ERROR", 0, 0, -66, 0) ||
            run("SUB\\NOEXIST.TOS", "ERROR", 0, 0, -33, 0) ||
            run("SUB\\SHORT.TOS", "ERROR", 0, 0, -66, 0)) goto failed;
    }
#ifdef PROCESS_DIRECTORY_TEST
    if (process_directory()) goto failed;
    puts("binfmt PROCESS directory: PASS");
#endif
    if (Fclose((short)shared)) goto failed;
    puts("binfmt boot: PASS");
    return 0;
failed:
    puts("binfmt boot: FAIL");
    return 1;
}
