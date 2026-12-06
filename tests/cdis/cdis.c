/* Native user-mode test for the CDIS descriptor and ordinary pixel stores. */
#include <mint/osbind.h>
#include <mint/mintbind.h>
#include "../../include/cdisbind.h"
#include "../../include/gemerror.h"
#include "test.h"
#include "../include/mmapcall.h"

#define CHECK(expr) do { if (!(expr)) { ptest_fail(#expr); return; } } while (0)

void test_cdis(void);

void test_cdis(void)
{
    CDIS_LAYOUT layout = { CDIS_XRGB8888_LE, 5, 6, 32 };
    CDIS_SURFACE info;
    volatile uint32_t *a, *b;
    long first, second, fd, alias;
    uint32_t original_generation, revision;
    int32_t length;

    ptest_begin("CDIS surface");
    CHECK(cdis_call(99, 0, 0, 0) == EINVFN);
    CHECK(cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout)-1, 0) == ERANGE);
    layout.stride = 16;
    CHECK(cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0) == EINVAL);
    layout.stride = 32;
    layout.format = CDIS_MASKED_RGB8888_LE + 1;
    CHECK(cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0) == EOPNOTSUPP);
    layout.format = CDIS_XRGB8888_LE;
    fd = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);
    CHECK(fd >= 0);
    CHECK(!cdis_call(CDIS_SURFACE_INFO, &info, sizeof(info), fd));
    CHECK(info.bytes == 192 && info.layout.width == 5 && info.layout.height == 6 &&
          info.layout.stride == 32 && info.layout.format == layout.format && info.generation);
    original_generation = info.generation;
    first = sys6(GEMDOS_MMAP, 0, info.bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(first > 0);
    alias = Fdup(fd);
    CHECK(alias >= 0 && !Fclose(fd));
    second = sys6(GEMDOS_MMAP, 0, info.bytes, PROT_READ | PROT_WRITE, MAP_SHARED, alias, 0);
    CHECK(second > 0 && second != first);
    a = (volatile uint32_t *)(uintptr_t)first;
    b = (volatile uint32_t *)(uintptr_t)second;
    CHECK(a[8] == 0 && b[8] == 0);
    a[8] = 0xff123456;
    CHECK(b[8] == 0xff123456);
    CHECK(!cdis_call(CDIS_SURFACE_INFO, &info, sizeof(info), alias));
    revision = info.content_revision;
    CHECK(!cdis_call(CDIS_SURFACE_INFO, &info, sizeof(info), alias));
    CHECK(revision == info.content_revision);
    b[9] = 0xff654321;
    CHECK(!cdis_call(CDIS_SURFACE_INFO, &info, sizeof(info), alias));
    CHECK(info.content_revision != revision);
    revision = info.content_revision;
    CHECK(!mm_prot(second, 1, PROT_READ));
    a[9] = 0xff112233;
    CHECK(b[9] == a[9] && !cdis_call(CDIS_SURFACE_INFO, &info, sizeof(info), alias));
    CHECK(info.content_revision != revision);
    CHECK(!mm_prot(second, 1, PROT_READ | PROT_WRITE));
    length = 128;
    CHECK(Fcntl(alias, (long)&length, 0x4604) == EACCDN);
    CHECK(!Fclose(alias));
    fd = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);
    CHECK(fd >= 0 && !cdis_call(CDIS_SURFACE_INFO, &info, sizeof(info), fd));
    CHECK(info.generation != original_generation && !Fclose(fd));
    b[9] = 0xff654321;
    CHECK(a[9] == 0xff654321 && !mm_unmap(second, 1));
    CHECK(a[8] == 0xff123456 && !mm_unmap(first, 1));
#ifdef TEST_LIBVDI
    {
        char path[] = "C:\\VDITEST.TOS";
        char *const args[] = { path, 0 };
        CHECK(Pexecve(0, args[0], args, args + 1) == 0);
    }
#endif
    ptest_pass();
}
