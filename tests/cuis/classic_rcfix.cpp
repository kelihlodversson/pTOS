#include <assert.h>

#include "../../aes/shared/gemrcfix.h"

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
}
