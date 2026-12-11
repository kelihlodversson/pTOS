#include <assert.h>

#include "../../aes/shared/gemrcfix.h"
#include "libaes.h"
#include "libaes_classic.h"

static void word(uint8_t *bytes, size_t at, uint16_t value)
{
    bytes[at] = value >> 8;
    bytes[at + 1] = value;
}

static void pointer(uint8_t *bytes, size_t at, uint32_t value)
{
    word(bytes, at, value >> 16);
    word(bytes, at + 2, value);
}

static uint32_t pointer(const uint8_t *bytes, size_t at)
{
    return (uint32_t(bytes[at]) << 24) | (uint32_t(bytes[at + 1]) << 16) |
           (uint32_t(bytes[at + 2]) << 8) | bytes[at + 3];
}

int main()
{
    enum { objects = 36, trees = 84, indirect = 90, text = 94, length = 100 };
    constexpr uint32_t base = 0x54000;
    uint8_t original[length] = {0}, staged[length], roles[length];
    word(original, 2, objects);
    word(original, 18, trees);
    word(original, 20, 2);
    word(original, 22, 1);
    word(original, 34, length);
    word(original, objects + 6, G_STRING);
    word(original, objects + 8, INDIRECT);
    pointer(original, objects + 12, indirect);
    word(original, objects + 24 + 6, G_STRING);
    word(original, objects + 24 + 8, INDIRECT | LASTOB);
    pointer(original, objects + 24 + 12, indirect);
    pointer(original, trees, objects);
    pointer(original, indirect, text);
    __builtin_memcpy(original + text, "hello", 6);

    __builtin_memcpy(staged, original, length);
    assert(rs_rcfix_classic(original, staged, roles, length, base, nullptr, 0));
    assert(pointer(staged, trees) == base + objects);
    assert(pointer(staged, objects + 12) == base + indirect);
    assert(pointer(staged, objects + 24 + 12) == base + indirect);
    assert(pointer(staged, indirect) == base + text);
    assert(pointer(original, indirect) == text);
    assert(!rs_rcfix_classic(original, staged, roles, length - 1, base, nullptr, 0));
    assert(!rs_rcfix_classic(original, staged, roles, length, UINT32_MAX - 1, nullptr, 0));
    pointer(original, indirect, objects);
    assert(!rs_rcfix_classic(original, staged, roles, length, base, nullptr, 0));


    /* A packed colour icon with one two-plane variant. The bitmap bytes
     * remain in guest order, with pointers encoded into the guest image. */
    enum { ordinary = 64, table = 76, block = 84, width = 512, height = 256,
           plane = (width / 16) * height * 2, variant = block + 38 + 2 * plane + 12,
           total = variant + 22 + 3 * plane };
    static uint8_t packed[total] = {0}, relocated[total], extended_roles[total];
    word(packed, 0, NEW_FORMAT_RSC);
    word(packed, 2, objects);
    word(packed, 18, 60);
    word(packed, 20, 1);
    word(packed, 22, 1);
    word(packed, 34, ordinary);
    word(packed, objects + 6, G_CICON);
    word(packed, objects + 8, LASTOB);
    pointer(packed, 60, objects);
    pointer(packed, ordinary, total);
    pointer(packed, ordinary + 4, table);
    pointer(packed, table + 4, UINT32_MAX);
    word(packed, block + 22, width);
    word(packed, block + 24, height);
    pointer(packed, block + 34, 1);
    word(packed, variant, 2);
    const libaes_classic_metrics metrics{320, 200, 8, 16};
    assert(mt_rsrc_fix_68k(packed, relocated, extended_roles, total, base, &metrics));
    assert(pointer(relocated, objects + 12) == base + block);
    assert(pointer(relocated, table) == base + block);
    assert(pointer(relocated, block + 34) == base + variant);
    assert(pointer(relocated, variant + 2) == base + variant + 22);
    assert(pointer(relocated, variant + 6) == base + variant + 22 + 2 * plane);
    uint32_t guest_address = 0;
    assert(mt_rsrc_addr_68k(relocated, total, base, R_TREE, 0, &guest_address, 0));
    assert(guest_address == base + objects);
    assert(mt_rsrc_addr_68k(relocated, total, base, R_OBSPEC, 0, &guest_address, 1));
    assert(guest_address == base + objects + 12);
    word(packed, variant, 17);
    assert(!mt_rsrc_fix_68k(packed, relocated, extended_roles, total, base, &metrics));
}
