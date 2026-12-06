/* Freestanding module loaded from ASSIGN.SYS by a separately linked client. */
#include "libvdi_driver.h"

extern short vdi_probe_device(void);
/* The x32 scene fixture places this state after a large virtual gap. */
static short active __attribute__((section(".probe_state")));
static int32_t initialize(short device)
{
    if (active || device != vdi_probe_device()) return -1;
    active = device;
    return 0;
}
static void *open_driver(void *parent, VDIPB *pb)
{
    (void)parent;
    (void)pb;
    return active ? &active : 0;
}
static void dispatch(void *instance, VDIPB *pb)
{
    if (instance == &active && pb->control[0] == 77) {
        pb->intout[0] = active;
        pb->control[4] = 1;
    }
}
static void close_driver(void *instance)
{
    (void)instance;
}
static void teardown(short device)
{
    if (active == device) active = 0;
}
const VDI_MODULE ptos_vdi_driver = {
    VDI_CALL_ABI, {VDI_DRIVER_ABI, sizeof(VDI_DRIVER), open_driver, dispatch, close_driver},
    initialize, teardown
};
