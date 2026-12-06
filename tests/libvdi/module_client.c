/* Test configured ELF module discovery and lifetime in a native guest. */
#include "libvdi_driver.h"
#include "gemerror.h"
#include <mint/osbind.h>

#define VDI_CHECK(expr) do { if (!(expr)) { (void)Cconws("libvdi FAIL " #expr "\r\n"); return 1; } } while (0)
int main(void)
{
    short c[15] = {0}, in[11] = {0}, out[45], pts[12];
    VDIPB pb = { c, in, pts, out, pts };
    short round, device;
    for (device = 23; device <= 26; device++) {
        c[0] = 1; c[3] = 11; in[0] = device; vdi(&pb);
        VDI_CHECK(!c[6]);
    }
    for (round = 0; round < 2; round++) {
        c[0] = 1; c[3] = 11; in[0] = 22; vdi(&pb);
        VDI_CHECK(c[6] > 0);
        VDI_CHECK(vdi_remove_driver(22) == EACCDN);
        c[0] = 77; vdi(&pb);
        VDI_CHECK(c[4] == 1 && out[0] == 22);
        c[0] = 2; vdi(&pb);
        VDI_CHECK(!vdi_remove_driver(22));
    }
    (void)Cconws("libvdi configured module: PASS\r\n");
    return 0;
}
