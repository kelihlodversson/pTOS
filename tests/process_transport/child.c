/* Tiny real PROCESS payload; avoid recursively launching the test driver. */
#include "../entry_args.h"
#include <mint/osbind.h>
int main(int argc, char **argv)
{
    const char *role = test_entry_argument(argc, argv);
    char input;

    if (*role == 'S') {
        return Fseek(0, 0, 1) == 0 && Fread(0, 1, &input) == 1 && input == 'i' &&
               Fseek(0, 1, 1) == 1 && Fwrite(1, 1, "o") == 1 &&
               Fseek(0, 2, 1) == 2 && Fwrite(2, 1, "e") == 1 ? 0 : 1;
    }
    if (*role == 'B')
        return Bconout(2, 'e') == 1 ? 0 : 1;
    if (*role == 'F')
        *(volatile unsigned long *)0x100UL=0x1234UL;
    Pterm((short)0xffff);
    return 93;
}
