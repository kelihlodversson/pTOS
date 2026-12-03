/* Separate translation unit, as the frozen BIOS/GEMDOS run consumers are. */
#include "emutos.h"
#include "bdosdefs.h"
extern PD *run;
PD *alias_abi_exchange(PD *replacement, PD ***slot);
PD *alias_abi_exchange(PD *replacement, PD ***slot)
{
    /* The linker supplies this symbol. Read and write the physical slot in
     * order even when LTO inlines this consumer into the CPU-side probe. */
    PD * volatile *abi_slot=&run;
    PD *previous=*abi_slot;
    *slot=&run;
    *abi_slot=replacement;
    return previous;
}
