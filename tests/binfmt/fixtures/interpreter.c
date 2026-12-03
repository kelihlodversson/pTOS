/* Ordinary native interpreter fixture: no emulator or binfmt-private ABI. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <mint/osbind.h>
#include <mint/basepage.h>
#ifdef __m68k__
#include <mint/mintbind.h>
#include "../../../include/mman.h"
#endif

long _stksize = 16384;

static int failure(int line)
{
    fprintf(stderr, "binfmt interpreter: FAIL at %d\n", line);
    return 1;
}
#define CHECK(c) do { if (!(c)) return failure(__LINE__); } while (0)

#ifdef __m68k__
static int check_low_file_mapping(const char *path)
{
    const long address = 0x7000L, length = 4096L;
    volatile unsigned char *page = (volatile unsigned char *)address;
    unsigned char header[2];
    long fd = Fopen(path, 0);

    CHECK(fd >= 0);
    CHECK(trap_1_wllllll(GEMDOS_MMAP, address, length, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_FIXED_NOREPLACE, fd, 0L) == address);
    CHECK(Fclose((short)fd) == 0);
    CHECK(page[0] == 0x60 && page[1] == 0x1a);
    page[0] = 0;
    CHECK(page[0] == 0);
    fd = Fopen(path, 0);
    CHECK(fd >= 0 && Fread((short)fd, sizeof(header), header) == sizeof(header));
    CHECK(Fclose((short)fd) == 0 && header[0] == 0x60 && header[1] == 0x1a);
    CHECK(trap_1_wll(GEMDOS_MUNMAP, address, length) == 0);
    puts("binfmt m68k low private file mapping: PASS");
    return 0;
}
#endif

#ifdef NATIVE_VECTOR_FIXTURE
#define TAIL_EQ(n) (_base->p_cmdlin[0] == 0)
#else
#define TAIL_EQ(n) ((unsigned char)_base->p_cmdlin[0] == (n))
#endif

int main(int argc, char **argv)
{
    const char *kind = getenv("CASE"), *boot = getenv("BOOT"), *fd = getenv("FD");
    char native[64], cwd[128], *relative;
    int start, i;
    CHECK(kind && boot && fd && getenv("DEMO") && !strcmp(getenv("DEMO"), "present"));
    sprintf(native, "%c:\\BIN\\INTERP.TOS", *boot);
#ifdef PROCESS_DIRECTORY_TEST
    if (!strcmp(kind, "PROCESSDIR")) {
        char script[64], header[4];
        long handle;
        sprintf(script, "%c:\\SUB\\DEMO.FMT", *boot);
        CHECK(Dgetdrv() == *boot - 'A' && Dgetpath(cwd, 0) == 0);
        relative = cwd;
        while (*relative == '\\') relative++;
        CHECK(!strcmp(relative, "BIN"));
        CHECK(argc == 2 && !strcmp(argv[0], native) && !strcmp(argv[1], script));
        handle = Fopen(argv[1], 0);
        CHECK(handle >= 0 && Fread((short)handle, sizeof(header), header) == sizeof(header));
        CHECK(!memcmp(header, "xxMF", sizeof(header)) && !Fclose((short)handle));
        return 37;
    }
#endif
    CHECK(Dgetdrv() == 0 && Dgetpath(cwd, *boot - 'A' + 1) == 0);
    relative = cwd;
    while (*relative == '\\') relative++;
    CHECK(!strcmp(relative, "SUB"));
    if (!strcmp(kind, "NATIVE")) {
        CHECK(argc == 4 && !strcmp(argv[0], "original-name"));
        start = 1;
    } else {
        CHECK(!strcmp(argv[0], native));
        if (!strcmp(kind, "SHEBANG")) {
            CHECK(argc == 6 && !strcmp(argv[1], "-s  --literal 'quotes'"));
            start = 3;
        } else if (!strcmp(kind, "CHAIN")) {
            CHECK(argc == 7 && strstr(argv[1], "FOREIGN.TOS") &&
                  !strcmp(argv[2], "-s  --literal 'quotes'") && strstr(argv[3], "CHAIN.TOS"));
            start = 4;
        } else if (!strcmp(kind, "DEPTH4") || !strcmp(kind, "SHORTCHAIN")) {
            CHECK(argc == (!strcmp(kind, "DEPTH4") ? 8 : 6));
            for (i = 1; i <= 4; i++) {
                char name[16];
                sprintf(name, "D%d.TOS", 4 - i);
                CHECK(strstr(argv[i], name));
            }
            if (!strcmp(kind, "SHORTCHAIN")) {
                CHECK(!strcmp(argv[5], "plain") && (unsigned char)_base->p_cmdlin[0] < 127);
                start = 0;
            } else start = 5;
        } else if (!strcmp(kind, "STALE")) {
            CHECK(argc == 4 && !strcmp(argv[2], "fresh") && !strcmp(argv[3], "tail"));
            start = 0;
        } else if (!strcmp(kind, "QUOTED")) {
            CHECK(argc == 4 && !strcmp(argv[2], "it's") && !strcmp(argv[3], "literal\"quote") &&
                  TAIL_EQ(127));
            start = 0;
        } else if (!strcmp(kind, "SHORT")) {
            CHECK(argc == 3 && !strcmp(argv[2], "plain") && (unsigned char)_base->p_cmdlin[0] < 127);
            start = 0;
        } else if (!strcmp(kind, "CLASSIC")) {
            CHECK(argc == 6 && !strcmp(argv[2], "one") && !strcmp(argv[3], "two words") &&
                  !*argv[4] && !strcmp(argv[5], "it's"));
            start = 0;
        } else if (!strcmp(kind, "LONG")) {
            CHECK(argc == 3 && strlen(argv[2]) == 1000 && TAIL_EQ(127));
            for (i = 0; i < 1000; i++) CHECK(argv[2][i] == 'a');
            start = 0;
        } else {
            CHECK((!strcmp(kind, "FORMAT") || !strcmp(kind, "ELF") || !strcmp(kind, "PRG")) && argc == 5);
            start = 2;
        }
        i = !strcmp(kind, "SHEBANG") ? 2 : 1;
        CHECK(argv[i][0] == *boot && argv[i][1] == ':');
    }
    if (start) CHECK(!strcmp(argv[start], "two words") && !*argv[start + 1] && !strcmp(argv[start + 2], "quote'arg"));
#ifdef __m68k__
    if (!strcmp(kind, "PRG")) CHECK(check_low_file_mapping(argv[1]) == 0);
#endif
    CHECK(Fwrite((short)atoi(fd), 5, "child") == 5);
    return 37;
}
