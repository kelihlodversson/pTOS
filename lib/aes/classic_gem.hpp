/* Byte representations of classic big-endian GEM data. GPL-2.0-or-later. */
#ifndef PTOS_AES_CLASSIC_GEM_HPP
#define PTOS_AES_CLASSIC_GEM_HPP

#include <stddef.h>
#include <stdint.h>

namespace classic_gem {

struct BigWord {
    uint8_t bytes[2];

    void store(int16_t value)
    {
        bytes[0] = uint16_t(value) >> 8;
        bytes[1] = uint8_t(value);
    }

    int16_t value() const
    {
        const unsigned word = (unsigned(bytes[0]) << 8) | bytes[1];
        return word <= INT16_MAX ? int16_t(word) : int16_t(int(word) - 65536);
    }
};

struct BigLong {
    uint8_t bytes[4];

    void store(uint32_t value)
    {
        bytes[0] = uint8_t(value >> 24);
        bytes[1] = uint8_t(value >> 16);
        bytes[2] = uint8_t(value >> 8);
        bytes[3] = uint8_t(value);
    }

    uint32_t value() const
    {
        return (uint32_t(bytes[0]) << 24) | (uint32_t(bytes[1]) << 16) |
               (uint32_t(bytes[2]) << 8) | bytes[3];
    }
};

template<class Payload>
struct GuestPointer {
    BigLong encoded;
    uint32_t address() const { return encoded.value(); }
};

/* Encoded guest code is an address for the emulator, never a C++ callable. */
struct GuestCode {
    BigLong encoded;
};

struct alignas(2) ClassicObject {
    BigWord next, head, tail, type, flags, state;
    BigLong spec;
    BigWord x, y, width, height;
};

static_assert(sizeof(ClassicObject) == 24);
static_assert(alignof(ClassicObject) == 2);
static_assert(offsetof(ClassicObject, tail) == 4);
static_assert(offsetof(ClassicObject, spec) == 12);
static_assert(offsetof(ClassicObject, x) == 16);
static_assert(offsetof(ClassicObject, y) == 18);

struct alignas(2) ClassicTedinfo {
    GuestPointer<char> text, template_text, validation;
    BigWord font, reserved1, justification, colour, reserved2, thickness;
    BigWord text_length, template_length;
};

static_assert(sizeof(ClassicTedinfo) == 28);
static_assert(alignof(ClassicTedinfo) == 2);
static_assert(offsetof(ClassicTedinfo, thickness) == 22);

struct alignas(2) ClassicIconblk {
    GuestPointer<BigWord> mask, data;
    GuestPointer<char> text;
    BigWord character, xchar, ychar, xicon, yicon, width, height;
    BigWord xtext, ytext, text_width, text_height;
};

struct alignas(2) ClassicBitblk {
    GuestPointer<uint8_t> data;
    BigWord byte_width, height, x, y, colour;
};

struct alignas(2) ClassicCicon {
    BigWord planes;
    GuestPointer<BigWord> colour_data, colour_mask, selected_data, selected_mask;
    GuestPointer<ClassicCicon> next;
};

struct alignas(2) ClassicCiconblk {
    ClassicIconblk mono;
    GuestPointer<ClassicCicon> variants;
};

struct alignas(2) ClassicUserblk {
    GuestCode code;
    BigLong parameter;
};

struct alignas(2) ClassicParmblk {
    GuestPointer<ClassicObject> tree;
    BigWord object, previous_state, current_state;
    BigWord x, y, width, height, clip_x, clip_y, clip_width, clip_height;
    BigLong parameter;
};

static_assert(sizeof(GuestCode) == 4 && sizeof(GuestPointer<ClassicObject>) == 4);
static_assert(sizeof(ClassicIconblk) == 34 && offsetof(ClassicIconblk, width) == 22);
static_assert(sizeof(ClassicBitblk) == 14 && offsetof(ClassicBitblk, byte_width) == 4);
static_assert(sizeof(ClassicCicon) == 22 && offsetof(ClassicCicon, colour_data) == 2);
static_assert(sizeof(ClassicCiconblk) == 38 && offsetof(ClassicCiconblk, variants) == 34);
static_assert(sizeof(ClassicUserblk) == 8 && offsetof(ClassicUserblk, parameter) == 4);
static_assert(sizeof(ClassicParmblk) == 30 && offsetof(ClassicParmblk, parameter) == 26);

} // namespace classic_gem
#endif
