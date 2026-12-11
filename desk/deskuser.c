/* Native EmuDesk process runtime. GPL version 2 or later. */
#include "emutos.h"
#include "gemdos.h"
#include "bdosdefs.h"
#include "obdefs.h"
#include "deskmain.h"
#if defined(__x86_64__)
#include "syscall.h"
#elif defined(__arm__)
#include "runtime.h"
#endif
#include "asm.h"
#include <stdarg.h>
#include "string.h"
#include "deskaes.h"

extern void *desk_basepage;
static int desktop_run(PD *basepage)
{
#if CONF_WITH_X32_DESKTOP_TEST
    {
        UWORD cs;

        __asm__ volatile ("mov %%cs,%0" : "=r"(cs));
        if ((cs & 3) != 3) {
            desk_test_record("x32 desktop CPL FAIL\r\n");
            return 1;
        }
        desk_test_record("x32 desktop CPL3 PASS\r\n");
    }
#endif
    desk_basepage = basepage;
    while (!deskmain())
        ;
    return 0;
}

extern PD *_base;
int main(int argc, char **argv, char **envp);
int main(int argc, char **argv, char **envp)
{
    (void)argc; (void)argv; (void)envp;
    return desktop_run(_base);
}

/* Every supported variadic call has an explicit arity. Unused registers
 * are always zero, including the no-argument calls. */
#if !defined(__m68k__)
#if defined(__arm__)
long trap1(int function, ...)
#else
long trap1(WORD function, ...)
#endif
{
    va_list ap;
    long args[4] = { 0, 0, 0, 0 };
    WORD n, i;

    switch (function) {
    case 0x00: case 0x07: case 0x0b: case 0x19:
        n = 0; break;
    case 0x06: case 0x09: case 0x0e: case 0x39: case 0x3a:
    case 0x3b: case 0x3e: case 0x41: case 0x48: case 0x49: case 0x4c:
    case GEMDOS_FCLOSE32: case GEMDOS_FSYNC32:
        n = 1; break;
    case 0x36: case 0x3c: case 0x3d: case 0x44: case 0x47:
    case GEMDOS_FCREATE32: case GEMDOS_FOPEN32:
        n = 2; break;
    case 0x3f: case 0x40: case 0x42: case 0x43: case 0x4a: case 0x56:
    case 0x57: case GEMDOS_DREADLABEL: case 0x154:
    case GEMDOS_FREAD32: case GEMDOS_FWRITE32: case GEMDOS_FSEEK32: case GEMDOS_FDATIME32:
        n = 3; break;
    default:
        return -32;
    }
    va_start(ap, function);
    for (i = 0; i < n; i++)
        args[i] = va_arg(ap, long);
    va_end(ap);
#if defined(__arm__)
    return dl_syscall((UWORD)function,args[0],args[1],args[2],args[3],0,0);
#else
    return desk_syscall(1, (UWORD)function, args[0], args[1], args[2], args[3]);
#endif
}
#endif

/* Resource paths supplied by EmuDesk are already absolute boot-drive paths. */
WORD sh_find(char *path);
WORD sh_find(char *path)
{
    return dos_probe_file(path) == E_OK;
}

#if CONF_WITH_X32_DESKTOP_TEST
void desk_test_record(const char *message)
{
    /* Emit the record in one GEMDOS call so user preemption cannot split it. */
    Fwrite(-2, strlen(message), message);  /* AUX: */
}
#endif
