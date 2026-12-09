#include "../x32_probe/exec.h"
#include "../elf_client.h"
#include <stdlib.h>
#include <string.h>
/* Exercise the shared exports rather than libcmini header inlines. */
#undef strlen
#undef strcmp
extern void client_exit(void);
int lifecycle;
static int late_registered, late_calls;
static void handler(void)
{
    if (lifecycle != 3 || late_calls != 1) _Exit(91);
    lifecycle = 4;
}
__attribute__((constructor)) static void init(void)
{
    if (lifecycle != 1 || atexit(handler)) _Exit(92);
    lifecycle = 2;
}
__attribute__((destructor)) static void fini(void)
{
    if (lifecycle != 5) _Exit(93);
    lifecycle = 6;
}
static void late_handler(void)
{
    if (lifecycle != 3 || late_calls) _Exit(101);
    late_calls++;
}
static void extra_handler(void)
{
    if (lifecycle != 3) _Exit(98);
    if (!late_registered) {
        late_registered = 1;
        if (atexit(late_handler)) _Exit(102);
    }
}
/* Keep whole file pages in this executable for the native paging test. */
static const unsigned char image_file_pages[8192] __attribute__((used)) = { 1 };

int main(int argc, char **argv, char **envp)
{
    int i;
    if (argc != 2 || !argv[0] || argv[2] || envp != environ ||
        !getenv("CHECK") || lifecycle != 2) return 90;
    /* C guarantees at least 32 registrations. The SDK grows the table. */
    for (i = 0; i < 32; i++) if (atexit(extra_handler)) return 99;
    lifecycle = 3;
    if (!strcmp(argv[1], "nest")) {
        const char *const env[] = { "CHECK=660", 0 };
        uint32_t basepage = (uintptr_t)_base;
        if (x32_exec_argument(0, argv[0], "return", env) != 77 || lifecycle != 3 ||
            (uintptr_t)_base != basepage || strcmp(getenv("CHECK"), "660")) _Exit(103);
        return 77;
    }
    if (!strcmp(argv[1], "_Exit")) _Exit(89);
    if (!strcmp(argv[1], "exit")) client_exit();
    if (strcmp(argv[1], "return")) return 89;
    return 77;
}
