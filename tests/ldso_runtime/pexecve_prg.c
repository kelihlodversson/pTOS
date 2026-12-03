/* Check the vector-to-PRG adapter with the standard libcmini PRG startup. */
#include <string.h>
#include <stdint.h>
#include <mint/mintbind.h>
#include <mint/basepage.h>

extern char **environ;

/* Only the OrthoTOS-managed PRG has a legacy trap handler installed. */
static const char extended_tail[128] = {127};

static int legacy_replace(const char *path)
{
    char environment[] = "KEY=two words\0FLAG=\0ARGV=NULL:1\0legacy name\0"
                         "placeholder\0two words\0literal\"quote\0" "000000\0";
    char *digits = environment + sizeof(environment) - sizeof("000000\0");
    uint32_t pid = Pgetpid();
    unsigned int i;

    for (i = 6; i > 0; i--) {
        digits[i - 1] = '0' + pid % 10;
        pid /= 10;
    }
    (void)Pexec(200, path, extended_tail, environment);
    return 96;
}

static int test_legacy_launches(const char *path)
{
    char tail[128] = "\0\"\" \"two words\" 'literal\"quote'";
    const char environment[] = "KEY=two words\0FLAG=\0ARGV=\0unused\0";
    const char extended[] = "KEY=two words\0FLAG=\0ARGV=NULL:1\0legacy name\0"
                            "placeholder\0two words\0literal\"quote\0";
    int32_t pid;

    tail[0] = (char)strlen(tail + 1);
    if (Pexec(0, path, tail, environment) != 79 ||
        Pexec(0, path, extended_tail, "FLAG=\0") != -66L)
        return 94;
    pid = Pexec(100, path, extended_tail, extended);
    if (pid <= 0 || (uint32_t)Pwaitpid(pid, 0, 0) != ((uint32_t)pid << 16 | 79U) ||
        Pwaitpid(pid, 1, 0) != -33L)
        return 95;
    return 0;
}

int main(int argc, char **argv)
{
    static const char classic_tail[128] = "\007one two";

    if (argc == 2 && !strcmp(argv[0], "check-legacy-launches"))
        return test_legacy_launches(argv[1]);
    if (argc == 2 && !strcmp(argv[0], "check-legacy-exec"))
        return legacy_replace(argv[1]);
    if (!environ[0] || strcmp(environ[0], "KEY=two words") ||
        !environ[1] || strcmp(environ[1], "FLAG=") || environ[2])
        return 95;
    if (!argc || argv[argc])
        return 94;
    if (!argv[0][0]) {
        if (argc != 3 || strcmp(argv[1], "one") || strcmp(argv[2], "two") ||
            memcmp(_base->p_cmdlin, classic_tail, sizeof(classic_tail)))
            return 97;
        return 78;
    }
    if (argc != 4 || _base->p_cmdlin[0] != 127 ||
        strcmp(argv[0], "custom name") || argv[1][0] ||
        strcmp(argv[2], "two words") || strcmp(argv[3], "literal\"quote"))
        return 96;
    return 77;
}
