/* Test configured ELF module discovery and lifetime in a native guest. */
#include "libvdi_driver.h"
#include "gemerror.h"
#include "dlfcn.h"
#include "libdir.h"
#include <mint/mintbind.h>
#include <mint/osbind.h>

#define VDI_CHECK(expr) do { if (!(expr)) { (void)Cconws("libvdi FAIL " #expr "\r\n"); return 1; } } while (0)
int main(void)
{
    short c[15] = {0}, in[11] = {0}, out[45], pts[12];
    VDIPB pb = { c, in, pts, out, pts };
    short round, device;
    void *main_image, *loader, *first, *second, *entry, *caps;
    short (*device_id)(void);
    char path[] = "A:" DL_LIBDIR
#ifdef __FASTCALL__
        "VDIF\\probe.so";
#else
        "VDI\\probe.so";
#endif
    long drive;
    main_image = dlopen(0, RTLD_NOW);
    VDI_CHECK(main_image && dlsym(main_image, "vdi"));
    loader = dlopen("ld.so", RTLD_NOW);
    entry = dlsym(loader, "dlopen");
    VDI_CHECK(entry && dlsym(main_image, "dlopen") == entry);
    VDI_CHECK(ptos_dlvalidate(loader, "dlopen", entry, 1, PTOS_DL_FUNCTION));
    VDI_CHECK(!ptos_dlvalidate(loader, "dlopen", entry, 1, PTOS_DL_OBJECT));
    VDI_CHECK(!dlsym(loader, "ptos_vdi_driver") && !dlsym(loader, "dl_runtime"));
    VDI_CHECK(!dlopen("absent.so", RTLD_NOW) && !dlopen("ld.so", 0));
    VDI_CHECK(!dlclose(loader) && !dlclose(main_image));
    drive = Ssystem(11, 0x446, 0);
    VDI_CHECK(drive >= 0 && drive < 26);
    path[0] += drive;
    first = dlopen(path, RTLD_NOW);
    second = dlopen(path, RTLD_NOW);
    VDI_CHECK(first && second == first && !dlclose(first));
    entry = dlsym(second, "ptos_vdi_driver");
    VDI_CHECK(entry && ptos_dlvalidate(second, "ptos_vdi_driver", entry, sizeof(VDI_MODULE), PTOS_DL_OBJECT));
    VDI_CHECK(!ptos_dlvalidate(second, "ptos_vdi_driver", entry, sizeof(VDI_MODULE) + 1, PTOS_DL_OBJECT));
    caps = dlopen("vdicaps.so", RTLD_NOW);
    device_id = (short (*)(void))dlsym(second, "vdi_probe_device");
    VDI_CHECK(caps && device_id && device_id() == 22 && (void *)device_id == dlsym(caps, "vdi_probe_device"));
    VDI_CHECK(!dlsym(caps, "ptos_vdi_driver"));
    VDI_CHECK(!dlclose(second) && !dlsym(second, "ptos_vdi_driver") && dlclose(second) < 0);
    VDI_CHECK(device_id() == 22 && !dlclose(caps));
    for (device = 23; device <= 26; device++) {
        c[0] = 1; c[3] = 11; in[0] = device; vdi(&pb);
        VDI_CHECK(!c[6]);
    }
    for (round = 0; round < 2; round++) {
        c[0] = 1; c[3] = 11; c[5] = 0; in[0] = 22; vdi(&pb);
        VDI_CHECK(c[6] > 0);
        VDI_CHECK(vdi_remove_driver(22) == EACCDN);
        c[0] = 77; vdi(&pb);
        VDI_CHECK(c[4] == 1 && out[0] == 22);
        c[0] = 2; c[5] = 1; vdi(&pb); /* v_clswk has no subfunction. */
        VDI_CHECK(!vdi_remove_driver(22));
    }
    (void)Cconws("libvdi configured module: PASS\r\n");
    return 0;
}
