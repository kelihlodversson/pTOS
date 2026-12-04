#include "../elf_client.h"
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
/* Exercise the shared exports rather than libcmini header inlines. */
#undef strlen
#undef strcmp
#undef strchr
extern int lifecycle;

static void handler(void)
{
    if (lifecycle != 4) _Exit(94);
    lifecycle = 5;
}
__attribute__((constructor)) static void init(void)
{
    size_t (*volatile length)(const char *) = strlen;
    int (*volatile compare)(const char *, const char *) = strcmp;
    char *(*volatile find)(const char *, int) = strchr;
    const char *value = getenv("CHECK");
    if (!value || compare(value, "660") || length(value) != 3 || !(uintptr_t)_base ||
        find(value, 0) != value + 3 || find(value, 0x136) != value ||
        find(value, 'x') || atexit(handler)) _Exit(95);
    lifecycle = 1;
}
static void destructor_handler(void)
{
    static const char message[] = "x32 dynamic CRT lifecycle: PASS\r\n";
    if (lifecycle != 7) _Exit(98);
    lifecycle = 8;
    if (write(1, message, sizeof(message) - 1) != sizeof(message) - 1) _Exit(97);
}
__attribute__((destructor)) static void fini(void)
{
    if (lifecycle != 6) _Exit(96);
    lifecycle = 7;
    if (atexit(destructor_handler)) _Exit(99);
}
void client_exit(void)
{
    exit(88);
}
