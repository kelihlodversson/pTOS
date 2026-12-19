/* Host tests of the production bounded parser and argument builder (#944). */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "portab.h"
#include <string.h>
#include "gemerror.h"
#include "binfmt.h"
#include "startup.h"
#include "argv_legacy.h"

static BINFMT_REGISTRY registry;
static BINFMT_PARSER parser;
static unsigned int reports;
static char storage[BINFMT_ENV_WORK], tail[128];

static void report(ULONG line, const char *message, void *context)
{
    assert(line && *message && context == &reports);
    reports++;
}

static void parse(const char *config)
{
    ULONG number = 1;
    reports = 0;
    binfmt_parser_init(&parser, &registry, 3, report, &reports);
    while (*config) {
        char line[BINFMT_LINE + 2];
        ULONG n = 0, kept;
        while (config[n] && config[n] != '\n') n++;
        kept = n > BINFMT_LINE + 1 ? BINFMT_LINE + 1 : n;
        memcpy(line, config, kept); line[kept] = 0;
        binfmt_config_line(&parser, line, kept, n > BINFMT_LINE + 1, number++);
        config += n;
        if (*config) config++;
    }
    binfmt_config_end(&parser);
}

static void rules(void)
{
    BINFMT_SELECTION selection;
    const UBYTE data[] = {0, 0, 0x60, 0x1f};
    parse("; comment\r\n[future]\nkey = ignored\n[ BINFMT.Tos68k ]\r\n"
          "Enabled = TRUE\nOFFSET = 0x2\nMagic = 601a\nMask = FFF0\n"
          "Interpreter = /Bin\\Paratos With Spaces.TOS\n");
    assert(!reports && registry.count == 1 && registry.rules[0].valid);
    assert(binfmt_select(&registry, data, sizeof(data), &selection) == 0);
    assert(!strcmp(selection.interpreter, "D:\\Bin\\Paratos With Spaces.TOS"));
    assert(!selection.has_argument);
    assert(binfmt_select(&registry, data, 3, &selection) == 1);
    parse("[binfmt.disabled]\nenabled=false\nmagic=60\ninterpreter=/NO.TOS\n"
          "[binfmt.first]\nmagic=60\ninterpreter=C:/ONE.TOS\n"
          "[binfmt.second]\nmagic=601A\ninterpreter=/TWO.TOS\n");
    assert(!reports && binfmt_select(&registry, data + 2, 2, &selection) == 0);
    assert(!strcmp(selection.interpreter, "C:\\ONE.TOS"));
    parse("[binfmt.first]\nmagic=60\ninterpreter=/ONE\n"
          "[binfmt.FIRST]\nmagic=61\ninterpreter=/TWO\n");
    assert(reports && registry.count == 1 && registry.rules[0].magic[0] == 0x60);
    parse("[binfmt.a]\nmagic=60\nMAGIC=61\ninterpreter=/BAD\n"
          "[binfmt.b]\nmagic=60\ninterpreter=/GOOD\nnew_key=allowed\n");
    assert(reports == 2 && !registry.rules[0].valid && registry.rules[1].valid);
    assert(binfmt_select(&registry, data + 2, 2, &selection) == 0);
    assert(!strcmp(selection.interpreter, "D:\\GOOD"));
    parse("[binfmt.a]\nmagic=60\ninterpreter=/ONE\n"
          "[broken\nmagic=61\ninterpreter=/TWO\n");
    assert(reports && registry.rules[0].valid && registry.rules[0].magic[0] == 0x60);
    parse("outside=bad\n[binfmt.a]\nmagic=60\ninterpreter=relative\n");
    assert(reports && !registry.rules[0].valid);
    parse("[binfmt.a]\nmagic=60\ninterpreter=/ONE\nx=1\nX=2\n");
    assert(reports == 2 && !registry.rules[0].valid);
    parse("[binfmt.a]\nmagic=60\nmask=FFFF\ninterpreter=/ONE\n");
    assert(reports && !registry.rules[0].valid);
    parse("[binfmt.a]\nmagic=60\noffset=4294967296\ninterpreter=/ONE\n");
    assert(reports && !registry.rules[0].valid);
    parse("[binfmt.a]\nmagic=60\noffset=4096\ninterpreter=/ONE\n");
    assert(reports && !registry.rules[0].valid);
    parse("[binfmt.a]\nmagic=6\ninterpreter=/ONE\n");
    assert(reports && !registry.rules[0].valid);
    parse("[binfmt.a]\nmagic=GG\ninterpreter=/ONE\n");
    assert(reports && !registry.rules[0].valid);
    parse("[binfmt.bad.name]\nmagic=60\ninterpreter=/ONE\n");
    assert(reports && !registry.count);
}

static void shebangs(void)
{
    BINFMT_SELECTION s;
    char limit[BINFMT_SHEBANG + 4];
    const char lf[] = "#! /BIN\\SH.TOS  -s   --literal 'quotes'  \nbody";
    const char crlf[] = "#!E:\\BIN/SH.TOS\r\n";
    const char eof[] = "#!/BIN/SH.TOS";
    const char relative[] = "#!relative\n";
    const char empty[] = "#! \t\n";
    parse("[binfmt.hash]\nmagic=2321\ninterpreter=/FALLBACK\n");
    assert(binfmt_select(&registry, (const UBYTE *)lf, sizeof(lf) - 1, &s) == 0);
    assert(!strcmp(s.interpreter, "D:\\BIN\\SH.TOS") && s.has_argument);
    assert(!strcmp(s.argument, "-s   --literal 'quotes'"));
    assert(binfmt_select(&registry, (const UBYTE *)crlf, sizeof(crlf) - 1, &s) == 0);
    assert(!strcmp(s.interpreter, "E:\\BIN\\SH.TOS") && !s.has_argument);
    assert(binfmt_select(&registry, (const UBYTE *)eof, sizeof(eof) - 1, &s) == 0);
    assert(binfmt_select(&registry, (const UBYTE *)relative, sizeof(relative) - 1, &s) == EPLFMT);
    assert(binfmt_select(&registry, (const UBYTE *)empty, sizeof(empty) - 1, &s) == EPLFMT);
    assert(binfmt_select(&registry, (const UBYTE *)" #!/BIN/SH", 10, &s) == 1);
    assert(binfmt_select(&registry, (const UBYTE *)"\357\273\277#!/BIN/SH", 12, &s) == 1);
    memset(limit, 'x', sizeof(limit));
    memcpy(limit, "#!/A ", 5); limit[256] = '\r'; limit[257] = '\n';
    assert(binfmt_select(&registry, (const UBYTE *)limit, 258, &s) == 0);
    limit[256] = 'x';
    assert(binfmt_select(&registry, (const UBYTE *)limit, 258, &s) == EPLFMT);
    limit[10] = 0;
    assert(binfmt_select(&registry, (const UBYTE *)limit, 255, &s) == EPLFMT);
}

/* Consume the rewritten launch through the actual dynamic native startup,
 * which honors the ARGV marker and uses a different classic-tail grammar. */
static void dynamic_arguments(const char *const *expected, UWORD count)
{
    static unsigned char stack[8192];
    static const char *slots[LEGACY_START_SLOTS(BINFMT_ENV)];
    const char *filename = *expected[0] ? expected[0] : "APP.TOS";
    LEGACY_START_ARGS arguments;
    DL_START_INFO info;
    uint32_t rsp, used, argc, offset, address, i, size;
    const uint32_t top = 0x80000000UL, base = top - sizeof(stack);
    for (size = 0; size + 1 < BINFMT_ENV; size++)
        if (!storage[size] && !storage[size + 1]) break;
    assert(size + 1 < BINFMT_ENV);
    memset(&info, 0, sizeof(info));
    info.pagesz = 4096;
    info.phent = 32;
    assert(legacy_start_vectors(&arguments, filename, (const unsigned char *)tail,
                                sizeof(tail), (const unsigned char *)storage, size + 2,
                                slots, sizeof(slots) / sizeof(slots[0])) == DL_OK);
    assert(dl_start_stack(stack, sizeof(stack), top, filename, strlen(filename) + 1,
                          &arguments.vectors, &info, NULL, &rsp, &used) == DL_OK);
    assert(rsp + used == top && !(rsp & 15));
    offset = rsp - base;
    memcpy(&argc, stack + offset, 4);
    assert(argc == count);
    for (i = 0; i < argc; i++) {
        memcpy(&address, stack + offset + 4 + i * 4, 4);
        assert(address >= rsp && address < top);
        assert(!strcmp((const char *)stack + address - base, expected[i]));
    }
}

static LONG single_redirect(const char *environment, const char *input_tail,
                            const BINFMT_SELECTION *selection, const char *program,
                            char *output, char result_tail[128])
{
    BINFMT_REDIRECT redirect;

    redirect.interpreter = selection->interpreter;
    redirect.program = program;
    redirect.argument = selection->has_argument ? selection->argument : NULL;
    return binfmt_arguments(environment, input_tail, &redirect, 1, output, result_tail);
}

static void arguments(void)
{
    BINFMT_SELECTION s;
    const char env[] = "DEMO=present\0ARGV=NULL:2,4\0old\0one\0 \0two words\0 \0\0";
    const char expected[] = "DEMO=present\0ARGV=NULL:3,5\0C:\\EMU.TOS\0C:/APP.TOS\0one\0 \0two words\0 \0\0";
    const char expected_option[] = "DEMO=present\0ARGV=NULL:4,6\0C:\\EMU.TOS\0-s  --one-argument\0C:/APP.TOS\0one\0 \0two words\0 \0\0";
    const char classic[] = "one 'two words' '' 'it''s' C:\\DIR\\FILE";
    const char expected_classic[] = "X=1\0ARGV=NULL:4\0C:\\EMU.TOS\0APP.TOS\0one\0two words\0 \0it's\0C:\\DIR\\FILE\0\0";
    const char *const stale_argv[] = {"C:\\EMU.TOS", "APP.TOS", "fresh"};
    const char *const chain_argv[] = {"C:\\NEXT.TOS", "C:\\EMU.TOS", "APP.TOS", "fresh"};
    const char *const apostrophe_argv[] = {"C:\\EMU.TOS", "APP.TOS", "it's"};
    const char *const quote_argv[] = {"C:\\EMU.TOS", "APP.TOS", "literal\"quote"};
    char input_tail[128] = {127, 0};
    char *large = malloc(BINFMT_ENV + 2);
    assert(large);
    memset(&s, 0, sizeof(s)); strcpy(s.interpreter, "C:\\EMU.TOS");
    assert(single_redirect(env, input_tail, &s, "C:/APP.TOS", storage, tail) == 0);
    assert(!memcmp(storage, expected, sizeof(expected) - 1) && tail[0] == 127);
    assert(!strcmp(tail + 1, "'C:/APP.TOS' 'one' '' 'two words' ''"));
    s.has_argument = TRUE; strcpy(s.argument, "-s  --one-argument");
    assert(single_redirect(env, input_tail, &s, "C:/APP.TOS", storage, tail) == 0);
    assert(!memcmp(storage, expected_option, sizeof(expected_option) - 1));
    s.has_argument = FALSE;
    input_tail[0] = strlen(classic); strcpy(input_tail + 1, classic);
    assert(single_redirect("X=1\0", input_tail, &s, "APP.TOS", storage, tail) == 0);
    assert(!memcmp(storage, expected_classic, sizeof(expected_classic) - 1));
    assert(single_redirect("\0", "", &s, "APP.TOS", storage, tail) == 0);
    assert(!memcmp(storage, "ARGV=\0C:\\EMU.TOS\0APP.TOS\0\0", 26));
    assert(tail[0] == 7 && !strcmp(tail + 1, "APP.TOS"));
    input_tail[0] = 5; strcpy(input_tail + 1, "fresh");
    assert(single_redirect(env, input_tail, &s, "APP.TOS", storage, tail) == 0);
    assert(!memcmp(storage, "DEMO=present\0ARGV=\0C:\\EMU.TOS\0APP.TOS\0fresh\0\0",
                   sizeof("DEMO=present\0ARGV=\0C:\\EMU.TOS\0APP.TOS\0fresh\0\0") - 1));
    assert(tail[0] == 13 && !strcmp(tail + 1, "APP.TOS fresh"));
    dynamic_arguments(stale_argv, 3);
    /* A second single redirect also accepts a classic compatibility result
     * and permits its input and output tail buffers to alias. */
    memcpy(large, storage, BINFMT_ENV);
    strcpy(s.interpreter, "C:\\NEXT.TOS");
    assert(single_redirect(large, tail, &s, "C:\\EMU.TOS", storage, tail) == 0);
    assert(!strcmp(tail + 1, "C:\\EMU.TOS APP.TOS fresh") && tail[0] == 24);
    dynamic_arguments(chain_argv, 4);
    strcpy(s.interpreter, "C:\\EMU.TOS");
    input_tail[0] = 127;
    assert(single_redirect("ARGV=\0old\0it's\0\0", input_tail, &s, "APP.TOS", storage, tail) == 0);
    assert(tail[0] == 127 && !strcmp(tail + 1, "'APP.TOS' 'it''s'"));
    dynamic_arguments(apostrophe_argv, 3);
    assert(single_redirect("ARGV=\0old\0literal\"quote\0\0", input_tail, &s, "APP.TOS", storage, tail) == 0);
    assert(tail[0] == 127 && !strcmp(tail + 1, "'APP.TOS' 'literal\"quote'"));
    dynamic_arguments(quote_argv, 3);
    input_tail[0] = 5; strcpy(input_tail + 1, "'oops");
    assert(single_redirect("\0", input_tail, &s, "APP.TOS", storage, tail) == EINVAL);
    input_tail[0] = 127; input_tail[1] = 0;
    assert(single_redirect("ARGV=NULL:9\0old\0arg\0\0", input_tail, &s, "APP.TOS", storage, tail) == EINVAL);
    memset(large, 'a', BINFMT_ENV + 2);
    assert(single_redirect(large, "", &s, "APP.TOS", storage, tail) == ERANGE);
    memcpy(large, "ARGV=\0old\0", 10); large[30000] = large[30001] = 0;
    assert(single_redirect(large, input_tail, &s, "APP.TOS", storage, tail) == 0 && tail[0] == 127);
    assert(strlen(storage + 25) > 29000);
    memcpy(large, "X=", 2); memset(large + 2, 'a', BINFMT_ENV - 4);
    large[BINFMT_ENV - 2] = large[BINFMT_ENV - 1] = 0;
    assert(single_redirect(large, "", &s, "APP.TOS", storage, tail) == ERANGE);
    free(large);
}

static void chained_arguments(void)
{
    const BINFMT_REDIRECT redirects[] = {
        { "C:\\FIRST.TOS", "C:\\SCRIPT.TOS", "first option" },
        { "C:\\FINAL.TOS", "C:\\FIRST.TOS", "second option" }
    };
    const char *const expected[] = {
        "C:\\FINAL.TOS", "second option", "C:\\FIRST.TOS", "first option",
        "C:\\SCRIPT.TOS", "", "two words", "literal\"quote"
    };
    const char env[] = "FLAG=1\0ARGV=NULL:1\0old argv[0]\0 \0two words\0literal\"quote\0\0";
    const char input_tail[128] = {127, 0};

    assert(binfmt_arguments(env, input_tail, redirects, 2, storage, tail) == 0);
    assert(tail[0] == 127);
    dynamic_arguments(expected, sizeof(expected) / sizeof(expected[0]));
    assert(binfmt_arguments(env, input_tail, redirects, 0, storage, tail) == EINVAL);
    assert(binfmt_arguments(env, input_tail, redirects, BINFMT_DEPTH + 1, storage, tail) == EINVAL);
}

static void filesystem_defaults(void)
{
    parse("[fat]\nUID=1201\ngid=1202\nfile_mode=0750\ndir_mode=1771\nuid=1\n"
          "[ramfs]\nuid=1230\ngid=1231\nfile_mode=0754\ndir_mode=0750\nroot_mode=1777\n"
          "[fat]\nroot_mode=777\n[ramfs]\nfile_mode=0890\n");
    assert(registry.fat.present == (FS_DEFAULT_UID | FS_DEFAULT_GID | FS_DEFAULT_FILE_MODE | FS_DEFAULT_DIR_MODE));
    assert(registry.fat.uid == 1201 && registry.fat.gid == 1202 &&
           registry.fat.file_mode == 0750 && registry.fat.dir_mode == 01771);
    assert(registry.ramfs.present == (registry.fat.present | FS_DEFAULT_ROOT_MODE));
    assert(registry.ramfs.uid == 1230 && registry.ramfs.gid == 1231 &&
           registry.ramfs.file_mode == 0754 && registry.ramfs.dir_mode == 0750 && registry.ramfs.root_mode == 01777);
    assert(!registry.count && reports == 3);
    parse("[fat]\nuid=65536\nfile_mode=1780\ndir_mode=2777\n[ramfs]\nroot_mode=4777\n");
    assert(!registry.fat.present && !registry.ramfs.present && reports == 4);
}

static void system_root_settings(void)
{
    static const UBYTE uuid[16] = {0x55,0x0e,0x84,0x00,0xe2,0x9b,0x41,0xd4,
                                   0xa7,0x16,0x44,0x66,0x55,0x44,0x00,0x00};

    parse("[filesystem]\nFSROOT = UUID:550E8400-E29B-41D4-A716-446655440000\nroot_fallback=boot\n");
    assert(!reports && registry.root.specified && registry.root.fallback && !registry.root.invalid);
    assert(!memcmp(registry.root.uuid,uuid,sizeof(uuid)));
    parse("[filesystem]\nroot_fallback=none\nroot_fallback=boot\n");
    assert(reports == 1 && registry.root.invalid);
    parse("[filesystem]\nfsroot=uuid:00000000-0000-0000-0000-000000000000\n");
    assert(reports == 1 && registry.root.invalid && !registry.root.specified);
    parse("[filesystem]\nfsroot=uuid:550e8400_e29b-41d4-a716-446655440000\n");
    assert(reports == 1 && registry.root.invalid && !registry.root.specified);
    parse("[filesystem]\nfsrot=uuid:550e8400-e29b-41d4-a716-446655440000\n");
    assert(reports == 1 && registry.root.invalid && !registry.root.specified);
    parse("[filesystem\nfsroot=uuid:550e8400-e29b-41d4-a716-446655440000\n");
    assert(reports == 2 && registry.root.invalid && !registry.root.specified);
    parse("[filesystem] extra\n");
    assert(reports == 1 && registry.root.invalid);
}

int main(void)
{
    rules(); shebangs(); arguments(); chained_arguments(); filesystem_defaults();
    system_root_settings();
    puts("PTOS.INI parser, system root, filesystem defaults and interpreter arguments: PASS");
    return 0;
}
